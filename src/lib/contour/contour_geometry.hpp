#pragma once

// Geometry on traced contours shared by form line selection and slope lines.

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

#include "contour/contour.hpp"
#include "geometry/polygon.hpp"
#include "grid/grid.hpp"
#include "utilities/coordinate.hpp"

namespace contour_geometry {

using Point = Coordinate2D<double>;

inline Point scaled(const Point& v, double k) { return {v.x() * k, v.y() * k}; }
inline double dot(const Point& a, const Point& b) { return a.x() * b.x() + a.y() * b.y(); }
inline Point unit(const Point& v) {
  const double m = v.magnitude();
  return m > 0 ? scaled(v, 1 / m) : Point(0, 0);
}
// The unit normal to the left of direction `d`.
inline Point left_of(const Point& d) { return {-d.y(), d.x()}; }

// Length of a line through `pts`.
inline double length_of(const std::vector<Point>& pts) {
  double len = 0;
  for (size_t i = 0; i + 1 < pts.size(); i++) len += (pts[i + 1] - pts[i]).magnitude();
  return len;
}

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
  if (ring.size() > 1 && (ring.front() - ring.back()).magnitude_sqd() < 1e-10) ring.pop_back();
  return ring;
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
  Point a = dem.transform().projection_to_pixel({ext.minx, ext.maxy});
  Point b = dem.transform().projection_to_pixel({ext.maxx, ext.miny});
  const double x0 = std::max(0.0, std::floor(std::min(a.x(), b.x())));
  const double y0 = std::max(0.0, std::floor(std::min(a.y(), b.y())));
  const double x1 =
      std::min(static_cast<double>(dem.width()) - 1, std::ceil(std::max(a.x(), b.x())));
  const double y1 =
      std::min(static_cast<double>(dem.height()) - 1, std::ceil(std::max(a.y(), b.y())));
  Inside in{INFINITY, -INFINITY, 0};
  size_t n = 0;
  for (double y = y0; y <= y1; y++) {
    for (double x = x0; x <= x1; x++) {
      const double v = dem[{static_cast<size_t>(x), static_cast<size_t>(y)}];
      if (!std::isfinite(v) ||
          !point_in_ring(dem.transform().pixel_to_projection({x + 0.5, y + 0.5}), ring)) {
        continue;
      }
      in.min = std::min(in.min, v);
      in.max = std::max(in.max, v);
      in.mean += v;
      n++;
    }
  }
  if (n == 0) {
    Point centroid(0, 0);
    for (const Point& p : ring) centroid = centroid + p;
    const std::optional<double> v = sample(dem, scaled(centroid, 1.0 / ring.size()));
    if (!v) return std::nullopt;
    return Inside{*v, *v, *v};
  }
  in.mean /= static_cast<double>(n);
  return in;
}

// Distance from `p` to the segment `ab`.
inline double segment_distance(const Point& p, const Point& a, const Point& b) {
  const Point ab = b - a;
  const double len2 = ab.magnitude_sqd();
  const double t = len2 > 0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
  return (p - (a + scaled(ab, t))).magnitude();
}

// The contour segments at each height, bucketed in square cells, to find the
// nearest contour at a height.
class SegmentIndex {
 public:
  struct Nearest {
    double distance;
    Point direction;  // unit, along the segment
  };

  // `level_step` is the spacing of the traced heights (they are its multiples).
  SegmentIndex(const std::vector<const Contour*>& contours, double cell, double level_step)
      : m_cell(cell), m_step(level_step) {
    for (const Contour* c : contours) {
      const auto& pts = c->points();
      const long long level = level_of(c->height());
      for (size_t i = 0; i + 1 < pts.size(); i++) {
        const Point& a = pts[i];
        const Point& b = pts[i + 1];
        const long long cx0 = cell_of(std::min(a.x(), b.x())),
                        cx1 = cell_of(std::max(a.x(), b.x()));
        const long long cy0 = cell_of(std::min(a.y(), b.y())),
                        cy1 = cell_of(std::max(a.y(), b.y()));
        for (long long cx = cx0; cx <= cx1; cx++) {
          for (long long cy = cy0; cy <= cy1; cy++) m_cells[{level, cx, cy}].push_back({a, b});
        }
      }
    }
  }

  // The nearest segment at `height` within `max_distance` of `p`.
  std::optional<Nearest> nearest(double height, const Point& p, double max_distance) const {
    const long long level = level_of(height);
    std::optional<Nearest> best;
    for (long long cx = cell_of(p.x() - max_distance); cx <= cell_of(p.x() + max_distance); cx++) {
      for (long long cy = cell_of(p.y() - max_distance); cy <= cell_of(p.y() + max_distance);
           cy++) {
        const auto it = m_cells.find({level, cx, cy});
        if (it == m_cells.end()) continue;
        for (const auto& [a, b] : it->second) {
          const double d = segment_distance(p, a, b);
          if (d <= max_distance && (!best || d < best->distance)) best = Nearest{d, unit(b - a)};
        }
      }
    }
    return best;
  }

 private:
  long long level_of(double height) const { return std::llround(height / m_step); }
  long long cell_of(double v) const { return static_cast<long long>(std::floor(v / m_cell)); }

  double m_cell;
  double m_step;
  std::map<std::tuple<long long, long long, long long>, std::vector<std::pair<Point, Point>>>
      m_cells;
};

}  // namespace contour_geometry
