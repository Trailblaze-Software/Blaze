#pragma once

// Geometry on traced contours shared by form line selection and slope lines.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "contour/contour.hpp"
#include "geometry/polygon.hpp"
#include "grid/grid.hpp"
#include "utilities/coordinate.hpp"

namespace contour_geometry {

using Point = Coordinate2D<double>;
using Segment = std::pair<Point, Point>;

// The ground at `p`, if it is on the DEM and has data (no data is NaN).
inline std::optional<double> sample(const GeoGrid<double>& dem, const Point& p) {
  const Point px = dem.transform().projection_to_pixel(p);
  if (!(px.x() >= 0 && px.y() >= 0 && px.x() < static_cast<double>(dem.width()) &&
        px.y() < static_cast<double>(dem.height()))) {
    return std::nullopt;
  }
  const double v = interpolate_value(dem, p);
  return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

// How far `p` is from the edge of the DEM (0 outside it).
inline double distance_to_edge(const GeoGrid<double>& dem, const Point& p) {
  const Point px = dem.transform().projection_to_pixel(p);
  const double cells = std::min({px.x(), px.y(), static_cast<double>(dem.width()) - px.x(),
                                 static_cast<double>(dem.height()) - px.y()});
  return std::max(0.0, cells * std::abs(dem.transform().dx()));
}

// The ring of a closed contour, without the repeated last point.
inline std::vector<Point> ring_of(const Contour& c) {
  std::vector<Point> ring = c.points();
  if (c.is_loop()) ring.pop_back();
  return ring;
}

// The unit normal at vertex `i` of `ring` pointing into it; `area` is the ring's
// signed area (positive counter-clockwise).
inline Point inward_normal(const std::vector<Point>& ring, size_t i, double area) {
  const size_t n = ring.size();
  return left_of(unit(ring[(i + 1) % n] - ring[(i + n - 1) % n])) * (area > 0 ? 1.0 : -1.0);
}

// The ground inside a closed ring: the DEM cells whose centres are inside it, or
// its centroid if none is.
struct Inside {
  double min, max, mean;
};
inline std::optional<Inside> ground_inside(const GeoGrid<double>& dem,
                                           const std::vector<Point>& ring) {
  if (ring.size() < 3) return std::nullopt;
  const Extent2D ext = ring_extent(ring);
  const Point a = dem.transform().projection_to_pixel({ext.minx, ext.maxy});
  const Point b = dem.transform().projection_to_pixel({ext.maxx, ext.miny});
  const double y0 = std::max(0.0, std::floor(std::min(a.y(), b.y())));
  const double y1 =
      std::min(static_cast<double>(dem.height()) - 1, std::ceil(std::max(a.y(), b.y())));
  Inside in{INFINITY, -INFINITY, 0};
  size_t count = 0;
  std::vector<double> crossings;
  for (double y = y0; y <= y1; y++) {
    // Where the ring crosses the row of cell centres; inside between pairs, as
    // point_in_ring has it.
    const double py = dem.transform().pixel_to_projection({0.5, y + 0.5}).y();
    crossings.clear();
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
      const Point &p = ring[i], &q = ring[j];
      if ((p.y() > py) != (q.y() > py)) {
        crossings.push_back((q.x() - p.x()) * (py - p.y()) / (q.y() - p.y()) + p.x());
      }
    }
    std::sort(crossings.begin(), crossings.end());
    for (size_t k = 0; k + 1 < crossings.size(); k += 2) {
      // Cells with crossings[k] <= centre < crossings[k + 1] (a cell either side
      // of the range is checked too, against rounding).
      const double from = dem.transform().projection_to_pixel({crossings[k], py}).x() - 0.5;
      const double to = dem.transform().projection_to_pixel({crossings[k + 1], py}).x() - 0.5;
      for (double x = std::max(0.0, std::floor(std::min(from, to)));
           x <= std::min(static_cast<double>(dem.width()) - 1, std::ceil(std::max(from, to)));
           x++) {
        const double cx = dem.transform().pixel_to_projection({x + 0.5, y + 0.5}).x();
        if (cx < crossings[k] || cx >= crossings[k + 1]) continue;
        const double v = dem[{static_cast<size_t>(x), static_cast<size_t>(y)}];
        if (!std::isfinite(v)) continue;
        in.min = std::min(in.min, v);
        in.max = std::max(in.max, v);
        in.mean += v;
        count++;
      }
    }
  }
  if (count == 0) {
    const std::optional<double> v = sample(dem, centroid(ring));
    if (!v) return std::nullopt;
    return Inside{*v, *v, *v};
  }
  in.mean /= static_cast<double>(count);
  return in;
}

// Line segments bucketed in square cells, to find those near a place.
class SegmentGrid {
 public:
  explicit SegmentGrid(double cell) : m_cell(cell) {}

  void add(const Point& a, const Point& b) {
    const size_t s = m_segments.size();
    m_segments.emplace_back(a, b);
    for_cells(a, b, [&](uint64_t key) {
      m_cells[key].push_back(s);
      return false;
    });
  }

  // Calls `f` with each segment in a cell the box of a..b covers (some more than
  // once), until it returns true; whether it did.
  template <typename F>
  bool any_near(const Point& a, const Point& b, F&& f) const {
    return for_cells(a, b, [&](uint64_t key) {
      const auto it = m_cells.find(key);
      return it != m_cells.end() && std::any_of(it->second.begin(), it->second.end(),
                                                [&](size_t s) { return f(m_segments[s]); });
    });
  }

  // The segments in the cells `ext` covers.
  std::vector<Segment> in(const Extent2D& ext) const {
    std::vector<size_t> found;
    for_cells({ext.minx, ext.miny}, {ext.maxx, ext.maxy}, [&](uint64_t key) {
      if (const auto it = m_cells.find(key); it != m_cells.end()) {
        found.insert(found.end(), it->second.begin(), it->second.end());
      }
      return false;
    });
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    std::vector<Segment> out;
    for (const size_t s : found) out.push_back(m_segments[s]);
    return out;
  }

 private:
  template <typename F>
  bool for_cells(const Point& a, const Point& b, F&& f) const {
    const auto cell = [&](double v) { return static_cast<int32_t>(std::floor(v / m_cell)); };
    for (int32_t cx = cell(std::min(a.x(), b.x())); cx <= cell(std::max(a.x(), b.x())); cx++) {
      for (int32_t cy = cell(std::min(a.y(), b.y())); cy <= cell(std::max(a.y(), b.y())); cy++) {
        if (f(uint64_t(uint32_t(cx)) << 32 | uint32_t(cy))) return true;
      }
    }
    return false;
  }

  double m_cell;
  std::vector<Segment> m_segments;
  std::unordered_map<uint64_t, std::vector<size_t>> m_cells;
};

// The contour segments at each height, to find the nearest contour at a height.
class SegmentIndex {
 public:
  struct Nearest {
    double distance;
    Point direction;  // unit, along the segment
  };

  // `level_step` is the spacing of the traced heights (they are its multiples).
  SegmentIndex(const std::vector<const Contour*>& contours, double cell, double level_step)
      : m_step(level_step) {
    for (const Contour* c : contours) {
      const auto& pts = c->points();
      SegmentGrid& grid = m_levels.try_emplace(level_of(c->height()), cell).first->second;
      for (size_t i = 0; i + 1 < pts.size(); i++) grid.add(pts[i], pts[i + 1]);
    }
  }

  // The nearest segment at `height` within `max_distance` of `p`.
  std::optional<Nearest> nearest(double height, const Point& p, double max_distance) const {
    const auto level = m_levels.find(level_of(height));
    if (level == m_levels.end()) return std::nullopt;
    std::optional<Nearest> best;
    const Point reach(max_distance, max_distance);
    level->second.any_near(p - reach, p + reach, [&](const Segment& s) {
      const double d = segment_distance(p, s.first, s.second);
      if (d <= max_distance && (!best || d < best->distance)) {
        best = Nearest{d, unit(s.second - s.first)};
      }
      return false;
    });
    return best;
  }

 private:
  long long level_of(double height) const { return std::llround(height / m_step); }

  double m_step;
  std::map<long long, SegmentGrid> m_levels;
};

}  // namespace contour_geometry
