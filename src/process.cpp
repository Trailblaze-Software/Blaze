#include "process.hpp"

#include <numbers>

#include "cliff/cliff.hpp"
#include "contour/contour_gen.hpp"
#include "contour/form_lines.hpp"
#include "contour/slope_lines.hpp"
#include "crt/crt.hpp"
#include "grid/grid_ops.hpp"
#include "grid/img_grid.hpp"
#include "io/gpkg.hpp"
#include "io/omap.hpp"
#include "isom/colors.hpp"
#include "las/binned_points.hpp"
#include "las/las_file.hpp"
#include "las/las_point.hpp"
#include "lib/grid/grid.hpp"
#include "lib/vegetation/vegetation.hpp"
#include "methods/hill_shade/slope.hpp"
#include "methods/water/water.hpp"
#include "tif/tif.hpp"
#include "utilities/progress_tracker.hpp"
#include "vegetation/vector_vege_render.hpp"
#include "vegetation/vegetation_polygon.hpp"

enum class GroundMethod { LOWER_BOUND, LOWEST_POINT, INTERPOLATE };

GeoGrid<double> get_pixel_heights(const GeoGrid<std::optional<LASPoint>>& ground_points,
                                  GroundMethod method = GroundMethod::LOWEST_POINT) {
  GeoGrid<double> ground(ground_points.width(), ground_points.height(),
                         GeoTransform(ground_points.transform()),
                         GeoProjection(ground_points.projection()));
#pragma omp parallel for
  for (size_t i = 0; i < ground.height(); i++) {
    for (size_t j = 0; j < ground.width(); j++) {
      if (ground_points[{j, i}]) {
        if (method == GroundMethod::LOWEST_POINT) {
          ground[{j, i}] = ground_points[{j, i}]->z();
        } else {
          Fail("Not implemented");
        }
      } else {
        ground[{j, i}] = std::numeric_limits<double>::max();
      }
    }
  }
  return ground;
}

// Downsample a binary mask grid by `factor` using "any" aggregation: an output
// cell is set if any of the input sub-cells were set. Used to bring the
// buildings mask onto the same resolution as the smooth-ground DEM (slope,
// hill-shade, etc.) for export.
static GeoGrid<std::optional<std::byte>> downsample_mask_any(
    const GeoGrid<std::optional<std::byte>>& grid, size_t factor) {
  if (factor == 0) {
    Fail("downsample_mask_any factor must be > 0");
  }
  if (grid.transform().dx() != -grid.transform().dy()) {
    Fail("downsample_mask_any requires square pixels (dx == -dy)");
  }
  GeoGrid<std::optional<std::byte>> result(
      (grid.width() + factor - 1) / factor, (grid.height() + factor - 1) / factor,
      grid.transform().with_new_resolution(grid.transform().dx() * factor),
      GeoProjection(grid.projection()));
#pragma omp parallel for
  for (size_t i = 0; i < result.height(); i++) {
    for (size_t j = 0; j < result.width(); j++) {
      bool any_set = false;
      for (size_t k = 0; k < factor && i * factor + k < grid.height() && !any_set; k++) {
        for (size_t l = 0; l < factor && j * factor + l < grid.width(); l++) {
          if (grid[{j * factor + l, i * factor + k}]) {
            any_set = true;
            break;
          }
        }
      }
      result[{j, i}] = any_set ? std::optional<std::byte>{std::byte{0}} : std::nullopt;
    }
  }
  return result;
}

GeoGrid<double> adjust_ground_to_slope(const GeoGrid<double>& grid) {
  GeoGrid<double> result(grid.width(), grid.height(), GeoTransform(grid.transform()),
                         GeoProjection(grid.projection()));

  result.copy_from(grid);
  // Need at least one interior cell in each dimension to compute a central difference.
  // Skip adjustment for degenerate/tiny grids to avoid size_t underflow in the loop bounds.
  if (grid.width() < 3 || grid.height() < 3) {
    return result;
  }
  for (size_t i = 1; i < grid.height() - 1; i++) {
    for (size_t j = 1; j < grid.width() - 1; j++) {
      if (!std::isfinite(grid[{j, i}])) {
        continue;
      }
      const double west = grid[{j - 1, i}];
      const double east = grid[{j + 1, i}];
      const double north = grid[{j, i - 1}];
      const double south = grid[{j, i + 1}];
      if (!std::isfinite(west) || !std::isfinite(east) || !std::isfinite(north) ||
          !std::isfinite(south)) {
        continue;
      }
      // The minimum point in each bin is at the downhill edge (half a bin away from center)
      // To correct from edge value to center value, we need to raise the edge value by the gradient
      // times the offset The correction accounts for the offset (half bin size) times the gradient
      result[{j, i}] = grid[{j, i}] + 0.25 * (std::abs(east - west) + std::abs(south - north));
    }
  }
  return result;
}

void process_las_file(const fs::path& las_filename, const Config& config,
                      ProgressTracker&& progress_tracker) {
  START_TRACKER("processing " + las_filename.string());
  fs::path output_dir = config.output_path() / las_filename.stem();
  fs::create_directories(output_dir);

  LASData las_file = LASData::with_border(las_filename, config.border_width, SUBTRACKER(0.0, 0.4),
                                          config.override_crs);
  process_las_data(las_file, output_dir, config, SUBTRACKER(0.4, 1.0));
}

void process_las_data(LASData& las_file, const fs::path& output_dir, const Config& config,
                      ProgressTracker&& progress_tracker) {
  START_TRACKER("processing " + output_dir.filename().string());
  const double bin_resolution = config.grid.bin_resolution;
  const unsigned int downsample_factor = config.grid.downsample_factor;
  const BinnedPoints binned_points =
      BinnedPoints(las_file, bin_resolution, downsample_factor, SUBTRACKER(0.0, 0.5));

  const GeoGrid<bool> coverage_mask = compute_lidar_coverage_mask(
      binned_points.width(), binned_points.height(), binned_points.transform(),
      binned_points.projection(),
      [&](size_t col, size_t row) { return binned_points[{col, row}].empty(); },
      SUBTRACKER(0.5, 0.51, progress_tracker));

  // Export extent: bounding box of the LiDAR coverage mask, clipped to export bounds.
  const Extent2D data_ext = coverage_extent(coverage_mask).intersection(las_file.export_bounds());

  GeoGrid<std::optional<LASPoint>> ground_points(binned_points.width(), binned_points.height(),
                                                 GeoTransform(binned_points.transform()),
                                                 GeoProjection(las_file.projection()));

  GeoGrid<std::optional<std::byte>> buildings = GeoGrid<std::optional<std::byte>>(
      ground_points.width(), ground_points.height(), GeoTransform(ground_points.transform()),
      GeoProjection(ground_points.projection()));

  GeoGrid<RGBColor> ground_intensity_img(ground_points.width(), ground_points.height(),
                                         GeoTransform(ground_points.transform()),
                                         GeoProjection(las_file.projection()));

  GeoGrid<std::optional<std::byte>> water = GeoGrid<std::optional<std::byte>>(
      ground_points.width(), ground_points.height(), GeoTransform(ground_points.transform()),
      GeoProjection(ground_points.projection()));

  {
    ProgressTracker min_finding = progress_tracker.subtracker(0.51, 0.61);
    START_TRACKER(min_finding, "min finding");
    bool only_classified_ground = config.ground.use_only_ground_class;
    // Whether any point in the tile is classified (class 2+). If none are, the
    // input is unclassified and use_only_ground_class can never find ground.
    bool any_points = false;
    bool any_classified = false;
#pragma omp parallel for reduction(|| : any_points, any_classified)
    for (size_t i = 0; i < binned_points.height(); i++) {
      for (size_t j = 0; j < binned_points.width(); j++) {
        bool is_building = false;
        bool is_water = false;
        double min = std::numeric_limits<double>::infinity();
        std::optional<LASPoint> min_point = std::nullopt;
        for (const LASPoint& las_point : binned_points[{j, i}]) {
          if (las_point.z() < min && (las_point.classification() == LASClassification::Ground ||
                                      !only_classified_ground)) {
            min = las_point.z();
            min_point = las_point;
            uint8_t intensity = std::clamp(
                (double)(las_point.intensity() - config.ground.min_ground_intensity) /
                    (config.ground.max_ground_intensity - config.ground.min_ground_intensity) *
                    255.0,
                0.0, 255.0);
            ground_intensity_img[{j, i}] = RGBColor(intensity, intensity, intensity);
          }
          if (las_point.classification() == LASClassification::Building) {
            is_building = true;
          } else if (las_point.classification() == LASClassification::Water) {
            is_water = true;
          }
          any_classified =
              any_classified ||
              (las_point.classification() != LASClassification::CreatedNeverClassified &&
               las_point.classification() != LASClassification::Unclassified);
        }
        any_points = any_points || !binned_points[{j, i}].empty();
        ground_points[{j, i}] = min_point;
        buildings[{j, i}] = is_building ? std::optional<std::byte>{std::byte{0}} : std::nullopt;
        water[{j, i}] = is_water ? std::optional<std::byte>{std::byte{0}} : std::nullopt;
      }
    }
    if (only_classified_ground && any_points && !any_classified) {
      throw NoGroundPointsError(
          "No classified points found in " + output_dir.filename().string() +
          ", so no ground and no terrain can be produced. The input is unclassified, e.g. an ELVIS "
          "'C0' or photogrammetric 'PHO' point cloud; classified LiDAR ('LID...-C3') gives the "
          "best results. To continue anyway, turn off 'Ground class only' "
          "(use_only_ground_class) to use the lowest point in each cell; terrain will then "
          "follow vegetation and buildings wherever no ground is visible.");
    }
  }

  GeoGrid<double> ground = get_pixel_heights(ground_points);
  apply_coverage_mask(ground, coverage_mask);

  write_to_tif(ground_intensity_img.slice(data_ext), output_dir / "ground_intensity.tif",
               SUBTRACKER(0.62, 0.63));

  const double fine_outlier_threshold =
      config.ground.outlier_threshold_m > 0.0 ? config.ground.outlier_threshold_m : bin_resolution;
  const double smooth_outlier_threshold =
      config.ground.outlier_threshold_m > 0.0
          ? config.ground.outlier_threshold_m * static_cast<double>(downsample_factor)
          : bin_resolution * static_cast<double>(downsample_factor);
  remove_outliers(ground, SUBTRACKER(0.63, 0.64), fine_outlier_threshold);

  interpolate_holes(ground, SUBTRACKER(0.64, 0.65));

  // Adjust ground estimate to account for bias from taking minimum point in each bin
  ground = adjust_ground_to_slope(ground);

  write_to_tif(ground.slice(data_ext), output_dir / "ground.tif", SUBTRACKER(0.65, 0.66),
               /*include_vertical_crs=*/true);

  if (config.grid.export_fine_slope) {
    ProgressTracker fine_slope_tracker = progress_tracker.subtracker(0.66, 0.67, "fine slope");
    GeoGrid<double> fine_slope_grid = slope(ground, SUBTRACKER(0.0, 0.5, fine_slope_tracker));
    write_to_image_tif(fine_slope_grid.slice(data_ext), output_dir / "fine_slope.tif",
                       SUBTRACKER(0.5, 1.0, fine_slope_tracker),
                       std::optional<double>(std::numbers::pi / 2), std::optional<double>(0.0));
  }

  // Export buildings.tif at the smooth-ground resolution (bin_resolution *
  // downsample_factor) to match slope.tif / smooth_ground.tif.
  // The internal `buildings` grid is kept at bin_resolution so that the
  // building_color raster drawn onto the final image preserves fine outlines.
  if (downsample_factor > 1) {
    GeoGrid<std::optional<std::byte>> buildings_export =
        downsample_mask_any(buildings, downsample_factor);
    write_to_tif(buildings_export.slice(data_ext), output_dir / "buildings.tif",
                 SUBTRACKER(0.67, 0.68));
  } else {
    write_to_tif(buildings.slice(data_ext), output_dir / "buildings.tif", SUBTRACKER(0.67, 0.68));
  }
  write_to_tif(water.slice(data_ext), output_dir / "water.tif", SUBTRACKER(0.68, 0.69));

  GeoGrid<double> smooth_ground = downsample(ground, downsample_factor, SUBTRACKER(0.69, 0.7));
  if (downsample_factor > 1) {
    enforce_downsample_nodata(smooth_ground, ground, downsample_factor);
  }
  remove_outliers(smooth_ground, SUBTRACKER(0.7, 0.71), smooth_outlier_threshold);

  write_to_tif(smooth_ground.slice(data_ext), output_dir / "smooth_ground.tif",
               SUBTRACKER(0.72, 0.73),
               /*include_vertical_crs=*/true);

  {
    ProgressTracker slope_tracker = progress_tracker.subtracker(0.73, 0.74, "slope");
    GeoGrid<double> slope_grid = slope(smooth_ground, SUBTRACKER(0.0, 0.5, slope_tracker));
    write_to_image_tif(slope_grid.slice(data_ext), output_dir / "slope.tif",
                       SUBTRACKER(0.5, 1.0, slope_tracker),
                       std::optional<double>(std::numbers::pi / 2), std::optional<double>(0.0));
  }

  // Build the contour DEM by further downsampling the smooth ground DEM.
  // contour_downsample_factor() is the integer ratio between the requested
  // contour DEM resolution and the smooth-ground resolution (always >= 1).
  // When the factor is 1 the contour DEM is just the smooth ground.
  const unsigned int contour_factor = config.grid.contour_downsample_factor();
  GeoGrid<double> contour_dem =
      contour_factor <= 1 ? smooth_ground
                          : downsample(smooth_ground, contour_factor, SUBTRACKER(0.74, 0.75));
  if (contour_factor > 1) {
    enforce_downsample_nodata(contour_dem, smooth_ground, contour_factor);
  }

  std::vector<Contour> contours =
      generate_contours(contour_dem, config.contours, SUBTRACKER(0.75, 0.76));

  std::vector<Stream> stream_path =
      stream_paths(smooth_ground, config.water, SUBTRACKER(0.76, 0.77));

  const std::vector<Coordinate2D<size_t>> sinks =
      identify_sinks(contour_dem, config.water.sink_depth_m, config.water.sink_min_area_m2,
                     SUBTRACKER(0.77, 0.775));
  GeoGrid<double> filled = fill_depressions(contour_dem, SUBTRACKER(0.775, 0.78), sinks);
  write_to_tif(filled.slice(data_ext), output_dir / "filled_dem.tif", SUBTRACKER(0.78, 0.785),
               /*include_vertical_crs=*/true);

  double contour_points_resolution = 20;
  GeoGrid<std::vector<std::shared_ptr<ContourPoint>>> contour_points(
      num_cells_by_distance(contour_dem.width_m(), contour_points_resolution) + 1,
      num_cells_by_distance(contour_dem.height_m(), contour_points_resolution) + 1,
      GeoTransform(contour_dem.transform().pixel_to_projection({0, 0}), contour_points_resolution),
      GeoProjection(las_file.projection()));

  std::vector<std::shared_ptr<ContourPoint>> all_contour_points;

  for (const Contour& contour : contours) {
    ContourPoint* last_point = nullptr;
    for (size_t i = 0; i < contour.points().size(); i++) {
      const Coordinate2D<double>& point = contour.points().at(i);
      std::shared_ptr<ContourPoint> contour_point =
          std::make_shared<ContourPoint>(point.x(), point.y(), contour.height());
      if (last_point) {
        contour_point->set_previous(last_point);
        last_point->set_next(contour_point.get());
      }
      contour_points[contour_points.transform().projection_to_pixel(point)].emplace_back(
          contour_point);
      all_contour_points.emplace_back(contour_point);
      last_point = contour_point.get();
    }
  }

#pragma omp parallel for
  for (size_t i = 0; i < contour_points.height(); i++) {
    for (size_t j = 0; j < contour_points.width(); j++) {
      std::vector<std::shared_ptr<ContourPoint>>& points = contour_points[{j, i}];
      for (std::shared_ptr<ContourPoint>& point : points) {
        point->find_up_down(contour_points);
      }
    }
  }

  // The contours as mapped: form lines only where they add to the contours. The
  // images keep them all (final_img*_extra_contours.tif).
  std::vector<std::vector<Coordinate2D<double>>> creeks;
  for (const Stream& stream : stream_path) creeks.push_back(stream.coords);
  const std::vector<Contour> map_contours =
      config.render.select_form_lines
          ? form_lines::select_form_lines(contours, config.contours, contour_dem,
                                          config.render.map_spec, creeks)
          : contours;
  const std::vector<Contour> trimmed_contours =
      trim_contours(map_contours, las_file.original_bounds());

  {
    GPKGWriter writer((output_dir / "slope_lines.gpkg").string(), las_file.projection().to_string(),
                      slope_lines::layer_for("101_Contour", config.render.map_spec), wkbPoint);
    if (config.render.slope_lines) {
      for (const slope_lines::SlopeLine& line :
           slope_lines::place_slope_lines(map_contours, config.contours, contour_dem,
                                          las_file.original_bounds(), config.render.map_spec)) {
        writer.write_point(line.layer, "", line.anchor, {{"azimuth", line.azimuth()}});
      }
    }
  }

  {
    std::vector<Contour> oriented_contours = map_contours;
#pragma omp parallel for
    for (size_t i = 0; i < oriented_contours.size(); i++) {
      oriented_contours[i].orient_consistent(contour_dem);
    }

    // Write contours to GPKG (always create file, even if empty)
    GPKGWriter writer((output_dir / "contours.gpkg").string(), las_file.projection().to_string(),
                      "Contour");
    for (const Contour& contour : oriented_contours) {
      if (contour.points().size() > 1) {
        writer.write_polyline(contour.to_polyline(config.contours),
                              {{"elevation", contour.height()}});
      }
    }
  }

  // Write trimmed contours to GPKG
  {
    std::vector<Contour> oriented_trimmed_contours = trimmed_contours;
#pragma omp parallel for
    for (size_t i = 0; i < oriented_trimmed_contours.size(); i++) {
      oriented_trimmed_contours[i].orient_consistent(contour_dem);
    }

    // Write trimmed contours to GPKG (always create file, even if empty)
    GPKGWriter writer((output_dir / "trimmed_contours.gpkg").string(),
                      las_file.projection().to_string(), "Contour");
    for (const Contour& contour : oriented_trimmed_contours) {
      if (contour.points().size() > 1) {
        writer.write_polyline(contour.to_polyline(config.contours),
                              {{"elevation", contour.height()}});
      }
    }
  }
  write_crt(output_dir / "contours.gpkg", config.render.map_spec, SUBTRACKER(0.785, 0.786));

  // Write streams to GPKG
  {
    GPKGWriter writer((output_dir / "streams.gpkg").string(), las_file.projection().to_string(),
                      "streams");
    for (const Stream& stream : stream_path) {
      writer.write_polyline(Polyline{.layer = "streams",
                                     .name = std::to_string(stream.catchment),
                                     .vertices = stream.coords},
                            {{"catchment", stream.catchment}});
    }
  }

  // VEGE
  // Vegetation maps are produced at vegetation_grid_resolution. We compute
  // blocked-proportion at the underlying bin_resolution (so each LiDAR point
  // contributes to the cell it actually falls in) and then aggregate to the
  // coarser vegetation grid via mean downsampling.
  const unsigned int veg_factor = config.grid.vegetation_aggregation_factor();
  std::map<std::string, GeoGrid<float>> vege_maps;
  std::vector<VegePolygon> vege_polygons;
  {
    ProgressTracker vege_tracker = progress_tracker.subtracker(0.786, 0.88, "vegetation");
    const size_t vege_config_count = config.vege.height_configs.size();
    for (size_t vege_config_index = 0; vege_config_index < vege_config_count; ++vege_config_index) {
      const VegeHeightConfig& vege_config = config.vege.height_configs[vege_config_index];
      const double map_start =
          vege_config_count > 0 ? 0.55 * static_cast<double>(vege_config_index) / vege_config_count
                                : 0.0;
      const double map_end =
          vege_config_count > 0
              ? 0.55 * static_cast<double>(vege_config_index + 1) / vege_config_count
              : 0.55;
      ProgressTracker map_tracker =
          vege_tracker.subtracker(map_start, map_end, "vegetation map: " + vege_config.name);
      const GeoGrid<std::optional<float>> blocked_proportion = get_blocked_proportion(
          binned_points, ground, vege_config, SUBTRACKER(0.0, 0.3, map_tracker));
      fs::create_directories(output_dir / "raw_vege");

      auto float01_to_byte_grid = [](const GeoGrid<float>& grid) {
        GeoGrid<std::byte> out(grid.width(), grid.height(), GeoTransform(grid.transform()),
                               GeoProjection(grid.projection()));
#pragma omp parallel for
        for (size_t i = 0; i < grid.height(); i++) {
          for (size_t j = 0; j < grid.width(); j++) {
            const float v = grid[{j, i}];
            if (!std::isfinite(v)) {
              out[{j, i}] = std::byte(0);
              continue;
            }
            const float clamped = std::clamp(v, 0.0f, 1.0f);
            const int scaled = static_cast<int>(std::lround(clamped * 255.0f));
            out[{j, i}] = static_cast<std::byte>(std::clamp(scaled, 0, 255));
          }
        }
        return out;
      };

      // Raw blocked-proportion (0..1) at vegetation resolution, exported as Byte.
      // We convert optional<float> to float with NaNs for nodata so downsample()
      // can ignore missing values (it only includes finite values in the mean).
      GeoGrid<float> raw_bp_float(blocked_proportion.width(), blocked_proportion.height(),
                                  GeoTransform(blocked_proportion.transform()),
                                  GeoProjection(blocked_proportion.projection()));
#pragma omp parallel for
      for (size_t i = 0; i < blocked_proportion.height(); i++) {
        for (size_t j = 0; j < blocked_proportion.width(); j++) {
          raw_bp_float[{j, i}] = blocked_proportion[{j, i}].has_value()
                                     ? *blocked_proportion[{j, i}]
                                     : std::numeric_limits<float>::quiet_NaN();
        }
      }
      const GeoGrid<float> raw_vege_grid = [&]() {
        if (veg_factor <= 1) {
          return std::move(raw_bp_float);
        }
        return downsample(raw_bp_float, veg_factor, SUBTRACKER(0.3, 0.45, map_tracker),
                          DownsampleMethod::MEAN);
      }();
      {
        write_to_tif(float01_to_byte_grid(raw_vege_grid).slice(data_ext),
                     output_dir / "raw_vege" / (vege_config.name + ".tif"),
                     SUBTRACKER(0.45, 0.5, map_tracker));
      }

      const GeoGrid<float> smooth_blocked_proportion = low_pass(
          blocked_proportion, vege_config.smooth_radius, SUBTRACKER(0.5, 0.65, map_tracker));
      const GeoGrid<float> vege_grid = [&]() {
        if (veg_factor <= 1) {
          return smooth_blocked_proportion;
        }
        return downsample(smooth_blocked_proportion, veg_factor, SUBTRACKER(0.65, 0.8, map_tracker),
                          DownsampleMethod::MEAN);
      }();
      write_to_tif(float01_to_byte_grid(vege_grid).slice(data_ext),
                   output_dir / "raw_vege" / ("smoothed_" + vege_config.name + ".tif"),
                   SUBTRACKER(0.8, 0.95, map_tracker));

      // Keep float vegetation grid for the coloring stage.
      vege_maps.emplace(vege_config.name, std::move(vege_grid));
    }

    // --- Vegetation polygon export ---
    vege_polygons =
        generate_vege_polygons(config.vege, vege_maps, SUBTRACKER(0.55, 0.85, vege_tracker));
    trim_vege_polygons_to_extent(vege_polygons, data_ext, SUBTRACKER(0.85, 0.92, vege_tracker),
                                 {data_ext, las_file.original_bounds()}, 0.01);
    if (!vege_polygons.empty()) {
      write_vege_polygons_gpkg(vege_polygons, output_dir / "vegetation.gpkg",
                               las_file.projection().to_string(),
                               SUBTRACKER(0.92, 0.98, vege_tracker));
      write_crt(output_dir / "vegetation.gpkg", config.render.map_spec,
                SUBTRACKER(0.98, 1.0, vege_tracker));
    }
  }  // vege_tracker destructor advances progress to 0.88

  // vege_color is at vegetation_grid_resolution (matching the aggregated
  // vege_maps), so its dimensions are the bin grid divided by veg_factor.
  const size_t vege_color_width = (binned_points.width() + veg_factor - 1) / veg_factor;
  const size_t vege_color_height = (binned_points.height() + veg_factor - 1) / veg_factor;
  GeoGrid<RGBColor> vege_color(
      vege_color_width, vege_color_height,
      GeoTransform(binned_points.transform().with_new_resolution(bin_resolution * veg_factor)),
      GeoProjection(binned_points.projection()));

  GeoGrid<RGBColor> building_color(buildings.width(), buildings.height(),
                                   GeoTransform(buildings.transform()),
                                   GeoProjection(buildings.projection()));
  GeoGrid<RGBColor> water_color(water.width(), water.height(), GeoTransform(water.transform()),
                                GeoProjection(water.projection()));

  vege_color.fill(to_rgb(config.vege.background_color));
  const RGBColor building_rgb = to_rgb(config.buildings.color);
  const RGBColor water_rgb = to_rgb(config.water.classified_overlay_color);
#pragma omp parallel for
  for (size_t i = 0; i < buildings.height(); i++) {
    for (size_t j = 0; j < buildings.width(); j++) {
      if (buildings[{j, i}]) building_color[{j, i}] = building_rgb;
      if (water[{j, i}]) water_color[{j, i}] = water_rgb;
    }
  }
  // Overlay vegetation height-config colours on top of the open-land background.
  for (const VegeHeightConfig& vege_config : config.vege.height_configs) {
#pragma omp parallel for
    for (size_t i = 0; i < vege_maps.at(vege_config.name).height(); i++) {
      for (size_t j = 0; j < vege_maps.at(vege_config.name).width(); j++) {
        std::optional<ColorVariant> color =
            vege_config.pick_from_blocked_proportion(vege_maps.at(vege_config.name)[{j, i}]);
        if (color) {
          vege_color[{j, i}] = to_rgb(color.value());
        }
      }
    }
  }
  mask_outside_coverage(vege_color, coverage_mask, RGBColor(0, 0, 0, 0));
  write_to_tif(vege_color.slice(data_ext), output_dir / "vege_color.tif", SUBTRACKER(0.88, 0.885));

  constexpr double INCHES_PER_METER = 39.3701;
  double render_pixel_resolution = config.render.scale / config.render.dpi / INCHES_PER_METER;

  const auto make_render_img = [&]() {
    return GeoImgGrid(
        num_cells_by_distance(ground.width() * ground.transform().dx(), render_pixel_resolution),
        num_cells_by_distance(ground.height() * ground.transform().dy(), render_pixel_resolution),
        GeoTransform(vege_color.transform().with_new_resolution(render_pixel_resolution)),
        GeoProjection(vege_color.projection()));
  };

  const double line_width_scale = config.render.scale / 1000.0;

  const auto draw_base_overlays = [&](GeoImgGrid& img, ProgressTracker& tracker) {
    img.draw(water_color, SUBTRACKER(0.0, 0.25, tracker), GeoGridCompositeMode::OpaqueCopy);

    {
      ProgressTracker contour_tracker = tracker.subtracker(0.25, 0.6, "drawing contours");
      for (const Contour& contour : contours) {
        if (config.contours.layer_name_from_height(contour.height()) == "103_Form_Line") {
          continue;
        }
        const ContourConfig& contour_config = config.contours.pick_from_height(contour.height());
        draw_geo_polyline(img, contour.points(), contour_config.color,
                          contour_config.width * line_width_scale);
      }
    }

    img.draw_streams(stream_path, config.water, config.render.scale,
                     SUBTRACKER(0.6, 0.85, tracker));
    img.draw(building_color, SUBTRACKER(0.85, 1.0, tracker), GeoGridCompositeMode::OpaqueCopy);
  };

  const auto draw_extra_overlays = [&](GeoImgGrid& img, ProgressTracker& tracker) {
    {
      ProgressTracker contour_tracker = tracker.subtracker(0.0, 0.6, "drawing form lines");
      for (const Contour& contour : contours) {
        if (config.contours.layer_name_from_height(contour.height()) != "103_Form_Line") {
          continue;
        }
        const ContourConfig& contour_config = config.contours.pick_from_height(contour.height());
        draw_geo_polyline(img, contour.points(), contour_config.color,
                          contour_config.width * line_width_scale);
      }
    }

    img.draw_streams(stream_path, config.water, config.render.scale,
                     SUBTRACKER(0.6, 0.85, tracker));
    img.draw(building_color, SUBTRACKER(0.85, 1.0, tracker), GeoGridCompositeMode::OpaqueCopy);

    for (const std::shared_ptr<ContourPoint>& point : all_contour_points) {
      if (point->slope() > 0.8) {
        img.draw_point(*point, ColorVariant(CMYKColor(0, 0, 0, 100)), 1.5);
      }
    }
  };

  const auto draw_raster_vege = [&](GeoImgGrid& img, ProgressTracker& tracker) {
    img.draw(vege_color, SUBTRACKER(0.0, 1.0, tracker));
  };

  const auto draw_vector_vege = [&](GeoImgGrid& img, ProgressTracker& tracker) {
    draw_vector_vegetation(img, config.vege, vege_polygons, std::move(tracker));
    mask_outside_coverage(img, coverage_mask, RGBColor(0, 0, 0, 0));
  };

  const auto render_final_maps = [&](const auto& draw_vege_fn, const fs::path& base_output,
                                     const fs::path& extra_output, ProgressTracker& tracker) {
    GeoImgGrid img = make_render_img();

    {
      ProgressTracker vege_tracker = tracker.subtracker(0.0, 0.2, "vegetation");
      draw_vege_fn(img, vege_tracker);
    }
    {
      ProgressTracker base_tracker = tracker.subtracker(0.2, 0.65, "base overlays");
      draw_base_overlays(img, base_tracker);
    }
    img.save_to(base_output, data_ext, SUBTRACKER(0.65, 0.8, tracker));
    {
      ProgressTracker extra_tracker = tracker.subtracker(0.8, 0.95, "extra overlays");
      draw_extra_overlays(img, extra_tracker);
    }
    img.save_to(extra_output, data_ext, SUBTRACKER(0.95, 1.0, tracker));
  };

  {
    ProgressTracker raster_render =
        progress_tracker.subtracker(0.885, 0.9425, "render raster final image");
    render_final_maps(draw_raster_vege, output_dir / "final_img.tif",
                      output_dir / "final_img_extra_contours.tif", raster_render);
  }
  {
    ProgressTracker vector_render =
        progress_tracker.subtracker(0.9425, 0.99, "render vector final image");
    render_final_maps(draw_vector_vege, output_dir / "final_img_vector.tif",
                      output_dir / "final_img_vector_extra_contours.tif", vector_render);
  }

  omap::write_omap({output_dir / "trimmed_contours.gpkg", output_dir / "slope_lines.gpkg",
                    output_dir / "streams.gpkg", output_dir / "vegetation.gpkg"},
                   output_dir / "map.omap", config.render.map_spec, config.render.scale,
                   SUBTRACKER(0.99, 1.0), omap::default_templates(output_dir));
}
