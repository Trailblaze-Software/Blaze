# -*- coding: utf-8 -*-
"""
/***************************************************************************
 BlazeLoader
                                 A QGIS plugin
 This plugin loads the output maps created by Blaze along with magnetic north lines and NSW topo data if available
 ***************************************************************************/
"""

import os
from pathlib import Path

from qgis.core import Qgis, QgsMessageLog
from qgis.PyQt.QtCore import Qt
from qgis.PyQt.QtWidgets import QApplication, QMessageBox, QProgressDialog

from .blaze_loader_dialog import BlazeLoaderDialog


def check_compass_routes_installed():
    """Check if Compass Routes plugin is installed by checking for its processing algorithm."""
    try:
        from qgis.core import QgsApplication

        registry = QgsApplication.processingRegistry()
        alg = registry.algorithmById("compassroutes:createmagneticnorth")
        return alg is not None
    except Exception:
        return False


class BlazeLoader:
    """QGIS Plugin Implementation."""

    def __init__(self, iface):
        self.iface = iface
        self.plugin_dir = os.path.dirname(__file__)
        self.last_folder = None

        # Check if Compass Routes plugin is installed (needed for magnetic north lines)
        if not check_compass_routes_installed():
            QgsMessageLog.logMessage(
                "Compass Routes plugin is not installed. "
                "It is required for magnetic north lines. "
                "Install it from Plugins > Manage and Install Plugins > search 'Compass Routes'.",
                "Blaze",
                Qgis.Warning,
            )

    def run(self):
        # Show the dialog and get the options.
        folder, options = BlazeLoaderDialog.get_load_layers_options(
            parent=self.iface.mainWindow(),
            last_folder=self.last_folder,
        )

        if options and (folder or options.get("use_current_extent", False)):
            if folder:
                self.last_folder = folder
            self.load_blaze_project(folder, options)

    def load_blaze_project(self, folder, options):
        """Load Blaze layers into the current QGIS project."""
        use_current_extent = options.get("use_current_extent", False)

        # Get current map extent if requested
        current_extent = None
        current_crs = None
        if use_current_extent:
            canvas = self.iface.mapCanvas()
            if canvas:
                current_extent = canvas.extent()
                current_crs = canvas.mapSettings().destinationCrs()
                if not current_extent or current_extent.isEmpty():
                    QMessageBox.warning(
                        self.iface.mainWindow(),
                        "Blaze Map Loader",
                        "Current map extent is empty. Please zoom to an area first.",
                    )
                    return
            else:
                QMessageBox.warning(
                    self.iface.mainWindow(),
                    "Blaze Map Loader",
                    "Could not get current map extent. Please ensure QGIS map canvas is available.",
                )
                return

        folder_path = Path(folder) if folder else None

        # Show progress dialog with range 0-100
        progress_text = "Using current map extent..." if use_current_extent else "Loading Blaze layers..."
        progress = QProgressDialog(progress_text, None, 0, 100, self.iface.mainWindow())
        progress.setWindowTitle("Blaze Map Loader")
        progress.setWindowModality(Qt.WindowModal)
        progress.setMinimumDuration(0)
        progress.setAutoClose(False)
        progress.setAutoReset(False)
        progress.show()
        QApplication.processEvents()

        def update_progress(message, percent=None):
            """Callback to update the progress dialog."""
            progress.setLabelText(message)
            if percent is not None:
                progress.setValue(percent)
            QApplication.processEvents()

        try:
            # Find the create_qgis_project.py script
            script_path = os.path.join(self.plugin_dir, "create_qgis_project.py")

            if not os.path.exists(script_path):
                raise FileNotFoundError(
                    f"Cannot find create_qgis_project.py in {self.plugin_dir}\n"
                    "Please ensure the plugin is installed correctly."
                )

            update_progress("Loading Blaze module...", 0)

            # Set up module globals before exec
            module_globals = {
                "__file__": script_path,
                "__name__": "create_qgis_project",
            }

            with open(script_path) as f:
                code = compile(f.read(), script_path, "exec")
                exec(code, module_globals)

            # Check if the function was loaded
            if "create_qgis_project" not in module_globals:
                raise RuntimeError(
                    f"Function 'create_qgis_project' not found in module.\n"
                    f"Available keys: {list(module_globals.keys())[:10]}..."
                )

            update_progress("Adding layers to project...", 2)

            # Call the function from the exec'd module (output_path=None means don't save)
            module_globals["create_qgis_project"](
                str(folder_path) if folder_path else None,
                output_path=None,  # Don't save - add to current project
                download_topo=options.get("download_topo", True),
                download_osm=options.get("download_osm", False),
                # Force Geofabrik mode (no Overpass option in UI)
                osm_source="geofabrik",
                add_mag_north=options.get("add_mag_north", True),
                zoom_to_extent=options.get("zoom_to_extent", True),
                add_controls=options.get("add_controls", False),
                clear_project=False,  # Don't clear existing project
                progress_callback=update_progress,
                gpkg_output_path=options.get("gpkg_output_path"),
                osm_gpkg_output_path=options.get("osm_gpkg_output_path"),
                use_current_extent=use_current_extent,
                current_extent=current_extent,
                current_crs=current_crs,
                parent_window=self.iface.mainWindow(),
            )

            update_progress("Complete!", 100)
            progress.close()

            # Refresh the map canvas to ensure new layers are visible
            self.iface.mapCanvas().refresh()

            # Show success message
            QMessageBox.information(
                self.iface.mainWindow(),
                "Blaze Map Loader",
                f"Blaze layers added successfully!\n\nLayers from: {folder_path}\n\n"
                f"Check the Log Messages panel (View > Panels > Log Messages > Blaze) for details.\n\n",
            )

        except Exception as e:
            progress.close()
            QMessageBox.critical(
                self.iface.mainWindow(),
                "Blaze Map Loader Error",
                f"Failed to load project:\n\n{str(e)}",
            )
            import traceback

            traceback.print_exc()
