#pragma once

// Slope lines (ISOM 2017-2 and ISSprOM 2019-2, symbols 101.1, 102.2/102.1, 103.1):
//
//   "Slope lines may be drawn on the lower side of a contour line to clarify the
//   direction of slope. When used, they should be placed in re-entrants. [...] A
//   closed contour represents a knoll or a depression. A depression has to have at
//   least one slope line."  (ISOM 101)
//
// Every closed contour or form line around lower ground (a depression) gets one,
// inside it where there is most room. Elsewhere they are optional, and left out.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include "config_input/config_input.hpp"
#include "contour/contour.hpp"
#include "contour/contour_geometry.hpp"
#include "geometry/polygon.hpp"
#include "grid/grid.hpp"
#include "isom/map_spec.hpp"  // INDEX_SLOPE_LINE_LAYER

namespace slope_lines {

using contour_geometry::Point;

struct SlopeLine {
  Point anchor;     // on the contour
  Point direction;  // unit, downhill
  std::string layer;

  // Clockwise from grid north, in degrees [0, 360).
  double azimuth() const {
    const double deg = std::atan2(direction.x(), direction.y()) * 180 / std::numbers::pi;
    return deg < 0 ? deg + 360 : deg;
  }
};

// The layer of the slope lines on a contour layer ("" for none).
inline std::string layer_for(const std::string& contour_layer) {
  if (contour_layer == "102_Index_Contour") return INDEX_SLOPE_LINE_LAYER;
  if (contour_layer == "103_Form_Line") return "103.1_Slope_Line_Form_Line";
  return "101.1_Slope_Line";
}

namespace detail {

using namespace contour_geometry;

// Distance from `p` along unit `dir` to the first of `segments`, or `limit`.
inline double ray_clearance(const Point& p, const Point& dir,
                            const std::vector<std::pair<Point, Point>>& segments, double limit) {
  double best = limit;
  for (const auto& [a, b] : segments) {
    const Point e = b - a;
    const double denom = dir.x() * e.y() - dir.y() * e.x();
    if (std::abs(denom) < 1e-12) continue;
    const Point w = a - p;
    const double t = (w.x() * e.y() - w.y() * e.x()) / denom;      // along the ray
    const double s = (w.x() * dir.y() - w.y() * dir.x()) / denom;  // along the segment
    if (t > 1e-6 && s >= 0 && s <= 1) best = std::min(best, t);
  }
  return best;
}

}  // namespace detail

// Slope lines for `contours` (as drawn, form lines already selected) inside
// `bounds`. A depression belongs to the tile its centre is in, so each one gets
// exactly one slope line however the map is tiled.
inline std::vector<SlopeLine> place_slope_lines(const std::vector<Contour>& contours,
                                                const ContourConfigs& configs,
                                                const GeoGrid<double>& dem,
                                                const Extent2D& bounds) {
  using namespace contour_geometry;
  std::vector<SlopeLine> out;

  // Segments of the contours that cross an extent.
  std::vector<Extent2D> extents;
  for (const Contour& c : contours) extents.push_back(ring_extent(c.points()));
  auto segments_in = [&](const Extent2D& ext) {
    std::vector<std::pair<Point, Point>> segs;
    for (size_t k = 0; k < contours.size(); k++) {
      const Extent2D& e = extents[k];
      if (e.maxx < ext.minx || e.minx > ext.maxx || e.maxy < ext.miny || e.miny > ext.maxy) {
        continue;
      }
      const auto& pts = contours[k].points();
      for (size_t i = 0; i + 1 < pts.size(); i++) segs.push_back({pts[i], pts[i + 1]});
    }
    return segs;
  };

  // Depressions: one slope line on each, pointing in where there is most room.
  for (const Contour& c : contours) {
    if (!c.is_loop()) continue;
    const std::vector<Point> ring = ring_of(c);
    if (ring.size() < 3) continue;
    Point centre(0, 0);
    for (const Point& p : ring) centre = centre + p;
    centre = scaled(centre, 1.0 / ring.size());
    if (!bounds.contains(centre.x(), centre.y())) continue;
    const std::optional<Inside> in = ground_inside(dem, ring);
    if (!in || in->mean >= c.height()) continue;

    const Extent2D ext = ring_extent(ring);
    const auto segs = segments_in(ext);
    const double inside_left = signed_area(ring) > 0 ? 1.0 : -1.0;  // counter-clockwise
    const double limit = std::hypot(ext.maxx - ext.minx, ext.maxy - ext.miny);
    const size_t n = ring.size();
    const size_t stride = std::max<size_t>(1, n / 64);
    std::optional<SlopeLine> best;
    double best_score = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < n; i += stride) {
      const Point d = unit(ring[(i + 1) % n] - ring[(i + n - 1) % n]);
      const Point inward = scaled(left_of(d), inside_left);
      const double room = detail::ray_clearance(ring[i], inward, segs, limit);
      // In the tile before anywhere else: the map may end at its edge.
      const double score = room + (bounds.contains(ring[i].x(), ring[i].y()) ? limit : 0);
      if (score > best_score) {
        best_score = score;
        best = SlopeLine{ring[i], inward, layer_for(configs.layer_name_from_height(c.height()))};
      }
    }
    if (best) out.push_back(*best);
  }

  return out;
}

}  // namespace slope_lines
