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
#include <numbers>
#include <numeric>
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
  double search;       // how far to look for the neighbouring contours
  double min_offset;   // a departure the eye sees
  double extend_min;   // carried on at least this far past a departure
  double extend_max;   // ... and at most this far, if it never runs parallel
  double merge_gap;    // kept stretches closer than this are joined
  double min_length;   // non-closed: two dashes and a gap
  double min_closed;   // closed: 1.1 mm outside measure, so 1.0 mm along the line
  double ring_offset;  // where the ground around a closed form line is sampled
  double flat;         // contours further apart than this either side: a flat
  static constexpr double MIN_RELIEF = 1.0;  // m, of a form line knoll or depression
  // How far a form line is from where an even slope would put it, as a fraction of
  // the way from the contour below to the one above: a departure, and back.
  static constexpr double DEPART = 0.2;
  static constexpr double SETTLED = 0.1;
  static constexpr double PARALLEL_DEG = 20.0;  // ... and running parallel

  static Rules for_spec(MapSpec spec) {
    const double m = spec_scale(spec) / 1000.0;  // metres per mm on the map
    const double dash = form_line_dash_mm(spec);
    return {.search = 8 * m,
            .min_offset = 0.25 * m,
            .extend_min = 1 * m,
            .extend_max = 5 * m,
            .merge_gap = 3 * m,
            .min_length = (2 * dash + dash / 10) * m,
            .min_closed = 1.0 * m,
            .ring_offset = 0.5 * m,
            .flat = 10 * m};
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

using Found = std::optional<contour_geometry::SegmentIndex::Nearest>;

// The distance between the contours either side, `u` and `d`, looked for within
// `reach` (one not found is at least that far).
inline double spacing(const Found& u, const Found& d, double reach) {
  return (u ? u->distance : reach) + (d ? d->distance : reach);
}

// Whether the contours at levels `up` and `down` in `index` are more than
// `r.flat` apart at `p`. `data_reach` is how far the data goes from `p` (a
// contour beyond it can't be seen, so near the edge of the data nothing is a flat).
inline bool on_flat(const contour_geometry::SegmentIndex& index, const Rules& r, double up,
                    double down, const Point& p, double data_reach) {
  const double reach = std::min(r.flat, data_reach);
  return spacing(index.nearest(up, p, reach), index.nearest(down, p, reach), reach) > r.flat;
}

// The creeks on the map, where form lines are cut.
class Creeks {
 public:
  explicit Creeks(const std::vector<std::vector<Point>>& lines) : m_grid(CELL) {
    for (const std::vector<Point>& line : lines) {
      for (size_t i = 0; i + 1 < line.size(); i++) m_grid.add(line[i], line[i + 1]);
    }
  }

  // Whether a creek crosses (or touches) the segment a..b.
  bool crosses(const Point& a, const Point& b) const {
    return m_grid.any_near(a, b, [&](const contour_geometry::Segment& s) {
      return intersect(a, b, s.first, s.second);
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

  contour_geometry::SegmentGrid m_grid;
};

// For each segment of the line through `pts` (and back to the start if
// `closed`), whether it is cut: a creek crosses it, and `flat(i)` doesn't hold at
// both its ends (on a flat a form line is kept across creeks).
template <typename Flat>
std::vector<bool> cuts(const Creeks& creeks, const std::vector<Point>& pts, bool closed,
                       Flat&& flat) {
  std::vector<bool> cut = creeks.crossed(pts, closed);
  for (size_t i = 0; i < cut.size(); i++) {
    cut[i] = cut[i] && !(flat(i) && flat((i + 1) % pts.size()));
  }
  return cut;
}

// The runs of the `n` points between cuts (segment i runs from point i to the
// next; a closed line is opened after its first cut); none if nothing is cut.
inline std::vector<std::vector<size_t>> split_at(const std::vector<bool>& cut, size_t n,
                                                 bool closed) {
  const auto first = std::find(cut.begin(), cut.end(), true);
  if (first == cut.end()) return {};
  const size_t start = closed ? static_cast<size_t>(first - cut.begin() + 1) % n : 0;
  std::vector<std::vector<size_t>> runs(1);
  for (size_t k = 0; k < n; k++) {
    const size_t i = (start + k) % n;
    runs.back().push_back(i);
    if (k + 1 < n && i < cut.size() && cut[i]) runs.emplace_back();
  }
  return runs;
}

// `c` (a form line) cut where creeks cross it, except where `flat` holds at both
// ends of the crossing segment; the pieces at least `min_length` long.
inline std::vector<Contour> cut_at(const Contour& c, const Creeks& creeks, double min_length,
                                   const std::function<bool(const Point&)>& flat) {
  const bool closed = c.is_loop();
  const std::vector<Point> pts = closed ? contour_geometry::ring_of(c) : c.points();
  const std::vector<std::vector<size_t>> runs = split_at(
      cuts(creeks, pts, closed, [&](size_t i) { return flat(pts[i]); }), pts.size(), closed);
  if (runs.empty()) return {c};
  std::vector<Contour> out;
  for (const std::vector<size_t>& run : runs) {
    std::vector<Point> piece;
    for (const size_t i : run) piece.push_back(pts[i]);
    if (piece.size() >= 2 && length_of(piece) >= min_length) {
      out.emplace_back(c.height(), std::move(piece));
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
  bool uphill = false;   // nearer the contour above than an even slope puts it
  bool flat = false;     // the contours either side are far apart
  double spacing = 0;    // between the contours either side
  double departure = 0;  // from where an even slope puts it, a fraction of `spacing`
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

  // Arc length to each vertex; at[n] is all of it (round a closed line).
  std::vector<double> at(n + 1, 0);
  for (size_t i = 0; i < n; i++) at[i + 1] = at[i] + step(pts, i, closed);
  // From vertex a on to vertex b (round past the start if b < a).
  const auto span = [&](size_t a, size_t b) {
    return b >= a ? at[b] - at[a] : at[n] - at[a] + at[b];
  };
  // Join runs whose gap is short.
  std::vector<std::pair<size_t, size_t>> joined;
  for (const auto& run : runs) {
    if (!joined.empty() && span(joined.back().second, run.first) < r.merge_gap) {
      joined.back().second = run.second;
    } else {
      joined.push_back(run);
    }
  }
  // Round a closed line, the gap from the last run back to the first.
  if (closed && !joined.empty()) {
    const double gap = joined.size() == 1
                           ? at[n] - span(joined.front().first, joined.front().second)
                           : span(joined.back().second, joined.front().first);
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
    if (span(run.first, run.second) >= r.min_length) out.push_back(run);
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
  auto level_of = [&](double h) { return std::llround(h / level_step); };
  const Rules r = Rules::for_spec(spec);

  std::vector<const Contour*> neighbours;
  std::vector<Extent2D> neighbour_extents;
  for (const Contour& c : contours) {
    if (!is_form_line(configs, c.height()) && c.points().size() > 1) {
      neighbours.push_back(&c);
      neighbour_extents.push_back(ring_extent(c.points()));
    }
  }
  const SegmentIndex index(neighbours, r.search / 2, level_step);
  const Creeks creek_set(creeks);
  const double cos_parallel = std::cos(Rules::PARALLEL_DEG * std::numbers::pi / 180);

  std::vector<Contour> out;
  std::vector<detail::Piece> pieces;
  for (const Contour& c : contours) {
    const double h = c.height();
    if (!is_form_line(configs, h) || c.points().size() < 2) {
      out.push_back(c);
      continue;
    }
    const double up = neighbour_level(configs, h, 1);
    const double down = neighbour_level(configs, h, -1);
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
        contour_inside = extent_contains(ext, neighbour_extents[k]) &&
                         point_in_ring(neighbours[k]->points().front(), pts);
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
        const double area = signed_area(pts);
        double around = 0;
        size_t samples = 0;
        for (size_t i = 0; i < n; i++) {
          if (const auto g = sample(dem, pts[i] - inward_normal(pts, i, area) * r.ring_offset)) {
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
    std::vector<detail::Vertex> v(n, detail::Vertex{.spacing = r.search});
    for (size_t i = 0; i < n; i++) {
      const Point& p = pts[i];
      detail::Vertex& vx = v[i];
      const size_t a = i > 0 ? i - 1 : (closed ? n - 1 : 0);
      const size_t b = i + 1 < n ? i + 1 : (closed ? 0 : n - 1);
      const Point dir = unit(pts[b] - pts[a]);
      // The neighbouring contours as far as a flat reaches (further than the
      // search), or the edge of the data ...
      const double edge = distance_to_edge(dem, p);
      const double wide = std::min(r.flat, edge);
      Found u = index.nearest(up, p, wide);
      Found d = index.nearest(down, p, wide);
      vx.flat = spacing(u, d, wide) > r.flat;
      // ... and those within the search; one not found is as far as the search.
      const double reach = std::min(r.search, edge);
      if (u && u->distance > reach) u.reset();
      if (d && d->distance > reach) d.reset();
      if (!u && !d) continue;
      const double between = spacing(u, d, reach);
      if (between <= 0) continue;
      const double along = (d ? d->distance : reach) / between;  // from the contour below
      vx.spacing = between;
      vx.departure = std::abs(along - expected);
      vx.uphill = along > expected;
      vx.departs = vx.departure >= Rules::DEPART && vx.departure * between >= r.min_offset;
      const bool parallel = (!u || std::abs(dot(dir, u->direction)) >= cos_parallel) &&
                            (!d || std::abs(dot(dir, d->direction)) >= cos_parallel);
      vx.settled = vx.departure <= Rules::SETTLED && parallel;
    }
    // On a flat the form line shows the shape of the ground wherever it runs.
    for (detail::Vertex& vx : v) vx.departs = vx.departs || vx.flat;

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
          piece.spacing.push_back(pv[k].spacing);
          if (k == last) break;
          piece.score += pv[k].departure * detail::step(p, k, ring);
        }
        pieces.push_back(std::move(piece));
      }
      if (whole) {
        detail::Piece piece{h, gap, c.points(), {}, false, 0};
        for (size_t i = 0; i < n; i++) {
          piece.spacing.push_back(v[i].spacing);
          piece.score += v[i].departure * detail::step(pts, i, closed);
        }
        piece.spacing.push_back(v.front().spacing);  // the closing point
        pieces.push_back(std::move(piece));
      }
    };

    const std::vector<bool> cut = cuts(creek_set, pts, closed, [&](size_t i) { return v[i].flat; });
    const std::vector<std::vector<size_t>> parts = split_at(cut, n, closed);
    if (parts.empty()) {
      std::vector<size_t> all(n);
      std::iota(all.begin(), all.end(), 0);
      keep(all, closed);
      continue;
    }
    // A departure uphill (into a re-entrant) that a creek crosses is the creek's
    // gully: the creek shows it.
    const auto at_cut = [&](size_t i) {
      return (i < cut.size() && cut[i]) || (i > 0 ? cut[i - 1] : closed && cut.back());
    };
    for (size_t i = 0; i < n;) {
      size_t j = i;
      bool gully = false;
      for (; j < n && v[j].departs; j++) gully = gully || (at_cut(j) && v[j].uphill);
      if (gully) {
        for (size_t k = i; k < j; k++) v[k].departs = v[k].flat;
      }
      i = std::max(j, i + 1);
    }
    // The line between cuts, each part on its own.
    for (const std::vector<size_t>& part : parts) {
      if (part.size() >= 2) keep(part, false);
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
