

# File las\_file.hpp

[**File List**](files.md) **>** [**las**](dir_50e4ddd575fc604ec1609997d931fab5.md) **>** [**las\_file.hpp**](las__file_8hpp.md)

[Go to the documentation of this file](las__file_8hpp.md)


```C++
#pragma once

#include <cstdint>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <mutex>

#include "ogr_spatialref.h"
#include "spatial_index.hpp"
#ifdef USE_PDAL
#include <pdal/Dimension.hpp>
#include <pdal/SpatialReference.hpp>
#include <pdal/io/BufferReader.hpp>
#include <pdal/io/LasHeader.hpp>
#include <pdal/io/LasReader.hpp>
#include <pdal/pdal.hpp>
#include <pdal/util/Bounds.hpp>
#else
#include "las_reader.hpp"
#include "las_writer.hpp"
#endif
#include <string>
#include <vector>

#include "elvis_filename.hpp"
#include "grid/grid.hpp"
#include "io/crs.hpp"
#include "las_point.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"
#include "utilities/resources.hpp"
#include "utilities/timer.hpp"
#include "utilities/tracked_allocator.hpp"

enum class BorderType { N, NE, E, SE, S, SW, W, NW };

inline std::ostream& operator<<(std::ostream& os, BorderType border_type) {
  switch (border_type) {
    case BorderType::N:
      return os << "N";
    case BorderType::NE:
      return os << "NE";
    case BorderType::E:
      return os << "E";
    case BorderType::SE:
      return os << "SE";
    case BorderType::S:
      return os << "S";
    case BorderType::SW:
      return os << "SW";
    case BorderType::W:
      return os << "W";
    case BorderType::NW:
      return os << "NW";
  }
  unreachable();
}

inline Extent2D border_ranges(const Extent2D& box, BorderType border_type, double border_width) {
  switch (border_type) {
    case BorderType::N:
      return {box.minx, box.maxx, box.maxy - border_width, box.maxy};
    case BorderType::NE:
      return {box.maxx - border_width, box.maxx, box.maxy - border_width, box.maxy};
    case BorderType::E:
      return {box.maxx - border_width, box.maxx, box.miny, box.maxy};
    case BorderType::SE:
      return {box.maxx - border_width, box.maxx, box.miny, box.miny + border_width};
    case BorderType::S:
      return {box.minx, box.maxx, box.miny, box.miny + border_width};
    case BorderType::SW:
      return {box.minx, box.minx + border_width, box.miny, box.miny + border_width};
    case BorderType::W:
      return {box.minx, box.minx + border_width, box.miny, box.maxy};
    case BorderType::NW:
      return {box.minx, box.minx + border_width, box.maxy - border_width, box.maxy};
  }
  unreachable();
}

inline Extent2D external_border_ranges(const Extent2D& box, BorderType border_type,
                                       double border_width) {
  switch (border_type) {
    case BorderType::N:
      return {box.minx, box.maxx, box.maxy, box.maxy + border_width};
    case BorderType::NE:
      return {box.maxx, box.maxx + border_width, box.maxy, box.maxy + border_width};
    case BorderType::E:
      return {box.maxx, box.maxx + border_width, box.miny, box.maxy};
    case BorderType::SE:
      return {box.maxx, box.maxx + border_width, box.miny - border_width, box.miny};
    case BorderType::S:
      return {box.minx, box.maxx, box.miny - border_width, box.miny};
    case BorderType::SW:
      return {box.minx - border_width, box.minx, box.miny - border_width, box.miny};
    case BorderType::W:
      return {box.minx - border_width, box.minx, box.miny, box.maxy};
    case BorderType::NW:
      return {box.minx - border_width, box.minx, box.maxy, box.maxy + border_width};
  }
  unreachable();
}

inline long int round(double x, double resolution = 1.0) {
  return std::round(x / resolution) * resolution;
}

template <typename T>
inline T average(T a, T b) {
  return (a + b) / 2;
}

inline std::string unique_coord_name(const Extent2D& box) {
  return std::to_string(round(box.minx, 10)) + "_" + std::to_string(round(box.miny, 10)) + "_" +
         std::to_string(round(box.maxx, 10)) + "_" + std::to_string(round(box.maxy, 10));
}

#ifdef USE_PDAL
inline void print_metadata(const pdal::MetadataNode& node, const std::string& prefix = "") {
  std::cout << prefix << node.name() << ": " << node.value() << std::endl;
  for (const std::string& name : node.childNames()) {
    print_metadata(node.findChild(name), prefix + "  ");
  }
}
#endif

#undef min
#undef max

#ifndef USE_PDAL
inline size_t interval_point_count(const std::vector<laspp::PointInterval>& intervals) {
  size_t count = 0;
  for (const laspp::PointInterval& interval : intervals) {
    count += static_cast<size_t>(interval.end) - interval.start + 1;
  }
  return count;
}
#endif

#ifndef USE_PDAL
inline void copy_from(LASPoint& point, const laspp::LASPointFormat0& data) {
  point.x() = data.x;
  point.y() = data.y;
  point.z() = data.z;
  point.intensity() = data.intensity;
  point.classification() = static_cast<LASClassification>(data.classification());
}

inline void copy_from(LASPoint& point, const laspp::LASPointFormat6& data) {
  point.x() = data.x;
  point.y() = data.y;
  point.z() = data.z;
  point.intensity() = data.intensity;
  point.classification() = static_cast<LASClassification>(data.classification);
}

inline void copy_from(laspp::LASPointFormat0& data, const LASPoint& point) {
  data.x = point.x();
  data.y = point.y();
  data.z = point.z();
  data.intensity = point.intensity();
  data.classification_byte.classification =
      static_cast<laspp::LASClassification>(static_cast<uint8_t>(point.classification()));
}

inline std::string convert_geo_keys_to_wkt(const laspp::LASGeoKeys& geo_keys) {
  OGRSpatialReference srs;
  bool projectionSet = false;

  auto keys = geo_keys.get_keys();

  if (keys.find(3072) != keys.end()) {  // Projected CRS
    const auto& key = keys.at(3072);
    LASPP_ASSERT(key.type == laspp::GeoKeyValue::Type::U16);
    uint16_t epsg_code = key.u16;
    if (srs.importFromEPSG(epsg_code) == OGRERR_NONE) {
      projectionSet = true;
    }
  } else if (keys.find(2048) != keys.end()) {  // Geographic CRS
    const auto& key = keys.at(2048);
    LASPP_ASSERT(key.type == laspp::GeoKeyValue::Type::U16);
    uint16_t epsg_code = key.u16;
    if (srs.importFromEPSG(epsg_code) == OGRERR_NONE) {
      projectionSet = true;
    }
  }

  if (!projectionSet) {
    std::cerr << geo_keys << std::endl;
    Fail("ERROR: No valid EPSG code found in LASGeoKeys.");
  }

  // Convert to WKT
  char* wkt = nullptr;
  srs.exportToWkt(&wkt);
  std::string wktString = wkt;
  CPLFree(wkt);

  return wktString;
}

inline Extent2D as_extent2d(const laspp::Bound3D& b) {
  return Extent2D(b.min_x(), b.max_x(), b.min_y(), b.max_y());
}

inline Extent3D as_extent3d(const laspp::Bound3D& b) {
  return Extent3D(as_extent2d(b), b.min_z(), b.max_z());
}

// Returns embedded CRS WKT from a reader, preferring the WKT VLR but falling back
// to GeoKeys when the WKT is missing or cannot be parsed (some writers omit the
// trailing null byte in the WKT VLR, which truncates the string by one character).
// If the file has neither and `path` is an ELVIS tile name, the CRS is inferred
// from the name (see elvis_filename_epsg); override_crs takes precedence.
inline std::string reader_embedded_wkt(const laspp::LASReader& reader,
                                       const std::optional<fs::path>& path = std::nullopt) {
  if (reader.wkt().has_value() && wkt_parses(reader.wkt().value())) {
    return reader.wkt().value();
  }
  if (reader.geo_keys().has_value()) {
    try {
      return convert_geo_keys_to_wkt(reader.geo_keys().value());
    } catch (const std::exception&) {
    }
  }
  if (!path) return {};
  const std::optional<int> epsg = elvis_filename_epsg(*path, as_extent2d(reader.header().bounds()));
  return epsg ? try_user_crs_to_wkt(std::to_string(*epsg)).wkt : std::string{};
}

// Returns the normalized horizontal WKT for a reader, honouring override_crs
// (a user-supplied shorthand like "EPSG:28355" or a full WKT). Falls back to
// the file's embedded WKT/GeoKeys, then to an empty string if nothing is
// available. Never throws.
inline std::string reader_horizontal_wkt(const laspp::LASReader& reader,
                                         const std::string& override_crs = "",
                                         const std::optional<fs::path>& path = std::nullopt) {
  // Use the non-throwing variant so an invalid override_crs degrades to
  // "fall back to the file's embedded CRS" rather than propagating an
  // exception out of a function documented as never throwing.
  const UserCrsParseResult override_parsed = try_user_crs_to_wkt(override_crs);
  if (override_parsed.ok && !override_parsed.wkt.empty()) return override_parsed.wkt;
  const std::string embedded = reader_embedded_wkt(reader, path);
  if (!embedded.empty()) return normalize_crs_wkt(embedded);
  return {};
}

#endif

class LASFile {
 protected:
  std::optional<fs::path> m_filename;
  // Set when the file has no CRS and one was inferred from its ELVIS file name.
  std::optional<int> m_filename_epsg;
  Extent3D m_bounds;
  Extent3D m_original_bounds;
  GeoProjection m_projection;
  std::size_t m_header_point_count = 0;

 public:
  explicit LASFile(const Extent2D& bounds, GeoProjection&& projection)
      : m_bounds(bounds, std::numeric_limits<double>::max(), std::numeric_limits<double>::min()),
        m_original_bounds(m_bounds),
        m_projection(std::move(projection)) {};

  void set_bounds(const Extent2D& bounds, std::optional<Extent2D> tile_core = std::nullopt) {
    m_bounds.minx = bounds.minx;
    m_bounds.maxx = bounds.maxx;
    m_bounds.miny = bounds.miny;
    m_bounds.maxy = bounds.maxy;
    m_original_bounds = m_bounds;
    if (tile_core) {
      m_original_bounds.minx = tile_core->minx;
      m_original_bounds.maxx = tile_core->maxx;
      m_original_bounds.miny = tile_core->miny;
      m_original_bounds.maxy = tile_core->maxy;
    }
  }

 protected:
#ifndef USE_PDAL
  laspp::QuadtreeSpatialIndex m_spatial_index;

  void from_las_reader(const laspp::LASReader& reader, const std::string& override_crs = "") {
    const laspp::Bound3D& bounds = reader.header().bounds();
    m_bounds = as_extent3d(bounds);
    m_original_bounds = m_bounds;

    // Keep the raw embedded WKT for compound-CRS preservation (vertical datum).
    // A file with no CRS at all may get one from its ELVIS file name.
    std::string raw_embedded_wkt = reader_embedded_wkt(reader);
    if (raw_embedded_wkt.empty() && m_filename) {
      m_filename_epsg = elvis_filename_epsg(*m_filename, as_extent2d(bounds));
      raw_embedded_wkt = reader_embedded_wkt(reader, m_filename);
    }
    const std::string embedded_wkt =
        raw_embedded_wkt.empty() ? std::string{} : normalize_crs_wkt(raw_embedded_wkt);

    const std::string override_wkt = user_crs_to_wkt(override_crs);

    if (!override_wkt.empty()) {
      // "override_crs" wins unconditionally. override_wkt has already been
      // canonicalized to a valid 2D WKT by user_crs_to_wkt(); feeding the raw
      // user string (which can be a shorthand like "EPSG:28355") into
      // make_projection_from_wkt() would leave m_projection holding that
      // shorthand and later crash when GDAL tries to parse it as WKT.
      m_projection = make_projection_from_wkt(override_wkt);
      if (!embedded_wkt.empty() && !wkt_matches(embedded_wkt, override_wkt)) {
        std::cerr << "WARNING: LAS file "
                  << (m_filename.has_value() ? m_filename->string() : std::string("<unknown>"))
                  << " has an embedded CRS that differs from the config 'override_crs'.\n"
                  << "  embedded: " << embedded_wkt << "\n"
                  << "  override: " << override_wkt << "\n"
                  << "  Using the override. Remove 'override_crs' from the config to use the"
                  << " embedded CRS instead." << std::endl;
      }
    } else if (!embedded_wkt.empty()) {
      // Use a GeoProjection that has both the EPSG-normalized horizontal WKT
      // (for 2D outputs like GPKGs and image TIFs) and a compound WKT that
      // preserves any original vertical datum (e.g. AHD) for DEM outputs.
      m_projection = make_projection_from_wkt(raw_embedded_wkt);
    }

    if (reader.has_lastools_spatial_index()) {
      m_spatial_index = reader.lastools_spatial_index();
    }

    m_header_point_count = reader.num_points();
  }
#else
  void from_pdal_header(const pdal::LasHeader& las_header, const std::string& override_crs) {
    const auto& header_bounds = las_header.getBounds();
    m_bounds = Extent3D(
        Extent2D(header_bounds.minx, header_bounds.maxx, header_bounds.miny, header_bounds.maxy),
        header_bounds.minz, header_bounds.maxz);
    m_original_bounds = m_bounds;
    m_header_point_count = las_header.pointCount();
    const std::string pdal_raw_wkt = las_header.srs().getWKT();
    const std::string pdal_wkt = normalize_crs_wkt(pdal_raw_wkt);
    const std::string pdal_override_wkt = user_crs_to_wkt(override_crs);
    if (!pdal_override_wkt.empty()) {
      m_projection = make_projection_from_wkt(pdal_override_wkt);
      if (!pdal_wkt.empty() && !wkt_matches(pdal_wkt, pdal_override_wkt)) {
        std::cerr << "WARNING: LAS file "
                  << (m_filename.has_value() ? m_filename->string() : std::string("<unknown>"))
                  << " has an embedded CRS that differs from the config 'override_crs'."
                  << " Using the override." << std::endl;
      }
    } else if (!pdal_wkt.empty()) {
      m_projection = make_projection_from_wkt(pdal_raw_wkt);
    } else {
      Fail("No projection found in LAS file " +
           (m_filename.has_value() ? m_filename->string() : std::string("<unknown>")) +
           ". Either embed a CRS in the file or set the 'override_crs' field in the config.");
    }
  }
#endif

 public:
  explicit LASFile(const fs::path& filename, ProgressTracker&& progress_tracker,
                   [[maybe_unused]] const std::string& override_crs = "")
      : m_filename(filename) {
    START_TRACKER(to_string("Reading ", filename, " metadata ..."));
#ifdef USE_PDAL
    pdal::Option las_opt("filename", filename.string());
    pdal::Options las_opts;
    las_opts.add(las_opt);
    pdal::PointTable table;
    pdal::LasReader las_reader;
    las_reader.setOptions(las_opts);
    las_reader.prepare(table);
    from_pdal_header(las_reader.header(), override_crs);
#else
    laspp::LASReader reader(filename);
    from_las_reader(reader, override_crs);
#endif
  }

  Coordinate2D<double> top_left() const { return {m_bounds.minx, m_bounds.maxy}; }
  double width() const { return m_bounds.maxx - m_bounds.minx; }
  double height() const { return m_bounds.maxy - m_bounds.miny; }
  const GeoProjection& projection() const { return m_projection; }
  std::optional<int> filename_epsg() const { return m_filename_epsg; }
  std::size_t header_point_count() const { return m_header_point_count; }

  Extent2D export_bounds() const {
    // Midpoint between current bounds (data+border) and original (tile core),
    // clipped to the data extent — never export beyond actual points.
    Extent2D midpoint(average(m_bounds.minx, m_original_bounds.minx),
                      average(m_bounds.maxx, m_original_bounds.maxx),
                      average(m_bounds.miny, m_original_bounds.miny),
                      average(m_bounds.maxy, m_original_bounds.maxy));
    Extent2D data(m_bounds.minx, m_bounds.maxx, m_bounds.miny, m_bounds.maxy);
    return midpoint.intersection(data);
  }

  const Extent3D& bounds() const { return m_bounds; }
  Extent2D original_bounds() const { return m_original_bounds; }

  std::pair<double, double> height_range() const { return {m_bounds.minz, m_bounds.maxz}; }
};

class LASData : public LASFile {
  std::pair<uint16_t, uint16_t> m_intensity_range;
  blaze::memory_tracker::LasVector<LASPoint> m_points;

 public:
  LASData(const Extent2D& bounds, const GeoProjection& projection)
      : LASFile(bounds, GeoProjection(projection)),
        m_intensity_range(
            {std::numeric_limits<uint16_t>::max(), std::numeric_limits<uint16_t>::min()}) {}

  template <typename T>
  explicit LASData(const GeoGrid<T>& grid)
      : LASData(*grid.extent(), GeoProjection(grid.projection())) {
    for (size_t i = 0; i < grid.height(); i++) {
      for (size_t j = 0; j < grid.width(); j++) {
        Coordinate2D<double> coord =
            grid.transform().pixel_to_projection({(double)j + 0.5, (double)i + 0.5});
        insert(LASPoint(coord.x(), coord.y(), grid[{j, i}], 1000, LASClassification::Ground));
      }
    }
  }

  void insert(const LASPoint& point) {
    m_points.emplace_back(point);
    m_intensity_range.first = std::min(m_intensity_range.first, point.intensity());
    m_intensity_range.second = std::max(m_intensity_range.second, point.intensity());
    m_bounds.grow(point.x(), point.y(), point.z());
  }

#ifndef USE_PDAL
 protected:
  void read_points(laspp::LASReader& reader, ProgressTracker&& progress_tracker,
                   std::optional<Extent2D> bounds = std::nullopt) {
    START_TRACKER("reading LAS points");
    Timer point_timer;

    if (bounds.has_value() && reader.has_lastools_spatial_index()) {
      // Create query bounds (note: Bound2D constructor is min_x, min_y, max_x, max_y)
      laspp::Bound2D query_bounds(bounds->minx, bounds->miny, bounds->maxx, bounds->maxy);

      // Get spatial index and find ONLY cells that overlap the query bounds
      const auto& spatial_index = reader.lastools_spatial_index();
      const auto& cells = spatial_index.cells();

      // Collect point intervals ONLY from cells that overlap the query extent
      std::vector<laspp::PointInterval> intervals;
      for (const auto& [cell_index, cell] : cells) {
        // Check if this cell overlaps the query bounds
        laspp::Bound2D cell_bounds = spatial_index.get_cell_bounds(cell_index);

        // Two bounds overlap if: max_x > min_x && max_y > min_y (edge-touching doesn't count)
        bool overlaps = (cell_bounds.max_x() > query_bounds.min_x() &&
                         cell_bounds.min_x() < query_bounds.max_x() &&
                         cell_bounds.max_y() > query_bounds.min_y() &&
                         cell_bounds.min_y() < query_bounds.max_y());

        if (overlaps) {
          // Only add intervals from overlapping cells
          intervals.insert(intervals.end(), cell.intervals.begin(), cell.intervals.end());
        }
      }

      // Get chunk indices for intervals from overlapping cells only
      std::vector<size_t> chunk_indices = reader.get_chunk_indices_from_intervals(intervals);

      progress_tracker.text_update(
          to_string("Reading ", chunk_indices.size(), "/", reader.num_chunks(), " chunks"));

      if (!chunk_indices.empty()) {
        const size_t interval_points = interval_point_count(intervals);
        m_points.clear();
        m_points.reserve(interval_points);

        blaze::memory_tracker::LasVector<LASPoint> chunk_points;
        const auto& transform = reader.header().transform();
        const size_t total_chunks = chunk_indices.size();
        size_t chunks_done = 0;

        for (size_t chunk_idx : chunk_indices) {
          const size_t chunk_n = reader.header().is_laz_compressed()
                                     ? reader.points_per_chunk()[chunk_idx]
                                     : reader.num_points();
          chunk_points.resize(chunk_n);
          reader.read_chunks_list(std::span<LASPoint>(chunk_points), {chunk_idx});

          for (const LASPoint& point : chunk_points) {
            auto coords = transform.transform_point(point.x(), point.y(), point.z());
            if (query_bounds.contains(coords.x(), coords.y())) {
              LASPoint filtered = point;
              filtered.x() = coords.x();
              filtered.y() = coords.y();
              filtered.z() = coords.z();
              m_points.push_back(filtered);
            }
          }

          ++chunks_done;
          progress_tracker.set_proportion(static_cast<double>(chunks_done) /
                                          static_cast<double>(total_chunks));
        }
      } else {
        // No overlapping cells found, set empty
        m_points.clear();
      }
    } else {
      // No bounds or no spatial index - read all points
      m_points.resize(reader.num_points());
      reader.set_progress_callback(
          [&progress_tracker](double fraction) { progress_tracker.set_proportion(fraction); });
      reader.read_chunks(std::span<LASPoint>(m_points), {0, reader.num_chunks()});

      // Transform coordinates
      const auto& transform = reader.header().transform();
      for (LASPoint& point : m_points) {
        auto coords = transform.transform_point(point.x(), point.y(), point.z());
        point.x() = coords.x();
        point.y() = coords.y();
        point.z() = coords.z();
      }

      // Software filter when bounds was specified but no spatial index available
      if (bounds.has_value()) {
        size_t write = 0;
        for (size_t read = 0; read < m_points.size(); ++read) {
          if (bounds->contains(m_points[read].x(), m_points[read].y())) {
            if (write != read) {
              m_points[write] = std::move(m_points[read]);
            }
            ++write;
          }
        }
        m_points.resize(write);
      }
    }

    progress_tracker.text_update(
        to_string("Reading ", m_points.size(), " points took ", point_timer));

    // Calculate intensity range
    for (const LASPoint& point : m_points) {
      m_intensity_range.first = std::min(m_intensity_range.first, point.intensity());
      m_intensity_range.second = std::max(m_intensity_range.second, point.intensity());
    }

    progress_tracker.text_update(to_string("Calculating extent took ", point_timer));
  }

 public:
#endif

  explicit LASData(const fs::path& filename, ProgressTracker&& progress_tracker,
                   [[maybe_unused]] bool skip_reading_points = false,
                   [[maybe_unused]] std::optional<Extent2D> bounds = std::nullopt,
                   [[maybe_unused]] const std::string& override_crs = "")
      : LASFile(filename, SUBTRACKER(0.0, 0.05, progress_tracker), override_crs) {
    START_TRACKER(to_string("Reading ", filename, " ..."));
    Assert(fs::exists(filename), "File does not exist: " + filename.string());

#ifdef USE_PDAL
    pdal::Option las_opt("filename", filename.string());
    pdal::Options las_opts;
    las_opts.add(las_opt);
    pdal::PointTable table;
    pdal::LasReader las_reader;
    las_reader.setOptions(las_opts);
    las_reader.prepare(table);
    pdal::PointViewSet point_view_set = las_reader.execute(table);
    pdal::PointViewPtr point_view = *point_view_set.begin();
    from_pdal_header(las_reader.header(), override_crs);
    m_header_point_count = point_view->size();

    progress_tracker.text_update(to_string("Read ", point_view->size(), " points"));
    // std::cout << "Spatial reference: " << pdal::SpatialReference(las_header.srs().getWKT())
    //<< std::endl;
    //
    // std::cout << "Fields: " << std::endl;
    // for (pdal::Dimension::Id dim : dims) {
    // std::cout << "- " << pdal::Dimension::name(dim) << ": " << pdal::Dimension::description(dim)
    //<< " (" << point_view->dimType(dim) << ")" << std::endl;
    //}

    Timer point_timer;
    for (pdal::PointId idx = 0; idx < point_view->size(); idx++) {
      insert(LASPoint(point_view->point(idx)));
    }

    progress_tracker.text_update(
        to_string("Reading ", point_view->size(), " points took ", point_timer));
#else
    laspp::LASReader reader(filename);
    from_las_reader(reader, override_crs);
    if (skip_reading_points) {
      return;
    }
    read_points(reader, SUBTRACKER(0.1, 1.0), bounds);
#endif
  }

  auto begin() { return m_points.begin(); }
  auto end() { return m_points.end(); }

  std::pair<uint16_t, uint16_t> intensity_range() const { return m_intensity_range; }

  static LASData with_border(const fs::path& filename, double border_width,
                             const std::vector<std::pair<Extent3D, fs::path>>& all_las_file_extents,
                             ProgressTracker&& progress_tracker,
                             const std::string& override_crs = "") {
    START_TRACKER("loading " + filename.filename().string() + " with border");
    LASData las_file(filename, SUBTRACKER(0.0, 0.6), false, std::nullopt, override_crs);
    Extent3D original_bounds = las_file.bounds();
    Extent3D extended_bounds = original_bounds;
    extended_bounds.grow(border_width);

    std::vector<fs::path> overlapping_filenames;
    for (const auto& [extent, border_filename] : all_las_file_extents) {
      if (extended_bounds.intersects(extent) && extent != original_bounds) {
        overlapping_filenames.push_back(border_filename);
      }
    }
    ProgressTracker combine_tracker = progress_tracker.subtracker(0.6, 1.0, "combine borders");
    START_TRACKER(combine_tracker, "combining borders");
    for (size_t i = 0; i < overlapping_filenames.size(); i++) {
      const fs::path& border_filename = overlapping_filenames[i];
      ProgressTracker file_tracker =
          combine_tracker.subtracker(static_cast<double>(i) / overlapping_filenames.size(),
                                     static_cast<double>(i + 1) / overlapping_filenames.size(),
                                     border_filename.filename().string());
      START_TRACKER(file_tracker,
                    to_string("Combining border ", i + 1, "/", overlapping_filenames.size(), ": ",
                              border_filename.filename().string()));
      LASData border_file(border_filename.string(), SUBTRACKER(0.0, 0.9, file_tracker), false,
                          extended_bounds, override_crs);
      for (const LASPoint& point : border_file) {
        if (!extended_bounds.contains(point.x(), point.y())) {
          continue;
        }
        las_file.insert(point);
      }
      Extent3D intersection = extended_bounds.intersection(border_file.bounds());
      las_file.m_bounds.grow(intersection);
    }
    progress_tracker.text_update(
        to_string("Combined ", filename.string(), " with borders ", las_file.bounds()));
    return las_file;
  }

  static LASData with_border(const fs::path& filename, double border_width,
                             ProgressTracker&& progress_tracker,
                             const std::string& override_crs = "") {
    START_TRACKER("loading " + filename.filename().string() + " with border");
    LASData las_file(filename, SUBTRACKER(0.0, 0.6), false, std::nullopt, override_crs);
    Extent3D original_bounds = las_file.bounds();
    std::vector<fs::path> border_filenames;
    for (const BorderType border_type :
         {BorderType::N, BorderType::NE, BorderType::E, BorderType::SE, BorderType::S,
          BorderType::SW, BorderType::W, BorderType::NW}) {
      Extent2D box = external_border_ranges(original_bounds, border_type, border_width);
      fs::path border_filename = LocalDataRetriever::get_local_data("extracted_borders") /
                                 (unique_coord_name(box) + ".laz");
      if (fs::exists(border_filename)) {
        border_filenames.push_back(border_filename);
      } else {
        std::cerr << border_type << " border file " << border_filename << " does not exist"
                  << std::endl;
      }
    }
    ProgressTracker combine_tracker = progress_tracker.subtracker(0.6, 1.0, "combine borders");
    START_TRACKER(combine_tracker, "combining borders");
    for (size_t i = 0; i < border_filenames.size(); i++) {
      const fs::path& border_filename = border_filenames[i];
      ProgressTracker file_tracker =
          combine_tracker.subtracker(static_cast<double>(i) / border_filenames.size(),
                                     static_cast<double>(i + 1) / border_filenames.size(),
                                     border_filename.filename().string());
      START_TRACKER(file_tracker,
                    to_string("Combining border ", i + 1, "/", border_filenames.size(), ": ",
                              border_filename.filename().string()));
      LASData border_file(border_filename.string(), SUBTRACKER(0.0, 0.9, file_tracker));
      for (const LASPoint& point : border_file) {
        las_file.insert(point);
      }
      las_file.m_bounds.grow(border_file.bounds());
      file_tracker.set_proportion(1.0);
    }
    progress_tracker.text_update(
        to_string("Combined ", filename.string(), " with borders ", las_file.m_bounds));
    return las_file;
  }

  std::size_t n_points() const { return m_points.size(); }

  // Move point storage out; metadata (projection, bounds, intensity range) is retained.
  blaze::memory_tracker::LasVector<LASPoint> take_points() { return std::move(m_points); }

  // Replace point storage and recompute intensity/xyz bounds from the new points.
  void adopt_points(blaze::memory_tracker::LasVector<LASPoint>&& points) {
    m_points = std::move(points);
    m_intensity_range = {std::numeric_limits<uint16_t>::max(),
                         std::numeric_limits<uint16_t>::min()};
    m_bounds.minz = std::numeric_limits<double>::max();
    m_bounds.maxz = std::numeric_limits<double>::min();
    for (const LASPoint& pt : m_points) {
      m_intensity_range.first = std::min(m_intensity_range.first, pt.intensity());
      m_intensity_range.second = std::max(m_intensity_range.second, pt.intensity());
      m_bounds.grow(pt.x(), pt.y(), pt.z());
    }
  }

  // Drop copied point storage after BinnedPoints (or similar) no longer needs the source.
  // Metadata (projection, bounds, intensity range) is retained.
  void release_points() {
    m_points.clear();
    m_points.shrink_to_fit();
  }

  const LASPoint& operator[](std::size_t i) const { return m_points[i]; }

  LASPoint& operator[](std::size_t i) { return m_points[i]; }
  void push_back(const LASPoint& point) { m_points.push_back(point); }

  std::span<const LASPoint> points() const { return {m_points.data(), m_points.size()}; }

  void insert(std::span<const LASPoint> pts) {
    m_points.reserve(m_points.size() + pts.size());
    m_points.insert(m_points.end(), pts.begin(), pts.end());
    const long long n = static_cast<long long>(pts.size());
#pragma omp parallel
    {
      auto local_range = m_intensity_range;
      Extent3D local_bounds;
#pragma omp for
      for (long long i = 0; i < n; i++) {
        const LASPoint& pt = pts[static_cast<size_t>(i)];
        local_range.first = std::min(local_range.first, pt.intensity());
        local_range.second = std::max(local_range.second, pt.intensity());
        local_bounds.grow(pt.x(), pt.y(), pt.z());
      }
#pragma omp critical
      {
        m_intensity_range.first = std::min(m_intensity_range.first, local_range.first);
        m_intensity_range.second = std::max(m_intensity_range.second, local_range.second);
        m_bounds.grow(local_bounds);
      }
    }
  }

  void write(const fs::path& filename, ProgressTracker&& progress_tracker) const {
    START_TRACKER("writing " + filename.filename().string());
#ifdef USE_PDAL
    pdal::Options options;
    options.add("filename", filename.string());
    options.add("dataformat_id", 0);

    pdal::PointTable table;
    table.layout()->registerDim(pdal::Dimension::Id::X);
    table.layout()->registerDim(pdal::Dimension::Id::Y);
    table.layout()->registerDim(pdal::Dimension::Id::Z);
    table.layout()->registerDim(pdal::Dimension::Id::Intensity);
    table.layout()->registerDim(pdal::Dimension::Id::Classification);

    pdal::PointViewPtr view(new pdal::PointView(table));
    for (const LASPoint& point : m_points) {
      pdal::PointId idx = view->size();
      point.write_to(view->point(idx));
    }

    pdal::BufferReader reader;
    reader.addView(view);

    pdal::StageFactory factory;
    pdal::Stage* writer = factory.createStage("writers.las");
    writer->setInput(reader);
    writer->setOptions(options);
    writer->prepare(table);
    writer->execute(table);
#else
    std::fstream file(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    laspp::LASWriter las_writer(file, 128);
    las_writer.write_wkt(m_projection.to_string());
    blaze::memory_tracker::LasVector<LASPoint> points_copy = m_points;
    las_writer.header().transform().scale_factors().x() = 0.001;
    las_writer.header().transform().scale_factors().y() = 0.001;
    las_writer.header().transform().scale_factors().z() = 0.001;
    las_writer.header().transform().offsets().x() = m_bounds.minx;
    las_writer.header().transform().offsets().y() = m_bounds.miny;
    las_writer.header().transform().offsets().z() = m_bounds.minz;
    for (LASPoint& point : points_copy) {
      point.x() = (point.x() - m_bounds.minx) / 0.001;
      point.y() = (point.y() - m_bounds.miny) / 0.001;
      point.z() = (point.z() - m_bounds.minz) / 0.001;
    }
    las_writer.write_points(std::span<const LASPoint>(points_copy));
#endif
  }

  void extract_borders(const fs::path& tmp_dir, double border_width,
                       ProgressTracker&& progress_tracker) const {
    size_t idx = 0;
    for (const BorderType border_type :
         {BorderType::N, BorderType::NE, BorderType::E, BorderType::SE, BorderType::S,
          BorderType::SW, BorderType::W, BorderType::NW}) {
      progress_tracker.set_proportion((double)idx / 8);
      Extent2D box = border_ranges(m_bounds, border_type, border_width);
      LASData border_file(box, GeoProjection(m_projection));
      for (const LASPoint& point : m_points) {
        if (box.contains(point.x(), point.y())) {
          border_file.insert(point);
        }
      }
      if (border_file.n_points() > 0) {
        border_file.write(
            tmp_dir /
                (unique_coord_name(static_cast<const Extent2D&>(border_file.bounds())) + ".laz"),
            SUBTRACKER(((double)idx + 0.5) / 8, (double)(idx + 1) / 8));
      }
      idx++;
    }
  }
};

class AsyncLASData : public LASData {
  std::mutex m_mutex;
  std::promise<void> m_data_promise;
  std::thread m_thread;

 public:
  AsyncLASData(const fs::path& filename, AsyncProgressTracker progress_tracker,
               std::vector<std::function<void()>> callbacks = {})
      : LASData(Extent2D(0, 0, 0, 0), GeoProjection("")) {
    std::promise<void> metadata_promise;
    m_thread =
        std::thread([this, filename, &metadata_promise, progress_tracker, callbacks]() mutable {
#ifndef USE_PDAL
          laspp::LASReader reader(filename);
          this->m_filename = filename;
          this->from_las_reader(reader);
          metadata_promise.set_value();
          std::lock_guard<std::mutex> lock(m_mutex);
          this->read_points(reader, SUBTRACKER(0.01, 1.0, *progress_tracker.tracker()));
          m_data_promise.set_value();
          for (const auto& callback : callbacks) {
            callback();
          }
#endif
        });
    m_thread.detach();
    metadata_promise.get_future().wait();
  }

  bool data_ready() {
    return m_data_promise.get_future().wait_for(std::chrono::seconds(0)) ==
           std::future_status::ready;
  }
  void wait_for_data() { m_thread.join(); }

  std::mutex& mutex() { return m_mutex; }

  ~AsyncLASData() {
    if (m_thread.joinable()) {
      m_thread.join();
    }
  }
};

inline void extract_borders(const fs::path& las_filename, double border_width,
                            ProgressTracker&& progress_tracker) {
  fs::path tmp_dir = LocalDataRetriever::get_local_data("extracted_borders");
  fs::create_directories(tmp_dir);

  fs::path done_file = tmp_dir / (las_filename.stem().string() + ".done");

  if (fs::exists(done_file)) {
    START_TRACKER(to_string("Skipping ", las_filename, " because it has already been processed"));
    return;
  }

  START_TRACKER(to_string("Extracting borders from ", las_filename, " ..."));
  LASData las_file(las_filename.string(), SUBTRACKER(0.0, 0.6));
  las_file.extract_borders(tmp_dir, border_width, SUBTRACKER(0.6, 1.0));

  // create done file
  std::ofstream bla(done_file);
}
```


