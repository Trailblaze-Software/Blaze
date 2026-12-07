

# File tile\_mode.hpp

[**File List**](files.md) **>** [**las**](dir_50e4ddd575fc604ec1609997d931fab5.md) **>** [**tile\_mode.hpp**](tile__mode_8hpp.md)

[Go to the documentation of this file](tile__mode_8hpp.md)


```C++
#pragma once

#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "assert/assert.hpp"
#include "io/crs.hpp"
#include "las/las_file.hpp"
#include "printing/to_string.hpp"
#include "utilities/coordinate.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"

// Metadata for a single input LAS/LAZ file used in tiled processing
struct LASFileExtent {
  fs::path path;
  // override_crs value to pass when re-opening this file (empty means use
  // whatever CRS is embedded in the file).
  std::string override_crs;
  // Horizontal-only WKT normalized via make_projection_from_wkt().
  std::string horizontal_wkt;
  // The file's original CRS before any override_crs is applied — used as the
  // transform source when override_crs differs from the embedded CRS.
  std::string native_wkt;
  Extent3D bounds_native;
  // Axis-aligned bounding box of the file's extent reprojected into the
  // chosen output CRS
  Extent2D bounds_reprojected;
  // Header point count from the file; used to estimate subset sizes without
  // reading points.
  std::size_t point_count = 0;
};

// Reproject an axis-aligned Extent2D from src_wkt to dst_wkt
inline Extent2D reproject_extent(const Extent2D& extent, const std::string& src_wkt,
                                 const std::string& dst_wkt) {
  auto ct = make_coord_transform(src_wkt, dst_wkt);
  if (!ct) return extent;

  // Reproject the 4 corners and take the axis-aligned bounding box.
  // Then expand by 5% — the actual tile-in-CRS check happens in the
  // output CRS, so the filter only needs to be loose enough to not
  // miss points near curved tile edges.
  std::vector<double> xs = {extent.minx, extent.maxx, extent.minx, extent.maxx};
  std::vector<double> ys = {extent.miny, extent.miny, extent.maxy, extent.maxy};
  std::vector<int> status(4, 0);
  if (!ct->Transform(4, xs.data(), ys.data(), nullptr, status.data())) {
    Fail("Failed to reproject extent corners between CRSes.");
  }

  Extent2D out;
  for (int i = 0; i < 4; i++) {
    if (status[i] && std::isfinite(xs[i]) && std::isfinite(ys[i]))
      out.grow(Extent2D{xs[i], xs[i], ys[i], ys[i]});
  }
  Assert(std::isfinite(out.minx) && std::isfinite(out.maxx) && std::isfinite(out.miny) &&
             std::isfinite(out.maxy),
         "Reprojected extent has no finite samples.");

  double margin = std::max(out.maxx - out.minx, out.maxy - out.miny) * 0.05;
  out.minx -= margin;
  out.maxx += margin;
  out.miny -= margin;
  out.maxy += margin;
  return out;
}

struct TileModeInfo {
  // True when any pair of input files bounds overlap in xy
  bool any_overlap = false;
  // True when input files do not all share the same horizontal CRS
  bool crs_mismatch = false;

  // True when tiled mode must be enabled
  bool required() const { return any_overlap || crs_mismatch; }
};

// Inspect the input files and determine whether tiled processing is required.
// `target_wkt` is the output CRS (usually override_crs or the first file's
// CRS); when empty, the first file's own WKT is used as the reference.
inline TileModeInfo detect_tile_mode_needed(const std::vector<LASFileExtent>& extents) {
  TileModeInfo info;
  if (extents.size() < 2) return info;
  const std::string& ref_wkt = extents.front().horizontal_wkt;
  for (size_t i = 0; i < extents.size(); i++) {
    if (!ref_wkt.empty() && !extents[i].horizontal_wkt.empty() &&
        !wkt_matches(extents[i].horizontal_wkt, ref_wkt)) {
      info.crs_mismatch = true;
    }
    for (size_t j = i + 1; j < extents.size(); j++) {
      if (extents[i].bounds_reprojected.overlaps(extents[j].bounds_reprojected)) {
        info.any_overlap = true;
      }
    }
  }
  return info;
}

// Given extents with bounds_native and horizontal_wkt already populated,
// choose a reference CRS (override_wkt if provided, else the most common
// horizontal_wkt across all extents), reproject every extent's native bounds
// into that CRS to fill bounds_reprojected, then detect overlaps and CRS
// mismatches. Returns the TileModeInfo and sets bounds_reprojected in-place.
inline TileModeInfo analyze_extents(std::vector<LASFileExtent>& extents,
                                    const std::string& override_wkt = "") {
  std::string target_wkt = override_wkt;
  if (target_wkt.empty()) {
    std::unordered_map<std::string, std::size_t> counts;
    for (const LASFileExtent& e : extents) {
      if (!e.horizontal_wkt.empty()) counts[e.horizontal_wkt]++;
    }
    std::size_t best = 0;
    for (const auto& [wkt, n] : counts) {
      if (n > best) {
        best = n;
        target_wkt = wkt;
      }
    }
  }

  for (LASFileExtent& e : extents) {
    if (!target_wkt.empty() && !e.native_wkt.empty() && !wkt_matches(e.native_wkt, target_wkt)) {
      try {
        e.bounds_reprojected = reproject_extent(static_cast<const Extent2D&>(e.bounds_native),
                                                e.native_wkt, target_wkt);
      } catch (const std::exception&) {
        e.bounds_reprojected = static_cast<const Extent2D&>(e.bounds_native);
      }
    } else {
      e.bounds_reprojected = static_cast<const Extent2D&>(e.bounds_native);
    }
  }

  return detect_tile_mode_needed(extents);
}

// Load metadata and reprojected bounds for each input file. `override_crs`
// behaves as in the main pipeline: when non-empty it wins over anything
// embedded in the file. `output_crs_wkt` is the WKT each file's bounds will
// be reprojected into for overlap detection and tile placement. When the
// provided output CRS is empty, the first input file's own CRS is used.
inline std::vector<LASFileExtent> load_input_extents(const std::vector<fs::path>& files,
                                                     const std::string& override_crs,
                                                     std::string& output_crs_wkt,
                                                     ProgressTracker&& progress_tracker) {
  START_TRACKER("loading input extents");
  std::vector<LASFileExtent> extents;
  extents.reserve(files.size());

  const std::string override_wkt = user_crs_to_wkt(override_crs);

  for (size_t i = 0; i < files.size(); i++) {
    const fs::path& f = files[i];
    progress_tracker.text_update(f.filename().string());
    ProgressTracker file_tracker = SUBTRACKER(static_cast<double>(i) / files.size(),
                                              static_cast<double>(i + 1) / files.size());

    LASFileExtent extent;
    extent.path = f;
    extent.override_crs = override_crs;

    {
      LASFile las_native(f, SUBTRACKER(0.0, 0.5, file_tracker), "");
      extent.native_wkt = las_native.projection().to_string();
      extent.horizontal_wkt = override_wkt.empty() ? extent.native_wkt : override_wkt;
      if (override_wkt.empty() && !extent.native_wkt.empty() && las_native.filename_epsg()) {
        progress_tracker.text_update(
            f.filename().string() +
            " has no embedded CRS; using EPSG:" + std::to_string(*las_native.filename_epsg()) +
            " from its ELVIS file name. Set 'override_crs' if this is wrong.");
      }
    }

    if (extent.native_wkt.empty() && override_wkt.empty())
      Fail("LAS file " + f.string() + " has no embedded CRS. Set 'override_crs' in the config.");

    // Read with override for the actual bounds (CRS metadata may differ).
    {
      LASFile las(f, SUBTRACKER(0.5, 1.0, file_tracker), override_crs);
      extent.bounds_native = las.bounds();
      extent.point_count = las.header_point_count();
    }
    extents.push_back(std::move(extent));
  }

  if (output_crs_wkt.empty()) {
    if (!override_wkt.empty()) {
      output_crs_wkt = override_wkt;
    } else if (!extents.empty()) {
      output_crs_wkt = extents.front().horizontal_wkt;
    }
  }

  for (LASFileExtent& extent : extents) {
    extent.bounds_reprojected = reproject_extent(static_cast<const Extent2D&>(extent.bounds_native),
                                                 extent.native_wkt, output_crs_wkt);
  }

  return extents;
}

// Compute the union extent in output CRS over all extents.
inline Extent2D union_extent(const std::vector<LASFileExtent>& extents) {
  Extent2D out;
  for (const LASFileExtent& m : extents) {
    out.grow(m.bounds_reprojected);
  }
  return out;
}

// Snap `value` down to a multiple of `step`.
inline double snap_down(double value, double step) { return std::floor(value / step) * step; }

// Snap `value` up to a multiple of `step`.
inline double snap_up(double value, double step) { return std::ceil(value / step) * step; }

struct Tile {
  // Axis-aligned tile extent in the output CRS, not including border.
  Extent2D extent;
  // Output directory name for this tile. When empty, falls back to the
  // SW-corner-based `tile_<sw_x>_<sw_y>` naming.
  std::string name;

  std::string output_name() const {
    if (!name.empty()) return name;
    const long long sw_x = static_cast<long long>(std::llround(extent.minx));
    const long long sw_y = static_cast<long long>(std::llround(extent.miny));
    return "tile_" + std::to_string(sw_x) + "_" + std::to_string(sw_y);
  }
};

// Build one Tile per input file, using the file's reprojected extent as the
// tile extent and the file stem as the output directory name. Used for the
// non-tiled ("one output per input file") mode.
inline std::vector<Tile> tiles_per_file(const std::vector<LASFileExtent>& extents) {
  std::vector<Tile> tiles;
  tiles.reserve(extents.size());
  for (const LASFileExtent& e : extents) {
    tiles.push_back({e.bounds_reprojected, e.path.stem().string()});
  }
  return tiles;
}

// Read points from every overlapping input file into a single LASData whose
// bounds span tile+border in the output CRS. Points from files in a
// different CRS are reprojected on the fly.
inline LASData read_tile_from_inputs(const Extent2D& tile_extent, double border_width,
                                     const std::vector<LASFileExtent>& all_extents,
                                     const std::string& output_crs_wkt,
                                     ProgressTracker&& progress_tracker) {
  START_TRACKER("reading tile inputs");
  Extent2D bordered_extent = tile_extent;
  bordered_extent.minx -= border_width;
  bordered_extent.maxx += border_width;
  bordered_extent.miny -= border_width;
  bordered_extent.maxy += border_width;

  std::vector<const LASFileExtent*> overlapping;
  for (const LASFileExtent& extent : all_extents) {
    if (extent.bounds_reprojected.overlaps(bordered_extent)) {
      overlapping.push_back(&extent);
    }
  }

  std::vector<blaze::memory_tracker::LasVector<LASPoint>> parts;

  const size_t overlapping_count = overlapping.size();
  const double inputs_end = overlapping_count > 1 ? 0.9 : 1.0;

  for (size_t i = 0; i < overlapping_count; i++) {
    const LASFileExtent& extent = *overlapping[i];
    ProgressTracker sub =
        progress_tracker.subtracker(static_cast<double>(i) / overlapping_count * inputs_end,
                                    static_cast<double>(i + 1) / overlapping_count * inputs_end,
                                    extent.path.filename().string());
    START_TRACKER(sub, to_string("Reading tile input ", i + 1, "/", overlapping_count, ": ",
                                 extent.path.filename().string()));

    const bool same_crs = wkt_matches(extent.native_wkt, output_crs_wkt);
    Extent2D filter_bounds =
        same_crs ? bordered_extent
                 : reproject_extent(bordered_extent, output_crs_wkt, extent.native_wkt);

    LASData src(extent.path, SUBTRACKER(0.0, 0.8, sub), /*skip_reading_points=*/false,
                /*bounds=*/filter_bounds);

    // Single file with matching CRS — already filtered by bounds during read.
    // Return directly; the point extent already reflects the filter, so no copy
    // needed. Just fix m_original_bounds so export_bounds() doesn't average in
    // the full file extent.
    if (overlapping.size() == 1 && same_crs) {
      // Clip to the actual extent of the source — avoids empty border cells
      // when the file doesn't extend beyond the tile edge.
      Extent2D clipped = bordered_extent;
      const auto& b = src.bounds();
      clipped.minx = std::max(clipped.minx, b.minx);
      clipped.maxx = std::min(clipped.maxx, b.maxx);
      clipped.miny = std::max(clipped.miny, b.miny);
      clipped.maxy = std::min(clipped.maxy, b.maxy);
      src.set_bounds(clipped, tile_extent);
      progress_tracker.text_update(to_string("Tile read ", src.n_points(),
                                             " points from single file ",
                                             extent.path.filename().string()));
      return src;
    }

    blaze::memory_tracker::LasVector<LASPoint> file_points;

    if (same_crs) {
      file_points = src.take_points();
    } else {
      ProgressTracker reproject_tracker = SUBTRACKER(0.85, 0.95, sub);
      START_TRACKER(reproject_tracker,
                    to_string("Reprojecting points from ", extent.path.filename().string()));
      file_points.reserve(src.n_points());
      auto ct = make_coord_transform(extent.native_wkt, output_crs_wkt);
      for (const LASPoint& pt : src) {
        double x = pt.x(), y = pt.y(), z = pt.z();
        if (ct) {
          int status = 0;
          if (!ct->Transform(1, &x, &y, &z, &status) || !status || !std::isfinite(x) ||
              !std::isfinite(y) || !std::isfinite(z))
            continue;
        }
        if (!bordered_extent.contains(x, y)) continue;
        file_points.emplace_back(x, y, z, pt.intensity(), pt.classification());
      }
    }

    sub.text_update(to_string("Tile read ", file_points.size(), " points from ",
                              extent.path.filename().string()));
    if (!file_points.empty()) {
      parts.push_back(std::move(file_points));
    }
  }

  std::size_t total_points = 0;
  for (const blaze::memory_tracker::LasVector<LASPoint>& part : parts) {
    total_points += part.size();
  }

  blaze::memory_tracker::LasVector<LASPoint> merged;
  merged.reserve(total_points);
  if (!parts.empty()) {
    ProgressTracker merge_tracker =
        progress_tracker.subtracker(inputs_end, 1.0, "merge tile inputs");
    START_TRACKER(merge_tracker, "merging tile inputs");
    for (size_t p = 0; p < parts.size(); p++) {
      merged.insert(merged.end(), std::make_move_iterator(parts[p].begin()),
                    std::make_move_iterator(parts[p].end()));
      parts[p].clear();
      parts[p].shrink_to_fit();
      merge_tracker.set_proportion(static_cast<double>(p + 1) / parts.size());
    }
  }
  parts.clear();

  LASData tile_data(tile_extent, GeoProjection(output_crs_wkt));
  tile_data.adopt_points(std::move(merged));
  tile_data.set_bounds(bordered_extent, tile_extent);
  return tile_data;
}

inline std::vector<Tile> compute_tiles(const Extent2D& overall, double tile_size,
                                       const std::vector<LASFileExtent>& extents = {}) {
  AssertGT(tile_size, 0.0);
  std::vector<Tile> tiles;
  const double minx = snap_down(overall.minx, tile_size);
  const double miny = snap_down(overall.miny, tile_size);
  const double maxx = snap_up(overall.maxx, tile_size);
  const double maxy = snap_up(overall.maxy, tile_size);
  const long long nx =
      std::max<long long>(1, static_cast<long long>(std::llround((maxx - minx) / tile_size)));
  const long long ny =
      std::max<long long>(1, static_cast<long long>(std::llround((maxy - miny) / tile_size)));
  tiles.reserve(static_cast<size_t>(nx * ny));
  for (long long iy = 0; iy < ny; iy++) {
    for (long long ix = 0; ix < nx; ix++) {
      Extent2D tile_extent{minx + ix * tile_size, minx + (ix + 1) * tile_size,
                           miny + iy * tile_size, miny + (iy + 1) * tile_size};
      if (!extents.empty()) {
        const bool any_overlap = std::any_of(
            extents.begin(), extents.end(),
            [&](const LASFileExtent& e) { return e.bounds_reprojected.overlaps(tile_extent); });
        if (!any_overlap) continue;
      }
      tiles.push_back({tile_extent, ""});
    }
  }
  return tiles;
}
```


