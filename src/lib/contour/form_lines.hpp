#pragma once

// Form lines only where they add to the contours (ISOM 2017-2 and ISSprOM 2019-2,
// symbol 103):
//
//   "Form lines are added only where representation would be incomplete with
//   ordinary contours. They shall not be used as intermediate contours. [...] the
//   start and end of a form line should be parallel to the neighbouring contours.
//   Only one form line should be used between neighbouring contours. [...] Form
//   lines can be used to differentiate flat knolls and depressions from more
//   distinct ones (minimum height / depth should be 1 m). [...] Minimum length
//   (non-closed): two dashes. Minimum length of a form line, knoll or depression:
//   1.1 mm."  (ISOM 103)
//
// A form line traced between two contours adds nothing where it runs where an even
// slope between them would put it (midway, for one form line between them): there
// it is an intermediate contour. Where it leaves that line (into a re-entrant, onto
// a spur, a terrace, or a flat between steeper slopes) it shows a shape the
// contours don't. Those stretches are kept, carried on until the form line runs
// where it would and parallel to its neighbours again, joined when close, and
// dropped if shorter than two dashes. A closed form line with no contour inside (a
// knoll or depression only it shows) is kept whole if it is at least 1.1 mm long
// and 1 m high or deep. With several form line levels between two contours (a
// form line interval under half the contour interval), only the most telling of
// them is kept in any one place. On flats, where the contours either side are
// more than 10 mm apart, form lines are kept wherever they run, to show the shape
// of the ground. A creek shows its own channel: a form line is cut where one
// crosses it (except on a flat), the departure it crosses (its gully) doesn't
// count, and what is left is kept only if it still shows something.
//
// Sizes are in mm on the map at the specification's scale (spec_scale), the same
// ground distance whatever the map's scale.

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "config_input/config_input.hpp"
#include "contour/contour.hpp"
#include "contour/contour_geometry.hpp"
#include "geometry/polygon.hpp"
#include "grid/grid.hpp"
#include "isom/map_spec.hpp"

namespace form_lines {

using contour_geometry::Point;

// The rules above, in metres on the ground.
struct Rules {
  double search;       // how far to look for the neighbouring contours (8 mm)
  double min_offset;   // a departure the eye sees (0.25 mm)
  double extend_min;   // carried on at least this far past a departure (1 mm)
  double extend_max;   // ... and at most this far, if it never runs parallel (5 mm)
  double merge_gap;    // kept stretches closer than this are joined (3 mm)
  double min_length;   // non-closed: two dashes and a gap
  double min_closed;   // closed: 1.1 mm outside measure, so 1.0 mm along the line
  double ring_offset;  // where the ground around a closed form line is sampled (0.5 mm)
  double flat;         // contours further apart than this either side: a flat (10 mm)
  static constexpr double MIN_RELIEF = 1.0;  // m, of a form line knoll or depression
  // How far a form line is from where an even slope would put it, as a fraction of
  // the way from the contour below to the one above: a departure, and back.
  static constexpr double DEPART = 0.2;
  static constexpr double SETTLED = 0.1;
  static constexpr double PARALLEL_DEG = 20.0;  // ... and running parallel

  static Rules for_spec(MapSpec spec) {
    const double m = spec_scale(spec) / 1000.0;  // metres per mm on the map
    const double dash = form_line_dash_mm(spec);
    return {8 * m,   0.25 * m, 1 * m, 5 * m, 3 * m, (2 * dash + dash / 10) * m,
            1.0 * m, 0.5 * m,  10 * m};
  }
};

inline bool is_form_line(const ContourConfigs& configs, double h) {
  return configs.layer_name_from_height(h) == "103_Form_Line";
}

// The nearest contour level (not a form line) above (`dir` 1) or below (-1) `h`.
inline double neighbour_level(const ContourConfigs& configs, double h, int dir) {
  const double step = configs.min_interval();
  for (int k = 1; k <= 64; k++) {
    if (!is_form_line(configs, h + dir * k * step)) return h + dir * k * step;
  }
  return h + dir * step;
}

// Whether the contours either side of form line height `h` are more than
// `r.flat` apart at `p`. `index` holds the contours; `data_reach` is how far the
// data goes from `p` (a contour beyond it can't be seen, so near the edge of the
// data nothing is a flat).
inline bool on_flat(const contour_geometry::SegmentIndex& index, const ContourConfigs& configs,
                    const Rules& r, double h, const Point& p, double data_reach) {
  const double reach = std::min(r.flat, data_reach);
  const auto u = index.nearest(neighbour_level(configs, h, 1), p, reach);
  const auto d = index.nearest(neighbour_level(configs, h, -1), p, reach);
  // One not found is at least `reach` away.
  return (u ? u->distance : reach) + (d ? d->distance : reach) > r.flat;
}

// The creeks on the map, where form lines are cut.
class Creeks {
 public:
  explicit Creeks(const std::vector<std::vector<Point>>& lines) {
    for (const std::vector<Point>& line : lines) {
      for (size_t i = 0; i + 1 < line.size(); i++) {
        const size_t s = m_segments.size();
        m_segments.emplace_back(line[i], line[i + 1]);
        for_cells(line[i], line[i + 1], [&](long long cx, long long cy) {
          m_cells[{cx, cy}].push_back(s);
          return false;
        });
      }
    }
  }

  // Whether a creek crosses (or touches) the segment a..b.
  bool crosses(const Point& a, const Point& b) const {
    return for_cells(a, b, [&](long long cx, long long cy) {
      const auto it = m_cells.find({cx, cy});
      if (it == m_cells.end()) return false;
      return std::any_of(it->second.begin(), it->second.end(), [&](size_t s) {
        return intersect(a, b, m_segments[s].first, m_segments[s].second);
      });
    });
  }

  // For each segment of the line through `pts` (and back to the start if
  // `closed`), whether a creek crosses it.
  std::vector<bool> crossed(const std::vector<Point>& pts, bool closed) const {
    const size_t n = pts.size();
    std::vector<bool> out(closed ? n : (n > 0 ? n - 1 : 0));
    for (size_t i = 0; i < out.size(); i++) out[i] = crosses(pts[i], pts[(i + 1) % n]);
    return out;
  }

 private:
  static constexpr double CELL = 20;  // m

  // Calls `f` with each grid cell the box of a..b covers, until it returns true.
  template <typename F>
  static bool for_cells(const Point& a, const Point& b, F&& f) {
    const auto cell = [](double v) { return static_cast<long long>(std::floor(v / CELL)); };
    for (long long cx = cell(std::min(a.x(), b.x())); cx <= cell(std::max(a.x(), b.x())); cx++) {
      for (long long cy = cell(std::min(a.y(), b.y())); cy <= cell(std::max(a.y(), b.y())); cy++) {
        if (f(cx, cy)) return true;
      }
    }
    return false;
  }

  static bool intersect(const Point& a, const Point& b, const Point& c, const Point& d) {
    const auto side = [](const Point& o, const Point& p, const Point& q) {
      return (p.x() - o.x()) * (q.y() - o.y()) - (p.y() - o.y()) * (q.x() - o.x());
    };
    return side(a, b, c) * side(a, b, d) <= 0 && side(c, d, a) * side(c, d, b) <= 0 &&
           std::max(a.x(), b.x()) >= std::min(c.x(), d.x()) &&
           std::max(c.x(), d.x()) >= std::min(a.x(), b.x()) &&
           std::max(a.y(), b.y()) >= std::min(c.y(), d.y()) &&
           std::max(c.y(), d.y()) >= std::min(a.y(), b.y());
  }

  std::vector<std::pair<Point, Point>> m_segments;
  std::map<std::pair<long long, long long>, std::vector<size_t>> m_cells;
};

// `c` (a form line) cut where creeks cross it, except where `flat` holds at both
// ends of the crossing segment; the pieces at least `min_length` long.
inline std::vector<Contour> cut_at(const Contour& c, const Creeks& creeks, double min_length,
                                   const std::function<bool(const Point&)>& flat = {}) {
  const bool closed = c.is_loop();
  const std::vector<Point> pts = closed ? contour_geometry::ring_of(c) : c.points();
  std::vector<bool> crossed = creeks.crossed(pts, closed);
  for (size_t i = 0; i < crossed.size() && flat; i++) {
    crossed[i] = crossed[i] && !(flat(pts[i]) && flat(pts[(i + 1) % pts.size()]));
  }
  const auto first = std::find(crossed.begin(), crossed.end(), true);
  if (first == crossed.end()) return {c};
  const size_t n = pts.size();
  // A closed line is opened after its first crossing.
  const size_t start = closed ? static_cast<size_t>(first - crossed.begin() + 1) % n : 0;
  std::vector<Contour> out;
  std::vector<Point> piece;
  for (size_t k = 0; k < n; k++) {
    const size_t i = (start + k) % n;
    piece.push_back(pts[i]);
    if (k + 1 == n || (i < crossed.size() && crossed[i])) {
      if (piece.size() >= 2 && contour_geometry::length_of(piece) >= min_length) {
        out.emplace_back(c.height(), std::vector<Point>(piece));
      }
      piece.clear();
    }
  }
  return out;
}

namespace detail {

// What a form line vertex shows: whether it departs from where an even slope
// between the neighbouring contours would put it, and whether it runs there and
// parallel to them.
struct Vertex {
  bool departs = false;
  bool settled = true;
};

// Arc length from vertex i to the next one (cyclic if `closed`).
inline double step(const std::vector<Point>& pts, size_t i, bool closed) {
  const size_t j = i + 1 < pts.size() ? i + 1 : (closed ? 0 : i);
  return (pts[j] - pts[i]).magnitude();
}

// The stretches [first, last] of vertices to keep (last < first wraps round a
// closed line); `whole` if a closed line is kept all round.
inline std::vector<std::pair<size_t, size_t>> kept(const std::vector<Point>& pts, bool closed,
                                                   const std::vector<Vertex>& v, const Rules& r,
                                                   bool& whole) {
  const size_t n = pts.size();
  whole = false;
  std::vector<bool> keep(n);
  for (size_t i = 0; i < n; i++) keep[i] = v[i].departs;
  if (std::none_of(keep.begin(), keep.end(), [](bool b) { return b; })) return {};
  auto next = [&](size_t i) { return i + 1 < n ? i + 1 : (closed ? 0 : n); };
  auto prev = [&](size_t i) { return i > 0 ? i - 1 : (closed ? n - 1 : n); };

  // Carry each departure on until the line runs as the contours do again.
  const std::vector<bool> departs = keep;
  for (size_t i = 0; i < n; i++) {
    if (!departs[i]) continue;
    for (const bool forward : {true, false}) {
      size_t j = i;
      double length = 0;
      for (size_t steps = 0; steps < n; steps++) {
        const size_t k = forward ? next(j) : prev(j);
        if (k == n || departs[k]) break;
        length += step(pts, forward ? j : k, closed);
        keep[k] = true;
        j = k;
        if ((length >= r.extend_min && v[k].settled) || length >= r.extend_max) break;
      }
    }
  }

  // Runs of kept vertices, as [first, last].
  std::vector<std::pair<size_t, size_t>> runs;
  if (std::all_of(keep.begin(), keep.end(), [](bool b) { return b; })) {
    if (closed) {
      whole = true;
      return {};
    }
    runs.push_back({0, n - 1});
  } else {
    // Start just after a dropped vertex, so that a run never wraps past the start.
    size_t start = 0;
    if (closed) {
      while (keep[start]) start++;
    }
    for (size_t s = 0; s < n; s++) {
      const size_t i = (start + s) % n;
      const bool begins = keep[i] && (s == 0 || !keep[(i + n - 1) % n]);
      if (begins) runs.push_back({i, i});
      if (keep[i]) runs.back().second = i;
    }
  }

  auto length_of = [&](size_t a, size_t b) {
    double len = 0;
    for (size_t i = a; i != b; i = (i + 1) % n) len += step(pts, i, closed);
    return len;
  };
  // Join runs whose gap is short.
  std::vector<std::pair<size_t, size_t>> joined;
  for (const auto& run : runs) {
    if (!joined.empty() && length_of(joined.back().second, run.first) < r.merge_gap) {
      joined.back().second = run.second;
    } else {
      joined.push_back(run);
    }
  }
  // Round a closed line, the gap from the last run back to the first.
  if (closed && !joined.empty()) {
    double total = 0;
    for (size_t i = 0; i < n; i++) total += step(pts, i, closed);
    const double gap = joined.size() == 1
                           ? total - length_of(joined.front().first, joined.front().second)
                           : length_of(joined.back().second, joined.front().first);
    if (gap < r.merge_gap) {
      if (joined.size() == 1) {
        whole = true;
        return {};
      }
      joined.front().first = joined.back().first;
      joined.pop_back();
    }
  }
  std::vector<std::pair<size_t, size_t>> out;
  for (const auto& run : joined) {
    if (length_of(run.first, run.second) >= r.min_length) out.push_back(run);
  }
  return out;
}

// A stretch of form line kept, or a whole closed one.
struct Piece {
  double height;
  std::pair<long long, long long> gap;  // the contour levels either side
  std::vector<Point> points;
  std::vector<double> spacing;  // open: the distance between the contours either side
  bool ring = false;
  double score = 0;  // how much it shows
};

// Whether `b` is in the same place as `a` (another level between the same contours).
inline bool overlaps(const Piece& a, const Piece& b) {
  using namespace contour_geometry;
  if (a.ring != b.ring) return false;
  if (a.ring) {
    return point_in_ring(a.points.front(), b.points) || point_in_ring(b.points.front(), a.points);
  }
  for (size_t i = 0; i < b.points.size(); i++) {
    for (size_t k = 0; k + 1 < a.points.size(); k++) {
      if (segment_distance(b.points[i], a.points[k], a.points[k + 1]) < b.spacing[i]) return true;
    }
  }
  return false;
}

}  // namespace detail

// `contours` with the form lines cut down to where they add to the contours.
// `dem` is the grid they were traced from; it measures knolls and depressions.
// `creeks` are the watercourses on the map.
inline std::vector<Contour> select_form_lines(const std::vector<Contour>& contours,
                                              const ContourConfigs& configs,
                                              const GeoGrid<double>& dem, MapSpec spec,
                                              const std::vector<std::vector<Point>>& creeks = {}) {
  using namespace contour_geometry;
  const double level_step = configs.min_interval();
  if (!(level_step > 0) || level_step == std::numeric_limits<double>::max()) return contours;
  auto is_form_line = [&](double h) { return form_lines::is_form_line(configs, h); };
  auto level_of = [&](double h) { return std::llround(h / level_step); };
  const Rules r = Rules::for_spec(spec);

  std::vector<const Contour*> neighbours;
  std::vector<Extent2D> neighbour_extents;
  for (const Contour& c : contours) {
    if (!is_form_line(c.height()) && c.points().size() > 1) {
      neighbours.push_back(&c);
      neighbour_extents.push_back(ring_extent(c.points()));
    }
  }
  const SegmentIndex index(neighbours, r.search / 2, level_step);
  const Creeks creek_set(creeks);
  auto neighbour_level = [&](double h, int dir) {
    return form_lines::neighbour_level(configs, h, dir);
  };
  const double cos_parallel = std::cos(Rules::PARALLEL_DEG * std::numbers::pi / 180);

  std::vector<Contour> out;
  std::vector<detail::Piece> pieces;
  for (const Contour& c : contours) {
    if (!is_form_line(c.height()) || c.points().size() < 2) {
      out.push_back(c);
      continue;
    }
    const double h = c.height();
    const double up = neighbour_level(h, 1);
    const double down = neighbour_level(h, -1);
    const std::pair<long long, long long> gap{level_of(down), level_of(up)};
    const bool closed = c.is_loop();
    const std::vector<Point> pts = closed ? ring_of(c) : c.points();
    const size_t n = pts.size();
    if (n < 2) continue;

    if (closed) {
      // A knoll or depression only the form line shows: keep or drop it whole.
      const Extent2D ext = ring_extent(pts);
      bool contour_inside = false;
      for (size_t k = 0; k < neighbours.size() && !contour_inside; k++) {
        const Extent2D& e = neighbour_extents[k];
        contour_inside = e.minx >= ext.minx && e.maxx <= ext.maxx && e.miny >= ext.miny &&
                         e.maxy <= ext.maxy && point_in_ring(neighbours[k]->points().front(), pts);
      }
      if (!contour_inside) {
        const std::vector<bool> ring_crossed = creek_set.crossed(pts, true);
        if (std::find(ring_crossed.begin(), ring_crossed.end(), true) != ring_crossed.end()) {
          continue;  // a pool on a creek
        }
        const std::optional<Inside> in = ground_inside(dem, pts);
        if (!in || std::max(ext.maxx - ext.minx, ext.maxy - ext.miny) < r.min_closed) continue;
        const bool knoll = in->mean > h;
        // Ground just outside the form line.
        const double inside_left = signed_area(pts) > 0 ? 1.0 : -1.0;  // counter-clockwise
        double around = 0;
        size_t samples = 0;
        for (size_t i = 0; i < n; i++) {
          const Point d = unit(pts[(i + 1) % n] - pts[(i + n - 1) % n]);
          const Point outward = scaled(left_of(d), -inside_left);
          if (const auto g = sample(dem, pts[i] + scaled(outward, r.ring_offset))) {
            around += *g;
            samples++;
          }
        }
        if (samples == 0) continue;
        around /= static_cast<double>(samples);
        const double relief = knoll ? in->max - around : around - in->min;
        if (relief >= Rules::MIN_RELIEF) {
          pieces.push_back({h, gap, c.points(), {}, true, relief});
        }
        continue;
      }
    }

    // Where an even slope would put the form line, from the contour below.
    const double expected = (h - down) / (up - down);
    std::vector<detail::Vertex> v(n);
    std::vector<double> spacing(n, r.search), departure(n, 0);
    std::vector<bool> uphill(n, false);  // nearer the contour above than an even slope puts it
    std::vector<bool> flat(n, false);
    for (size_t i = 0; i < n; i++) {
      const Point& p = pts[i];
      const size_t a = i > 0 ? i - 1 : (closed ? n - 1 : 0);
      const size_t b = i + 1 < n ? i + 1 : (closed ? 0 : n - 1);
      const Point dir = unit(pts[b] - pts[a]);
      // A neighbour not found is as far as the search, or the edge of the data.
      const double edge = distance_to_edge(dem, p);
      const double reach = std::min(r.search, edge);
      flat[i] = on_flat(index, configs, r, h, p, edge);
      const auto u = index.nearest(up, p, reach);
      const auto d = index.nearest(down, p, reach);
      if (!u && !d) continue;
      const double du = u ? u->distance : reach;
      const double dd = d ? d->distance : reach;
      if (du + dd <= 0) continue;
      spacing[i] = du + dd;
      departure[i] = std::abs(dd / (du + dd) - expected);
      uphill[i] = dd / (du + dd) > expected;
      v[i].departs =
          departure[i] >= Rules::DEPART && std::abs(dd - expected * (du + dd)) >= r.min_offset;
      const bool parallel = (!u || std::abs(dot(dir, u->direction)) >= cos_parallel) &&
                            (!d || std::abs(dot(dir, d->direction)) >= cos_parallel);
      v[i].settled = departure[i] <= Rules::SETTLED && parallel;
    }
    // On a flat the form line shows the shape of the ground wherever it runs.
    for (size_t i = 0; i < n; i++) v[i].departs = v[i].departs || flat[i];

    // The kept stretches of the points `idx` (in order; round a closed line if
    // `ring`).
    const auto keep = [&](const std::vector<size_t>& idx, bool ring) {
      std::vector<Point> p;
      std::vector<detail::Vertex> pv;
      for (size_t i : idx) {
        p.push_back(pts[i]);
        pv.push_back(v[i]);
      }
      const size_t m = p.size();
      bool whole = false;
      for (const auto& [first, last] : detail::kept(p, ring, pv, r, whole)) {
        detail::Piece piece{h, gap, {}, {}, false, 0};
        for (size_t k = first;; k = (k + 1) % m) {
          piece.points.push_back(p[k]);
          piece.spacing.push_back(spacing[idx[k]]);
          if (k != last) piece.score += departure[idx[k]] * detail::step(p, k, ring);
          if (k == last) break;
        }
        pieces.push_back(std::move(piece));
      }
      if (whole) {
        detail::Piece piece{h, gap, c.points(), spacing, false, 0};
        piece.spacing.push_back(spacing.front());  // the closing point
        for (size_t i = 0; i < n; i++) piece.score += departure[i] * detail::step(pts, i, closed);
        pieces.push_back(std::move(piece));
      }
    };

    // Where creeks cross the line: segment i runs from point i to the next.
    std::vector<bool> crossed = creek_set.crossed(pts, closed);
    // On a flat it is kept across creeks.
    for (size_t i = 0; i < crossed.size(); i++) {
      crossed[i] = crossed[i] && !(flat[i] && flat[(i + 1) % n]);
    }
    const auto first_crossing = std::find(crossed.begin(), crossed.end(), true);
    if (first_crossing == crossed.end()) {
      std::vector<size_t> all(n);
      for (size_t i = 0; i < n; i++) all[i] = i;
      keep(all, closed);
      continue;
    }
    // A departure uphill (into a re-entrant) that a creek crosses is the creek's
    // gully: the creek shows it.
    const auto at_crossing = [&](size_t i) {
      return (i < crossed.size() && crossed[i]) ||
             (i > 0 ? crossed[i - 1] : closed && crossed.back());
    };
    for (size_t i = 0; i < n;) {
      size_t j = i;
      bool gully = false;
      for (; j < n && v[j].departs; j++) gully = gully || (at_crossing(j) && uphill[j]);
      if (gully) {
        for (size_t k = i; k < j; k++) v[k].departs = flat[k];
      }
      i = std::max(j, i + 1);
    }
    // The line between crossings, each part on its own (a closed line is opened
    // after its first crossing).
    const size_t start = closed ? static_cast<size_t>(first_crossing - crossed.begin() + 1) % n : 0;
    std::vector<size_t> part;
    for (size_t k = 0; k < n; k++) {
      const size_t i = (start + k) % n;
      part.push_back(i);
      if (k + 1 == n || (i < crossed.size() && crossed[i])) {
        if (part.size() >= 2) keep(part, false);
        part.clear();
      }
    }
  }

  // One form line between neighbouring contours: the most telling first.
  std::stable_sort(
      pieces.begin(), pieces.end(),
      [](const detail::Piece& a, const detail::Piece& b) { return a.score > b.score; });
  std::vector<const detail::Piece*> accepted;
  for (const detail::Piece& piece : pieces) {
    const bool clashes = std::any_of(accepted.begin(), accepted.end(), [&](const detail::Piece* a) {
      return a->gap == piece.gap && a->height != piece.height && detail::overlaps(*a, piece);
    });
    if (clashes) continue;
    accepted.push_back(&piece);
    out.emplace_back(piece.height, std::vector<Point>(piece.points));
  }
  return out;
}

}  // namespace form_lines
