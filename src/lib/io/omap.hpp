#pragma once

// OpenOrienteering Mapper (.omap) export.
//
// The output is built on a Mapper symbol set file (the ISOM 2017-2 and ISSprOM
// 2019-2 sets in assets/omapper, derived from OpenOrienteering Mapper's, GPL-3.0):
// its colours and symbols are kept, enlarged for scales larger than the set's,
// its georeferencing is replaced with the data's CRS (map up magnetic north, by
// the World Magnetic Model), and its empty map part is filled with our objects.
//
// Each GPKG layer is drawn with the symbol symbol_code_for_layer() gives it, as
// in the CRT files ("101_Contour" -> 101, "405_Forest" -> 405, "streams" -> 304).

#include <cpl_error.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <pugixml.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "io/gdal_init.hpp"
#include "io/wmm.hpp"
#include "isom/map_spec.hpp"
#include "printing/to_string.hpp"
#include "utilities/coordinate.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"
#include "utilities/resources.hpp"

namespace omap {

// The bundled symbol set (assets/omapper) for a map specification, at the
// specification's scale (ISOM 1:15 000, ISSprOM 1:4 000).
inline fs::path symbol_set_for(MapSpec spec) {
  return AssetRetriever::get_asset(fs::path("omapper") / (spec == MapSpec::ISSprOM
                                                              ? "ISSprOM 2019-2_4000.omap"
                                                              : "ISOM 2017-2_15000.omap"));
}

// Mapper symbol types (symbol.h): which geometries each one can carry.
enum SymbolType : int { Point = 1, Line = 2, Area = 4, Text = 8, Combined = 16 };

struct SymbolInfo {
  int id;
  int type;
};

// Contours are drawn as smooth curves no further than this from the traced line:
// 0.1 mm on the paper, half a contour's width (0.001 mm map units).
inline constexpr double CURVE_TOLERANCE = 100;

struct OmapExportStats {
  size_t objects = 0;
  size_t skipped_unknown_layer = 0;   // features in layers with no ISOM code
  size_t skipped_missing_symbol = 0;  // ISOM code not in the symbol set
  size_t skipped_wrong_geometry = 0;  // e.g. a line on an area symbol
  size_t templates = 0;               // background images referenced
};

// A georeferenced raster to show behind the map in Mapper. It must be an image
// Mapper can display (8-bit grey, RGB or RGBA); float DEMs show as nothing.
struct OmapTemplate {
  fs::path path;
  bool visible = false;
};

// The display-ready rasters blaze writes into an output directory, back to
// front. Fine slope is shown by default: it is the one to draw cliffs,
// knolls and form lines from.
inline std::vector<OmapTemplate> default_templates(const fs::path& dir) {
  return {{dir / "final_img_vector.tif", false},
          {dir / "final_img.tif", false},
          {dir / "vege_color.tif", false},
          {dir / "ground_intensity.tif", false},
          {dir / "slope.tif", false},
          {dir / "fine_slope.tif", true}};
}

namespace detail {

// `node`, emptied of its attributes and children.
inline pugi::xml_node cleared(pugi::xml_node node) {
  node.remove_attributes();
  node.remove_children();
  return node;
}

struct Feature {
  std::string code;
  enum class Kind { Point, Line, Area } kind;
  std::vector<std::vector<Coordinate2D<double>>> parts;  // area: exterior then holes
  double azimuth = 0;  // point: where it points, degrees clockwise from grid north
};

inline void append_ring(const OGRLineString* ls, std::vector<Coordinate2D<double>>& out) {
  out.reserve(ls->getNumPoints());
  for (int i = 0; i < ls->getNumPoints(); i++) out.emplace_back(ls->getX(i), ls->getY(i));
}

// Flatten one OGR geometry into Features (multi-geometries become several).
inline void collect_geometry(const OGRGeometry* geom, const std::string& code,
                             std::vector<Feature>& out) {
  if (geom == nullptr || geom->IsEmpty()) return;
  switch (wkbFlatten(geom->getGeometryType())) {
    case wkbPoint: {
      const auto* p = geom->toPoint();
      out.push_back({code, Feature::Kind::Point, {{Coordinate2D<double>(p->getX(), p->getY())}}});
      break;
    }
    case wkbLineString: {
      Feature f{code, Feature::Kind::Line, {{}}};
      append_ring(geom->toLineString(), f.parts[0]);
      out.push_back(std::move(f));
      break;
    }
    case wkbPolygon: {
      const auto* poly = geom->toPolygon();
      Feature f{code, Feature::Kind::Area, {}};
      f.parts.emplace_back();
      append_ring(poly->getExteriorRing(), f.parts.back());
      for (int h = 0; h < poly->getNumInteriorRings(); h++) {
        f.parts.emplace_back();
        append_ring(poly->getInteriorRing(h), f.parts.back());
      }
      out.push_back(std::move(f));
      break;
    }
    case wkbMultiPoint:
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection: {
      const auto* coll = geom->toGeometryCollection();
      for (int i = 0; i < coll->getNumGeometries(); i++) {
        collect_geometry(coll->getGeometryRef(i), code, out);
      }
      break;
    }
    default:
      break;
  }
}

// Georeferencing of the map: projected coordinates -> Mapper map units
// (0.001 mm on paper, y down) around a reference point, plus what Mapper
// writes in its <georeferencing> element. Map up is magnetic north: Mapper
// turns map coordinates by the grivation (grid north to magnetic north) and
// keeps the declination and grivation it reads, so the objects are turned by
// the same rounded grivation that is written.
struct Georef {
  double e0 = 0, n0 = 0;  // reference point, projected metres
  double scale = 15000;
  double grid_scale_factor = 1.0;
  double declination_deg = 0.0;  // true north to magnetic north, east positive (0.01 deg)
  double grivation_deg = 0.0;    // grid north to magnetic north, east positive (0.01 deg)
  double lat0 = 0, lon0 = 0;
  std::string proj4;

  double units_per_metre() const { return 1e6 / (scale * grid_scale_factor); }

  std::pair<long long, long long> to_map(double x, double y) const {
    const double k = units_per_metre();
    const double a = grivation_deg * std::numbers::pi / 180, c = std::cos(a), s = std::sin(a);
    const double dx = x - e0, dy = y - n0;
    return {std::llround((c * dx - s * dy) * k), std::llround(-(s * dx + c * dy) * k)};
  }

  // Fill an empty <georeferencing> element.
  void write_to(pugi::xml_node g) const {
    g.append_attribute("scale") = std::llround(scale);
    g.append_attribute("grid_scale_factor").set_value(grid_scale_factor, 10);
    g.append_attribute("auxiliary_scale_factor") = 1;
    if (declination_deg != 0.0) g.append_attribute("declination").set_value(declination_deg, 10);
    if (grivation_deg != 0.0) g.append_attribute("grivation").set_value(grivation_deg, 10);
    pugi::xml_node projected = g.append_child("projected_crs");
    projected.append_attribute("id") = "PROJ.4";
    pugi::xml_node spec = projected.append_child("spec");
    spec.append_attribute("language") = "PROJ.4";
    spec.text() = proj4.c_str();
    pugi::xml_node ref = projected.append_child("ref_point");
    ref.append_attribute("x") = std::llround(e0);
    ref.append_attribute("y") = std::llround(n0);
    pugi::xml_node geographic = g.append_child("geographic_crs");
    geographic.append_attribute("id") = "Geographic coordinates";
    pugi::xml_node geographic_spec = geographic.append_child("spec");
    geographic_spec.append_attribute("language") = "PROJ.4";
    geographic_spec.text() = "+proj=latlong +datum=WGS84";
    pugi::xml_node ref_deg = geographic.append_child("ref_point_deg");
    ref_deg.append_attribute("lat").set_value(lat0, 10);
    ref_deg.append_attribute("lon").set_value(lon0, 10);
  }
};

// Fill in the CRS-dependent parts of `g` (ref point must already be set), with
// the magnetic declination at the reference point by `model` at `year` (decimal
// year). Returns an error message on failure.
inline std::optional<std::string> compute_georef(const OGRSpatialReference& srs_in, Georef& g,
                                                 const wmm::Model& model, double year) {
  OGRSpatialReference srs(srs_in);
  if (srs.IsCompound()) srs.StripVertical();
  if (!srs.IsProjected()) return "CRS is not projected";
  srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

  char* proj4 = nullptr;
  if (srs.exportToProj4(&proj4) != OGRERR_NONE || proj4 == nullptr) {
    CPLFree(proj4);
    return "CRS cannot be written as PROJ.4";
  }
  g.proj4 = proj4;
  CPLFree(proj4);
  for (const std::string drop : {" +type=crs", "+type=crs"}) {
    if (size_t p = g.proj4.find(drop); p != std::string::npos) g.proj4.erase(p, drop.size());
  }
  while (!g.proj4.empty() && g.proj4.back() == ' ') g.proj4.pop_back();
  // An explicit null datum shift (as Mapper writes after importing a GeoPackage)
  // keeps Mapper's reference point check exact instead of guessing a shift.
  if (g.proj4.find("+towgs84") == std::string::npos &&
      g.proj4.find("+datum=WGS84") == std::string::npos &&
      g.proj4.find("+nadgrids") == std::string::npos) {
    g.proj4 += " +towgs84=0,0,0,0,0,0,0";
  }

  std::unique_ptr<OGRSpatialReference> geog(srs.CloneGeogCS());
  if (!geog) return "CRS has no geographic base";
  geog->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  OGRSpatialReference wgs84;
  wgs84.SetWellKnownGeogCS("WGS84");
  wgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

  std::unique_ptr<OGRCoordinateTransformation> to_geog(
      OGRCreateCoordinateTransformation(&srs, geog.get()));
  std::unique_ptr<OGRCoordinateTransformation> from_geog(
      OGRCreateCoordinateTransformation(geog.get(), &srs));
  std::unique_ptr<OGRCoordinateTransformation> to_wgs84(
      OGRCreateCoordinateTransformation(&srs, &wgs84));
  if (!to_geog || !from_geog || !to_wgs84) return "cannot transform CRS to geographic";

  double lon = g.e0, lat = g.n0;
  if (!to_geog->Transform(1, &lon, &lat)) return "cannot transform reference point";

  // Grid scale factor and convergence from a short step due (true) north.
  constexpr double DLAT_DEG = 1e-4;
  double e1 = lon, n1 = lat + DLAT_DEG;
  if (!from_geog->Transform(1, &e1, &n1)) return "cannot transform reference point";
  const double de = e1 - g.e0, dn = n1 - g.n0;
  // True north points at grid bearing atan2(de, dn); grid north is the opposite
  // rotation: the convergence (grid north relative to true north, east positive).
  const double convergence_deg = -std::atan2(de, dn) * 180.0 / std::numbers::pi;
  OGRErr err = OGRERR_NONE;
  const double a = srs.GetSemiMajor(&err);
  const double inv_f = srs.GetInvFlattening(&err);
  const double f = inv_f > 0 ? 1.0 / inv_f : 0.0;
  const double e2 = f * (2.0 - f);
  const double s = std::sin(lat * std::numbers::pi / 180.0);
  const double meridian_radius = a * (1.0 - e2) / std::pow(1.0 - e2 * s * s, 1.5);
  const double ground = meridian_radius * DLAT_DEG * std::numbers::pi / 180.0;
  const double gsf = std::hypot(de, dn) / ground;
  g.grid_scale_factor =
      std::isfinite(gsf) && gsf > 0.5 && gsf < 1.5 ? std::round(gsf * 1e6) / 1e6 : 1.0;

  double wlon = g.e0, wlat = g.n0;
  if (!to_wgs84->Transform(1, &wlon, &wlat)) return "cannot transform reference point to WGS 84";
  g.lat0 = wlat;
  g.lon0 = wlon;
  // Rounded as Mapper keeps them (0.01 deg).
  const double declination = wmm::declination(model, wlat, wlon, 0.0, year);
  g.declination_deg = std::round(declination * 100.0) / 100.0;
  g.grivation_deg = std::round((declination - convergence_deg) * 100.0) / 100.0;
  return std::nullopt;
}

// A point in Mapper's map coordinates: x, y (0.001 mm on paper, y down) and
// flags (e.g. 18: close point and end of part).
using MapPoint = std::array<long long, 3>;

// Mapper's coordinate text, "x y [flags];" per point.
inline std::vector<MapPoint> parse_coords(const char* text) {
  std::vector<MapPoint> out;
  std::istringstream points(text);
  std::string point;
  while (std::getline(points, point, ';')) {
    std::istringstream fields(point);
    MapPoint p{0, 0, 0};
    if (fields >> p[0] >> p[1]) {
      fields >> p[2];
      out.push_back(p);
    }
  }
  return out;
}

inline std::string format_coords(const std::vector<MapPoint>& points) {
  std::ostringstream out;
  for (const auto& [x, y, flags] : points) {
    out << x << ' ' << y;
    if (flags != 0) out << ' ' << flags;
    out << ';';
  }
  return out.str();
}

// Append one path part to `out`; `closed` repeats the first point and flags it
// as close point + end of part. Adds nothing if too few points are left after
// rounding; returns whether it added the part.
inline bool add_part(std::vector<MapPoint>& out, const std::vector<Coordinate2D<double>>& pts,
                     bool closed, const Georef& g) {
  std::vector<MapPoint> m;
  m.reserve(pts.size() + 1);
  for (const auto& p : pts) {
    const auto [x, y] = g.to_map(p.x(), p.y());
    if (m.empty() || m.back()[0] != x || m.back()[1] != y) m.push_back({x, y, 0});
  }
  if (closed && m.size() > 1 && m.back() == m.front()) m.pop_back();
  if (m.size() < (closed ? 3u : 2u)) return false;
  if (closed) m.push_back({m.front()[0], m.front()[1], 18});
  out.insert(out.end(), m.begin(), m.end());
  return true;
}

// Make each re-entrant of a form line a dash point, where Mapper centres a dash
// rather than a gap: "The gaps between the form line dashes must be placed on
// reasonably straight sections of the form line" (ISOM 103), and a gap would hide
// the re-entrant. Blaze's contours run with higher ground on the left, so a
// re-entrant turns right. It counts if the line turns right by at least 45 degrees
// along the dash centred on it, net: a gradual curve through many points counts
// as much as a corner, and jitter cancels out. The dash point goes at the tip of
// the re-entrant, the point furthest into the hill from the line across the mouth
// around it (between the points half a dash either side); dash points are at
// least 1.5 dashes apart. `dash` is in map units.
inline void mark_reentrants(std::vector<MapPoint>& pts, double dash) {
  const size_t n = pts.size();
  if (n < 3 || !(dash > 0)) return;
  // Along the line, and the turns before each point (right positive: Mapper's
  // y axis points down, so a clockwise turn has a positive cross product).
  std::vector<double> s(n, 0), turned(n + 1, 0);
  for (size_t i = 0; i < n; i++) {
    double turn = 0;
    if (i > 0) {
      s[i] = s[i - 1] +
             std::hypot(double(pts[i][0] - pts[i - 1][0]), double(pts[i][1] - pts[i - 1][1]));
    }
    if (i > 0 && i + 1 < n) {
      const double ux = double(pts[i][0] - pts[i - 1][0]), uy = double(pts[i][1] - pts[i - 1][1]);
      const double vx = double(pts[i + 1][0] - pts[i][0]), vy = double(pts[i + 1][1] - pts[i][1]);
      turn = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    }
    turned[i + 1] = turned[i] + turn;
  }
  // The points within half a dash of each point: [from, to).
  std::vector<size_t> from(n), to(n);
  std::vector<bool> bend(n, false);
  for (size_t i = 0, a = 0, b = 0; i < n; i++) {
    while (s[i] - s[a] > dash / 2) a++;
    b = std::max(b, i + 1);
    while (b < n && s[b] - s[i] <= dash / 2) b++;
    from[i] = a;
    to[i] = b;
    bend[i] = turned[b] - turned[a] >= std::numbers::pi / 4;
  }
  // One dash point per run of bending points.
  std::vector<std::pair<double, size_t>> centres;  // turn, point
  for (size_t i = 0; i < n; i++) {
    if (!bend[i] || (i > 0 && bend[i - 1])) continue;
    size_t j = i;
    while (j + 1 < n && bend[j + 1]) j++;
    // How far `k` is into the hill (to the left: a negative cross product).
    const auto depth = [&](size_t k) {
      const MapPoint &a = pts[from[k]], &b = pts[to[k] - 1];
      const double mx = double(b[0] - a[0]), my = double(b[1] - a[1]);
      const double mouth = std::hypot(mx, my);
      if (mouth == 0) return 0.0;
      return -(mx * double(pts[k][1] - a[1]) - my * double(pts[k][0] - a[0])) / mouth;
    };
    size_t deepest = i;
    for (size_t k = from[i]; k < to[j]; k++) {
      if (depth(k) > depth(deepest)) deepest = k;
    }
    centres.emplace_back(turned[to[j]] - turned[from[i]], deepest);
  }
  std::sort(centres.begin(), centres.end(), std::greater<>());
  std::vector<double> placed;
  for (const auto& [turn, i] : centres) {
    if (std::any_of(placed.begin(), placed.end(),
                    [&](double p) { return std::abs(p - s[i]) < 1.5 * dash; })) {
      continue;
    }
    placed.push_back(s[i]);
    pts[i][2] |= 32;  // dash point
  }
}

// Smooth curves for traced lines, as Mapper's own: cubic Bezier curves fitted to
// the points within `tolerance` (Schneider, "An Algorithm for Automatically
// Fitting Digitized Curves", Graphics Gems, 1990). Fewer nodes, smooth between
// them; the ends and dash points stay nodes, with their flags.
namespace curves {

struct Vec {
  double x, y;
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
inline Vec operator*(Vec a, double k) { return {a.x * k, a.y * k}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
inline double norm(Vec a) { return std::sqrt(dot(a, a)); }
inline Vec unit(Vec a) {
  const double n = norm(a);
  return n > 0 ? a * (1 / n) : Vec{0, 0};
}

struct Cubic {
  Vec p0, p1, p2, p3;
  Vec at(double t) const {
    const double s = 1 - t;
    return p0 * (s * s * s) + p1 * (3 * s * s * t) + p2 * (3 * s * t * t) + p3 * (t * t * t);
  }
  Vec d1(double t) const {
    const double s = 1 - t;
    return (p1 - p0) * (3 * s * s) + (p2 - p1) * (6 * s * t) + (p3 - p2) * (3 * t * t);
  }
  Vec d2(double t) const {
    return (p2 - p1 * 2 + p0) * (6 * (1 - t)) + (p3 - p2 * 2 + p1) * (6 * t);
  }
};

// The cubic from d[first] to d[last] nearest the points between (least squares)
// at parameters `u`, leaving along `t1` and arriving against `t2` (both unit).
inline Cubic least_squares(const std::vector<Vec>& d, size_t first, size_t last,
                           const std::vector<double>& u, Vec t1, Vec t2) {
  const Vec p0 = d[first], p3 = d[last];
  double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
  for (size_t i = 0; i < u.size(); i++) {
    const double t = u[i], s = 1 - t;
    const Vec a1 = t1 * (3 * s * s * t), a2 = t2 * (3 * s * t * t);
    c00 += dot(a1, a1);
    c01 += dot(a1, a2);
    c11 += dot(a2, a2);
    const Vec rest =
        d[first + i] - (p0 * (s * s * s + 3 * s * s * t) + p3 * (3 * s * t * t + t * t * t));
    x0 += dot(a1, rest);
    x1 += dot(a2, rest);
  }
  const double det = c00 * c11 - c01 * c01;
  double a = 0, b = 0;
  if (det != 0) {
    a = (x0 * c11 - x1 * c01) / det;
    b = (c00 * x1 - c01 * x0) / det;
  }
  // A degenerate fit, or handles that pass each other along the chord (a loop):
  // handles a third of the way along.
  const Vec chord = p3 - p0;
  const double length = norm(chord);
  if (a < 1e-6 * length || b < 1e-6 * length ||
      dot(t1 * a, chord) - dot(t2 * b, chord) > dot(chord, chord)) {
    a = b = length / 3;
  }
  return {p0, p0 + t1 * a, p3 + t2 * b, p3};
}

// The largest squared distance of the points between from the cubic, and where.
inline double worst(const std::vector<Vec>& d, size_t first, size_t last, const Cubic& c,
                    const std::vector<double>& u, size_t& at) {
  double max = 0;
  at = (first + last) / 2;
  for (size_t i = first + 1; i < last; i++) {
    const Vec e = c.at(u[i - first]) - d[i];
    if (dot(e, e) >= max) {
      max = dot(e, e);
      at = i;
    }
  }
  return max;
}

// Whether the cubic strays further than the tolerance from the line through
// d[first..last] anywhere, not only at the points: a curve can loop between them.
inline bool strays(const std::vector<Vec>& d, size_t first, size_t last, const Cubic& c,
                   double tolerance2) {
  const size_t samples = 4 * (last - first) + 4;
  for (size_t k = 1; k < samples; k++) {
    const Vec q = c.at(double(k) / double(samples));
    double nearest = INFINITY;
    for (size_t i = first; i < last && nearest >= tolerance2; i++) {
      const Vec s = d[i + 1] - d[i];
      const double len2 = dot(s, s);
      const double f = len2 > 0 ? std::clamp(dot(q - d[i], s) / len2, 0.0, 1.0) : 0.0;
      const Vec e = q - (d[i] + s * f);
      nearest = std::min(nearest, dot(e, e));
    }
    if (nearest >= tolerance2) return true;
  }
  return false;
}

inline void fit(const std::vector<Vec>& d, size_t first, size_t last, Vec t1, Vec t2,
                double tolerance2, std::vector<Cubic>& out) {
  if (last - first == 1) {
    // Handles a third of the way along, shortened if they would bulge past the
    // tolerance (the bulge is in proportion to them).
    const Vec chord = d[last] - d[first];
    const double length = norm(chord);
    Cubic c{d[first], d[first] + t1 * (length / 3), d[last] + t2 * (length / 3), d[last]};
    double bulge = 0;
    for (int k = 1; k < 32; k++) {
      const Vec e = c.at(k / 32.0) - d[first];
      bulge = std::max(bulge, length > 0 ? std::abs(e.x * chord.y - e.y * chord.x) / length : 0.0);
    }
    // (Nine tenths: the control points are rounded to whole map units.)
    const double scale =
        bulge * bulge > 0.81 * tolerance2 ? 0.9 * std::sqrt(tolerance2) / bulge : 1.0;
    c.p1 = d[first] + t1 * (scale * length / 3);
    c.p2 = d[last] + t2 * (scale * length / 3);
    out.push_back(c);
    return;
  }
  // Parameters by length along the points.
  std::vector<double> u(last - first + 1, 0);
  for (size_t i = first + 1; i <= last; i++) {
    u[i - first] = u[i - first - 1] + norm(d[i] - d[i - 1]);
  }
  for (double& v : u) v /= u.back();
  Cubic c = least_squares(d, first, last, u, t1, t2);
  size_t split;
  double error = worst(d, first, last, c, u, split);
  if (error < tolerance2 && !strays(d, first, last, c, tolerance2)) {
    out.push_back(c);
    return;
  }
  // Nearly: move the parameters to the nearest points of the curve (Newton).
  if (error < 4 * tolerance2) {
    for (int k = 0; k < 4; k++) {
      for (size_t i = first + 1; i < last; i++) {
        double& v = u[i - first];
        const Vec q = c.at(v) - d[i], q1 = c.d1(v), q2 = c.d2(v);
        const double den = dot(q1, q1) + dot(q, q2);
        if (den != 0) v = std::clamp(v - dot(q, q1) / den, 0.0, 1.0);
      }
      c = least_squares(d, first, last, u, t1, t2);
      error = worst(d, first, last, c, u, split);
      if (error < tolerance2 && !strays(d, first, last, c, tolerance2)) {
        out.push_back(c);
        return;
      }
    }
  }
  // Split at the worst point, smooth through it.
  const Vec centre = unit(d[split - 1] - d[split + 1]);
  fit(d, first, split, t1, centre, tolerance2, out);
  fit(d, split, last, centre * -1, t2, tolerance2, out);
}

}  // namespace curves

// `pts` (one part: an open line, or a closed one ending in its close point) as
// smooth curves within `tolerance` map units. Points with flags other than the
// close point's (dash points) stay nodes.
inline std::vector<MapPoint> to_curves(const std::vector<MapPoint>& pts, double tolerance) {
  using curves::Vec;
  const size_t n = pts.size();
  if (n < 3) return pts;
  const bool closed = (pts.back()[2] & 2) != 0;
  std::vector<Vec> d;
  d.reserve(n);
  for (const MapPoint& p : pts) d.push_back({double(p[0]), double(p[1])});
  std::vector<size_t> nodes = {0};
  for (size_t i = 1; i + 1 < n; i++) {
    if (pts[i][2] != 0) nodes.push_back(i);
  }
  nodes.push_back(n - 1);
  // Along the line through a node (backwards, as the curve arrives).
  const auto through = [&](size_t i) -> Vec {
    if (i == 0 || i == n - 1) {
      if (closed) return curves::unit(d[n - 2] - d[1]);
      return i == 0 ? curves::unit(d[0] - d[1]) : curves::unit(d[n - 2] - d[n - 1]);
    }
    return curves::unit(d[i - 1] - d[i + 1]);
  };
  std::vector<MapPoint> out = {{pts[0][0], pts[0][1], pts[0][2] | 1}};
  for (size_t k = 0; k + 1 < nodes.size(); k++) {
    const size_t a = nodes[k], b = nodes[k + 1];
    std::vector<curves::Cubic> cubics;
    curves::fit(d, a, b, through(a) * -1, through(b), tolerance * tolerance, cubics);
    for (size_t c = 0; c < cubics.size(); c++) {
      const auto round = [](Vec v) -> std::pair<long long, long long> {
        return {std::llround(v.x), std::llround(v.y)};
      };
      const auto [x1, y1] = round(cubics[c].p1);
      const auto [x2, y2] = round(cubics[c].p2);
      out.push_back({x1, y1, 0});
      out.push_back({x2, y2, 0});
      const bool end_of_line = k + 2 == nodes.size() && c + 1 == cubics.size();
      if (c + 1 == cubics.size()) {
        out.push_back({pts[b][0], pts[b][1], end_of_line ? pts[b][2] : pts[b][2] | 1});
      } else {
        const auto [x, y] = round(cubics[c].p3);
        out.push_back({x, y, 1});
      }
    }
  }
  return out;
}

inline bool symbol_accepts(int symbol_type, Feature::Kind kind) {
  switch (kind) {
    case Feature::Kind::Point:
      return symbol_type == SymbolType::Point;
    case Feature::Kind::Line:
      return symbol_type == SymbolType::Line || symbol_type == SymbolType::Combined;
    case Feature::Kind::Area:
      return symbol_type == SymbolType::Area || symbol_type == SymbolType::Combined;
  }
  return false;
}

// Whether `raster` can be shown as a template: georeferenced, 8-bit, 1-4 bands
// (grey, grey + alpha, RGB, RGBA). Mapper's GDAL templates don't display
// other data types (e.g. a Float64 DEM).
inline bool is_display_raster(const fs::path& raster) {
  ensure_gdal_initialized();
  GDALDataset* src = static_cast<GDALDataset*>(GDALOpen(raster.string().c_str(), GA_ReadOnly));
  if (src == nullptr) return false;
  bool ok = src->GetRasterCount() > 0 && src->GetRasterCount() <= 4;
  for (int b = 1; ok && b <= src->GetRasterCount(); b++) {
    ok = src->GetRasterBand(b)->GetRasterDataType() == GDT_Byte;
  }
  double gt[6];
  ok = ok && src->GetGeoTransform(gt) == CE_None;
  GDALClose(src);
  return ok;
}

// <templates> (in the map's <barrier>) and the matching <map_view> in its
// <view> (visibility of each template), for the rasters of `templates` that
// exist; returns their number. The GeoTIFFs are referenced in place as GDAL
// templates ("GdalTemplate"): Mapper reads them, and their georeferencing,
// through GDAL. (As plain image templates they need a Qt TIFF plugin that not
// every build has; Ubuntu's Mapper 0.9.5 shows them blank.) Paths are written
// absolute and relative to the .omap; Mapper tries the absolute path first and
// falls back to the relative one, so the folder can be moved.
inline size_t write_templates(pugi::xml_node barrier, const std::vector<OmapTemplate>& templates,
                              const fs::path& output, const std::string& proj4) {
  pugi::xml_node list = cleared(barrier.child("templates")), view = barrier.child("view");
  view.remove_child("map_view");  // any existing view state
  pugi::xml_node map_view = view.append_child("map_view");
  map_view.append_attribute("zoom") = 1;
  map_view.append_attribute("position_x") = 0;
  map_view.append_attribute("position_y") = 0;
  pugi::xml_node map = map_view.append_child("map");
  map.append_attribute("opacity") = 1;
  map.append_attribute("visible") = true;
  pugi::xml_node refs = map_view.append_child("templates");

  size_t count = 0;
  const fs::path omap_dir = fs::absolute(output).parent_path();
  for (const OmapTemplate& t : templates) {
    if (!fs::exists(t.path)) continue;
    if (!is_display_raster(t.path)) {
      std::cerr << "Warning: " << t.path << " is not a georeferenced 8-bit image; not added as an "
                << "OMAP template" << std::endl;
      continue;
    }
    const fs::path abs = fs::absolute(t.path).lexically_normal();
    pugi::xml_node e = list.append_child("template");
    e.append_attribute("type") = "GdalTemplate";
    e.append_attribute("open") = true;
    e.append_attribute("name") = abs.filename().string().c_str();
    e.append_attribute("path") = abs.generic_string().c_str();
    e.append_attribute("relpath") = fs::relative(abs, omap_dir).generic_string().c_str();
    e.append_attribute("georef") = true;
    pugi::xml_node crs = e.append_child("crs_spec");
    crs.append_attribute("language") = "PROJ.4";
    crs.text() = proj4.c_str();
    pugi::xml_node ref = refs.append_child("ref");
    ref.append_attribute("template") = count;
    ref.append_attribute("visible") = t.visible;
    ref.append_attribute("opacity") = 1;
    count++;
  }
  list.append_attribute("count") = count;
  list.append_attribute("first_front_template") = count;  // all behind the map
  pugi::xml_node defaults = list.append_child("defaults");
  defaults.append_attribute("use_meters_per_pixel") = true;
  defaults.append_attribute("meters_per_pixel") = 0;
  defaults.append_attribute("dpi") = 0;
  defaults.append_attribute("scale") = 0;
  refs.append_attribute("count") = count;
  return count;
}

// Enlarge a symbol, and the symbols it is made of, by `k`: every length (0.001
// mm on paper) times k and minimum areas times k^2, as in a photographic
// enlargement (ISOM 2.9.1, ISSprOM 3.1). Counts and ratios, such as a line's
// minimum number of tags or text's character spacing, stay as they are.
inline void enlarge(pugi::xml_node e, double k) {
  static const std::map<std::string, std::vector<const char*>, std::less<>> LENGTHS = {
      {"line_symbol",
       {"line_width", "minimum_length", "start_offset", "end_offset", "segment_length",
        "end_length", "dash_length", "break_length", "in_group_break_length", "mid_symbol_distance",
        "pointed_cap_length"}},
      {"border", {"width", "shift", "dash_length", "break_length"}},
      {"pattern",
       {"line_spacing", "line_offset", "offset_along_line", "line_width", "point_distance"}},
      {"point_symbol", {"inner_radius", "outer_width"}},
      {"font", {"size"}},
      {"text", {"paragraph_spacing"}},
      {"framing", {"line_half_width", "shadow_x_offset", "shadow_y_offset"}},
      {"line_below", {"width", "distance"}},
      {"coord", {"x", "y"}},  // a point written as an element; as text, see "coords"
  };
  const auto times = [](pugi::xml_attribute a, double f) {
    if (a) a = std::llround(static_cast<double>(a.as_llong()) * f);
  };
  const std::string_view name = e.name();
  if (const auto it = LENGTHS.find(name); it != LENGTHS.end()) {
    for (const char* a : it->second) times(e.attribute(a), k);
  }
  if (name == "area_symbol") times(e.attribute("min_area"), k * k);
  if (name == "coords" && *e.child_value()) {
    std::vector<MapPoint> points = parse_coords(e.child_value());
    for (MapPoint& p : points) {
      p[0] = std::llround(static_cast<double>(p[0]) * k);
      p[1] = std::llround(static_cast<double>(p[1]) * k);
    }
    e.text() = format_coords(points).c_str();
  }
  for (pugi::xml_node c : e.children()) enlarge(c, k);
}

}  // namespace detail

// Symbol code -> (id, type) for every symbol of a Mapper map (its <map>
// element); the parts of point symbols, nested inside them, are not included.
inline std::map<std::string, SymbolInfo> parse_symbols(pugi::xml_node map) {
  std::map<std::string, SymbolInfo> out;
  for (pugi::xml_node s : map.child("barrier").child("symbols").children("symbol")) {
    const pugi::xml_attribute id = s.attribute("id"), type = s.attribute("type");
    const std::string code = s.attribute("code").as_string();
    if (!id || !type || code.empty()) continue;
    out.try_emplace(code, SymbolInfo{id.as_int(), type.as_int()});
  }
  return out;
}

// Write `output` (.omap), a map at 1:`scale` of every feature of `sources` (GPKG
// files) whose layer carries an ISOM code, on the bundled symbol set for `spec`.
// Missing sources are ignored. `templates` that exist are added as georeferenced
// background images.
inline OmapExportStats write_omap(const std::vector<fs::path>& sources, const fs::path& output,
                                  MapSpec spec, double scale, ProgressTracker&& progress_tracker,
                                  const std::vector<OmapTemplate>& templates = {}) {
  START_TRACKER("writing OMAP " + output.filename().string());
  OmapExportStats stats;

  const fs::path symbol_set = symbol_set_for(spec);
  if (!fs::exists(symbol_set)) {
    std::cerr << "Warning: symbol set " << symbol_set << " not found; skipping "
              << output.filename() << std::endl;
    return stats;
  }
  pugi::xml_document doc;
  const pugi::xml_parse_result parsed = doc.load_file(symbol_set.c_str());
  const pugi::xml_node map = doc.child("map"), barrier = map.child("barrier");
  if (!parsed || !map.child("notes") || !map.child("georeferencing") || !barrier.child("symbols") ||
      !barrier.child("parts") || !barrier.child("templates") || !barrier.child("view")) {
    std::cerr << "Warning: " << symbol_set << " is not an uncompressed Mapper symbol set; skipping "
              << output.filename() << std::endl;
    return stats;
  }
  const std::map<std::string, SymbolInfo> symbols = parse_symbols(map);

  // Maps at larger scales than the set's enlarge every symbol in proportion
  // (1:10 000 ISOM: 150%), except the registration marks, which are for the
  // printer (as in Mapper's own sets).
  const double set_scale = map.child("georeferencing").attribute("scale").as_double();
  if (scale < set_scale) {
    for (pugi::xml_node s : barrier.child("symbols").children("symbol")) {
      if (std::string_view(s.attribute("code").as_string()) != "602") {
        detail::enlarge(s, set_scale / scale);
      }
    }
  }
  // As drawn, enlarged or not.
  const double form_line_dash = barrier.child("symbols")
                                    .find_child_by_attribute("symbol", "code", "103")
                                    .child("line_symbol")
                                    .attribute("dash_length")
                                    .as_double();
  detail::Georef georef;
  georef.scale = scale;

  // Read every feature, transformed into the CRS of the first layer that has one.
  ensure_gdal_initialized();
  std::optional<OGRSpatialReference> map_srs;
  std::vector<detail::Feature> features;
  for (size_t si = 0; si < sources.size(); si++) {
    const fs::path& src = sources[si];
    if (!fs::exists(src)) continue;
    GDALDataset* ds = static_cast<GDALDataset*>(
        GDALOpenEx(src.string().c_str(), GDAL_OF_VECTOR, nullptr, nullptr, nullptr));
    if (ds == nullptr) {
      std::cerr << "Warning: cannot open " << src << " for OMAP export" << std::endl;
      continue;
    }
    for (int li = 0; li < ds->GetLayerCount(); li++) {
      OGRLayer* layer = ds->GetLayer(li);
      const std::string name = layer->GetName();
      const std::optional<std::string> code = symbol_code_for_layer(name, spec);
      if (!code) {
        stats.skipped_unknown_layer += static_cast<size_t>(layer->GetFeatureCount());
        continue;
      }
      std::unique_ptr<OGRCoordinateTransformation> transform;
      if (const OGRSpatialReference* layer_srs = layer->GetSpatialRef()) {
        if (!map_srs) {
          map_srs.emplace(*layer_srs);
          map_srs->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        } else if (!layer_srs->IsSame(&*map_srs)) {
          OGRSpatialReference from(*layer_srs);
          from.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
          transform.reset(OGRCreateCoordinateTransformation(&from, &*map_srs));
          if (!transform) {
            std::cerr << "Warning: cannot reproject layer " << name << " of " << src
                      << " for OMAP export; skipped" << std::endl;
            continue;
          }
        }
      }
      layer->ResetReading();
      OGRFeature* f;
      while ((f = layer->GetNextFeature()) != nullptr) {
        OGRGeometry* geom = f->GetGeometryRef();
        if (geom != nullptr && transform) geom->transform(transform.get());
        const size_t first = features.size();
        detail::collect_geometry(geom, *code, features);
        const int azimuth = f->GetFieldIndex("azimuth");
        if (azimuth >= 0 && f->IsFieldSetAndNotNull(azimuth)) {
          for (size_t k = first; k < features.size(); k++) {
            features[k].azimuth = f->GetFieldAsDouble(azimuth);
          }
        }
        OGRFeature::DestroyFeature(f);
      }
    }
    GDALClose(ds);
    progress_tracker.set_proportion(0.5 * static_cast<double>(si + 1) / sources.size());
  }

  if (!map_srs) {
    std::cerr << "Warning: no georeferenced ISOM layers found; skipping " << output.filename()
              << std::endl;
    return stats;
  }

  // Reference point: centre of the data, to the metre.
  double minx = INFINITY, miny = INFINITY, maxx = -INFINITY, maxy = -INFINITY;
  for (const auto& feat : features) {
    for (const auto& part : feat.parts) {
      for (const auto& p : part) {
        minx = std::min(minx, p.x());
        maxx = std::max(maxx, p.x());
        miny = std::min(miny, p.y());
        maxy = std::max(maxy, p.y());
      }
    }
  }
  if (features.empty()) minx = maxx = miny = maxy = 0;
  georef.e0 = std::round((minx + maxx) / 2);
  georef.n0 = std::round((miny + maxy) / 2);
  // Magnetic north as of today.
  const fs::path cof = AssetRetriever::get_asset(fs::path("wmm") / "WMM.COF");
  const std::optional<wmm::Model> model = wmm::read_model(cof);
  if (!model) {
    std::cerr << "Warning: no World Magnetic Model at " << cof << "; skipping " << output.filename()
              << std::endl;
    return stats;
  }
  const std::chrono::year_month_day today{
      std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};
  const double year = wmm::decimal_year(today);
  if (year < model->epoch || year >= model->epoch + 5) {
    std::cerr << "Warning: " << model->name << " is valid from " << model->epoch << " to "
              << model->epoch + 5 << "; the declination of " << output.filename()
              << " is extrapolated" << std::endl;
  }
  if (auto err = detail::compute_georef(*map_srs, georef, *model, year)) {
    std::cerr << "Warning: " << *err << "; skipping " << output.filename() << std::endl;
    return stats;
  }

  pugi::xml_node parts = detail::cleared(barrier.child("parts"));
  parts.append_attribute("count") = 1;
  parts.append_attribute("current") = 0;
  pugi::xml_node part = parts.append_child("part");
  part.append_attribute("name") = "Blaze";
  pugi::xml_node objects = part.append_child("objects");
  for (const auto& feat : features) {
    const auto sym = symbols.find(feat.code);
    if (sym == symbols.end()) {
      stats.skipped_missing_symbol++;
      continue;
    }
    if (!detail::symbol_accepts(sym->second.type, feat.kind)) {
      stats.skipped_wrong_geometry++;
      continue;
    }
    std::vector<detail::MapPoint> coords;
    if (feat.kind == detail::Feature::Kind::Point) {
      const auto [x, y] = georef.to_map(feat.parts[0][0].x(), feat.parts[0][0].y());
      coords.push_back({x, y, 0});
    } else if (feat.kind == detail::Feature::Kind::Line) {
      const auto& pts = feat.parts[0];
      detail::add_part(coords, pts, pts.size() > 3 && pts.front() == pts.back(), georef);
      if (feat.code == "103") detail::mark_reentrants(coords, form_line_dash);
      if (feat.code == "101" || feat.code == "102" || feat.code == "103") {
        coords = detail::to_curves(coords, CURVE_TOLERANCE);
      }
    } else {
      for (const auto& ring : feat.parts) {
        // No exterior left after rounding: drop the whole area.
        if (!detail::add_part(coords, ring, true, georef) && coords.empty()) break;
      }
    }
    if (coords.empty()) continue;  // too small to draw
    const bool point = feat.kind == detail::Feature::Kind::Point;
    pugi::xml_node object = objects.append_child("object");
    object.append_attribute("type") = point ? 0 : 1;
    object.append_attribute("symbol") = sym->second.id;
    if (point) {
      // Counter-clockwise on the paper, radians; the symbols point up unrotated.
      const double r = std::remainder(georef.grivation_deg - feat.azimuth, 360.0);
      object.append_attribute("rotation") = r * std::numbers::pi / 180;
    }
    pugi::xml_node c = object.append_child("coords");
    c.append_attribute("count") = coords.size();
    c.text() = detail::format_coords(coords).c_str();
    if (!point) {
      pugi::xml_node pattern = object.append_child("pattern");
      pattern.append_attribute("rotation") = 0;
      pugi::xml_node origin = pattern.append_child("coord");
      origin.append_attribute("x") = 0;
      origin.append_attribute("y") = 0;
    }
    stats.objects++;
  }
  objects.append_attribute("count") = stats.objects;
  progress_tracker.set_proportion(0.9);

  georef.write_to(detail::cleared(map.child("georeferencing")));
  std::ostringstream declination;
  declination << std::fixed << std::setprecision(2) << std::abs(georef.declination_deg)
              << " degrees " << (georef.declination_deg < 0 ? 'W' : 'E') << " on "
              << static_cast<int>(today.year()) << '-' << std::setw(2) << std::setfill('0')
              << static_cast<unsigned>(today.month()) << '-' << std::setw(2)
              << static_cast<unsigned>(today.day());
  detail::cleared(map.child("notes")).text() =
      ("Draft generated by Blaze from LiDAR (https://trailblaze-software.github.io/Blaze). Map up "
       "is magnetic north: declination " +
       declination.str() + " (World Magnetic Model " + model->name + "). Field check before use.")
          .c_str();
  stats.templates = detail::write_templates(barrier, templates, output, georef.proj4);

  if (!doc.save_file(output.c_str(), "", pugi::format_indent)) {
    std::cerr << "Warning: cannot write " << output << std::endl;
    return stats;
  }

  progress_tracker.text_update(
      to_string("Wrote ", stats.objects, " objects to ", output.filename().string()));
  if (stats.skipped_missing_symbol + stats.skipped_wrong_geometry > 0) {
    std::cerr << "OMAP " << output.filename() << ": skipped " << stats.skipped_missing_symbol
              << " features with no matching symbol and " << stats.skipped_wrong_geometry
              << " with the wrong geometry type for their symbol" << std::endl;
  }
  return stats;
}

}  // namespace omap
