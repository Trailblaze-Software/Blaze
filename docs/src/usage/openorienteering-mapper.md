# OpenOrienteering Mapper

Blaze writes `map.omap` into each tile's output folder and into `combined/`. Open it in [OpenOrienteering Mapper](https://www.openorienteering.org/apps/mapper/) to start drawing the map.

## What's in the map

- **Symbols:** the ISOM 2017-2 (forest) or ISSprOM 2019-2 (sprint) symbol set, chosen by [`render.map_spec`](configuration.md#render). The sets are derived from Mapper's own and checked against the IOF specifications.
- **Objects:** contours (101, 102 index, 103 form lines), streams (304, or 305 in sprint maps) and vegetation (403–410). Each GPKG layer whose name starts with a symbol code (`101_Contour`, `405_Forest`, …) is drawn with that symbol. Other layers are left out.
- **Scale:** the map is at `render.scale`. At larger scales than the set's (ISOM 1:15 000, ISSprOM 1:4 000), every symbol is enlarged in proportion, as the specifications say: 150 % for a 1:10 000 forest map, 133 % for a 1:3 000 sprint map.
- **Georeferencing:** the data's coordinate system, with the reference point at the centre of the data. The map is turned to magnetic north, using the declination from the World Magnetic Model (WMM2025) at the reference point on the day of the export. See `Map > Georeferencing…`.
- **Templates:** Blaze's images behind the map: `final_img_vector`, `final_img`, `vege_color`, `ground_intensity`, `slope` and `fine_slope`. Only fine slope is shown at first: it is the one to draw cliffs, knolls and form lines from. Show the others in `Templates > Template setup window`. They are found next to the map, so move the folder as a whole.

## Importing into an existing map

To add Blaze's data to a map you already have, use `File > Import…` on `map.gpkg` (or `contours.gpkg`, `vegetation.gpkg`). Mapper reads the `.crt` file of the same name to give each layer its symbol.
