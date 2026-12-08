#pragma once

// OpenOrienteering Mapper (.omap) export.
//
// The output is built on a Mapper symbol set file (the ISOM 2017-2 and ISSprOM
// 2019-2 sets in assets/omapper, built from OpenOrienteering Mapper's, GPL-3.0):
// its colours and symbols are kept as-is, its georeferencing is replaced with
// the data's CRS (map up magnetic north, by the World Magnetic Model), and its
// example objects are replaced with ours.
//
// Features are read from GPKG layers whose names start with an ISOM code, the
// same convention the CRT files use ("101_Contour" -> 101, "405_Forest" -> 405).
// The "streams" layer maps to 304 (ISSprOM: 305), as in write_to_crt().

#include <cpl_error.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "assert/assert.hpp"
#include "io/gdal_init.hpp"
#include "io/wmm.hpp"
#include "isom/map_spec.hpp"
#include "printing/to_string.hpp"
#include "utilities/coordinate.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"
#include "utilities/resources.hpp"

namespace omap {

// The bundled symbol set (assets/omapper, built by scripts/omapper) for a map
// specification and scale. ISOM enlargements (1:10 000, 1:7 500, 1:5 000) use
// the 1:10 000 set, other ISOM scales 1:15 000; ISSprOM uses its 1:4 000 set.
// Returns an empty path if the asset directory cannot be found, so a missing
// asset only skips the export (write_omap warns) instead of aborting the run.
inline fs::path symbol_set_for(MapSpec spec, double scale) {
  const char* name = spec == MapSpec::ISSprOM ? "ISSprOM 2019-2_4000.omap"
                     : scale < 15000          ? "ISOM 2017-2_10000.omap"
                                              : "ISOM 2017-2_15000.omap";
  try {
    return AssetRetriever::get_asset(fs::path("omapper") / name);
  } catch (const std::exception& e) {
    std::cerr << "Warning: " << e.what() << std::endl;
    return {};
  }
}

// Mapper symbol types (symbol.h): which geometries each one can carry.
enum SymbolType : int { Point = 1, Line = 2, Area = 4, Text = 8, Combined = 16 };

struct SymbolInfo {
  int id;
  int type;
};

struct OmapExportStats {
  size_t objects = 0;
  size_t skipped_unknown_layer = 0;   // features in layers with no ISOM code
  size_t skipped_missing_symbol = 0;  // ISOM code not in the symbol set
  size_t skipped_wrong_geometry = 0;  // e.g. a line on an area symbol
  size_t skipped_degenerate = 0;      // too few points after rounding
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

// "405_Forest" -> "405", "101_Contour" -> "101", "301.1_Lake" -> "301.1".
// "streams" -> 304 Crossable watercourse in ISOM; ISSprOM has no 304, so its
// 305 Small crossable watercourse. Anything else -> nullopt.
inline std::optional<std::string> isom_code_for_layer(const std::string& layer,
                                                      MapSpec spec = MapSpec::ISOM) {
  if (layer == "streams") return spec == MapSpec::ISSprOM ? "305" : "304";
  size_t i = 0;
  while (i < layer.size() && std::isdigit(static_cast<unsigned char>(layer[i]))) i++;
  if (i != 3) return std::nullopt;
  if (i < layer.size() && layer[i] == '.') {
    size_t j = i + 1;
    while (j < layer.size() && std::isdigit(static_cast<unsigned char>(layer[j]))) j++;
    if (j > i + 1) i = j;
  }
  if (i != layer.size() && layer[i] != '_') return std::nullopt;
  return layer.substr(0, i);
}

namespace detail {

inline std::optional<std::string> xml_attr(const std::string& tag, const std::string& name) {
  const std::string key = " " + name + "=\"";
  const size_t pos = tag.find(key);
  if (pos == std::string::npos) return std::nullopt;
  const size_t start = pos + key.size();
  const size_t end = tag.find('"', start);
  if (end == std::string::npos) return std::nullopt;
  return tag.substr(start, end - start);
}

inline std::string xml_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      default:
        out += c;
    }
  }
  return out;
}

// Replace the first <name ...>...</name> or <name .../> element in `xml`.
inline bool replace_element(std::string& xml, const std::string& name,
                            const std::string& replacement) {
  const size_t start = xml.find("<" + name);
  if (start == std::string::npos) return false;
  const size_t tag_end = xml.find('>', start);
  if (tag_end == std::string::npos) return false;
  size_t end;
  if (xml[tag_end - 1] == '/') {
    end = tag_end + 1;
  } else {
    const std::string close = "</" + name + ">";
    const size_t close_pos = xml.find(close, tag_end);
    if (close_pos == std::string::npos) return false;
    end = close_pos + close.size();
  }
  xml.replace(start, end - start, replacement);
  return true;
}

struct Feature {
  std::string code;
  enum class Kind { Point, Line, Area } kind;
  std::vector<std::vector<Coordinate2D<double>>> parts;  // area: exterior then holes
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

  std::string to_xml() const {
    std::ostringstream ss;
    ss.precision(10);
    ss << "<georeferencing scale=\"" << static_cast<long long>(std::llround(scale))
       << "\" grid_scale_factor=\"" << grid_scale_factor << "\" auxiliary_scale_factor=\"1\"";
    if (declination_deg != 0.0) ss << " declination=\"" << declination_deg << "\"";
    if (grivation_deg != 0.0) ss << " grivation=\"" << grivation_deg << "\"";
    ss << "><projected_crs id=\"PROJ.4\"><spec language=\"PROJ.4\">" << xml_escape(proj4)
       << "</spec><ref_point x=\"" << static_cast<long long>(std::llround(e0)) << "\" y=\""
       << static_cast<long long>(std::llround(n0)) << "\"/></projected_crs>"
       << "<geographic_crs id=\"Geographic coordinates\"><spec language=\"PROJ.4\">"
          "+proj=latlong +datum=WGS84</spec><ref_point_deg lat=\""
       << lat0 << "\" lon=\"" << lon0 << "\"/></geographic_crs></georeferencing>";
    return ss.str();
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

// Coordinates of one path part in Mapper's compact format; `closed` repeats
// the first point and flags the last one as close point + end of part (18).
// Returns the number of coordinates written (0 if degenerate).
inline size_t write_part(std::ostringstream& ss, const std::vector<Coordinate2D<double>>& pts,
                         bool closed, const Georef& g) {
  std::vector<std::pair<long long, long long>> m;
  m.reserve(pts.size() + 1);
  for (const auto& p : pts) {
    auto c = g.to_map(p.x(), p.y());
    if (m.empty() || m.back() != c) m.push_back(c);
  }
  if (closed) {
    if (m.size() > 1 && m.back() == m.front()) m.pop_back();
    if (m.size() < 3) return 0;
    m.push_back(m.front());
  } else if (m.size() < 2) {
    return 0;
  }
  for (size_t i = 0; i < m.size(); i++) {
    ss << m[i].first << ' ' << m[i].second;
    if (i + 1 == m.size() && closed) ss << " 18";
    ss << ';';
  }
  return m.size();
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

// <templates> (in the map file) and the matching <map_view> (visibility of
// each template), for the rasters of `templates` that exist. The GeoTIFFs are
// referenced in place as GDAL templates ("GdalTemplate"): Mapper reads them,
// and their georeferencing, through GDAL. (As plain image templates they need a
// Qt TIFF plugin that not every build has; Ubuntu's Mapper 0.9.5 shows them
// blank.) Paths are written absolute and relative to the .omap; Mapper tries
// the absolute path first and falls back to the relative one, so the folder
// can be moved.
inline std::pair<std::string, std::string> templates_xml(const std::vector<OmapTemplate>& templates,
                                                         const fs::path& output,
                                                         const std::string& proj4, size_t& count) {
  std::ostringstream tpl, refs;
  count = 0;
  const fs::path omap_dir = fs::absolute(output).parent_path();
  for (const OmapTemplate& t : templates) {
    if (!fs::exists(t.path)) continue;
    if (!is_display_raster(t.path)) {
      std::cerr << "Warning: " << t.path << " is not a georeferenced 8-bit image; not added as an "
                << "OMAP template" << std::endl;
      continue;
    }
    const fs::path abs = fs::absolute(t.path).lexically_normal();
    const std::string rel = fs::relative(abs, omap_dir).generic_string();
    tpl << "<template type=\"GdalTemplate\" open=\"true\" name=\""
        << xml_escape(abs.filename().string()) << "\" path=\"" << xml_escape(abs.generic_string())
        << "\" relpath=\"" << xml_escape(rel) << "\" georef=\"true\"><crs_spec language=\"PROJ.4\">"
        << xml_escape(proj4) << "</crs_spec></template>\n";
    refs << "<ref template=\"" << count << "\" visible=\"" << (t.visible ? "true" : "false")
         << "\" opacity=\"1\"/>";
    count++;
  }
  // All templates go behind the map: first_front_template = count.
  const std::string templates_el =
      "<templates count=\"" + std::to_string(count) + "\" first_front_template=\"" +
      std::to_string(count) + "\">\n" + tpl.str() +
      "<defaults use_meters_per_pixel=\"true\" meters_per_pixel=\"0\" dpi=\"0\" scale=\"0\"/>\n"
      "</templates>";
  const std::string map_view =
      "<map_view zoom=\"1\" position_x=\"0\" position_y=\"0\"><map opacity=\"1\" "
      "visible=\"true\"/><templates count=\"" +
      std::to_string(count) + "\">" + refs.str() + "</templates></map_view>";
  return {templates_el, map_view};
}

}  // namespace detail

// Symbol code -> (id, type) for every top-level symbol in a Mapper file.
// Point symbols contain nested <symbol> elements without an id; those are skipped.
inline std::map<std::string, SymbolInfo> parse_symbols(const std::string& xml) {
  std::map<std::string, SymbolInfo> out;
  size_t pos = 0;
  while ((pos = xml.find("<symbol ", pos)) != std::string::npos) {
    const size_t end = xml.find('>', pos);
    if (end == std::string::npos) break;
    const std::string tag = xml.substr(pos, end - pos);
    pos = end;
    const auto id = detail::xml_attr(tag, "id");
    const auto code = detail::xml_attr(tag, "code");
    const auto type = detail::xml_attr(tag, "type");
    if (!id || !code || !type || code->empty()) continue;
    out.try_emplace(*code, SymbolInfo{std::stoi(*id), std::stoi(*type)});
  }
  return out;
}

// Write `output` (.omap) with every feature of `sources` (GPKG files) whose
// layer carries an ISOM code, on the symbols of `symbol_set` (a Mapper
// .omap/.xmap file in uncompressed XML) for `spec`. Missing sources are ignored.
// `templates` that exist are added as georeferenced background images.
inline OmapExportStats write_omap(const std::vector<fs::path>& sources, const fs::path& output,
                                  const fs::path& symbol_set, MapSpec spec,
                                  ProgressTracker&& progress_tracker,
                                  const std::vector<OmapTemplate>& templates = {}) {
  START_TRACKER("writing OMAP " + output.filename().string());
  OmapExportStats stats;

  std::string xml;
  {
    std::ifstream in(symbol_set, std::ios::binary);
    if (!in) {
      std::cerr << "Warning: symbol set " << symbol_set << " not found; skipping "
                << output.filename() << std::endl;
      return stats;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    xml = buf.str();
  }
  if (xml.find("<symbols") == std::string::npos || xml.find("<parts") == std::string::npos) {
    std::cerr << "Warning: " << symbol_set << " is not an uncompressed Mapper symbol set; skipping "
              << output.filename() << std::endl;
    return stats;
  }
  const std::map<std::string, SymbolInfo> symbols = parse_symbols(xml);

  detail::Georef georef;
  if (const size_t g = xml.find("<georeferencing"); g != std::string::npos) {
    const size_t e = xml.find('>', g);
    if (auto s = detail::xml_attr(xml.substr(g, e - g), "scale")) georef.scale = std::stod(*s);
  }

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
      const std::optional<std::string> code = isom_code_for_layer(name, spec);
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
        }
      }
      layer->ResetReading();
      OGRFeature* f;
      while ((f = layer->GetNextFeature()) != nullptr) {
        OGRGeometry* geom = f->GetGeometryRef();
        if (geom != nullptr && transform) geom->transform(transform.get());
        detail::collect_geometry(geom, *code, features);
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

  std::ostringstream objects;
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
    std::ostringstream coords;
    size_t n = 0;
    if (feat.kind == detail::Feature::Kind::Point) {
      const auto [x, y] = georef.to_map(feat.parts[0][0].x(), feat.parts[0][0].y());
      coords << x << ' ' << y << ';';
      n = 1;
    } else if (feat.kind == detail::Feature::Kind::Line) {
      const auto& pts = feat.parts[0];
      const bool closed = pts.size() > 3 && pts.front() == pts.back();
      n = detail::write_part(coords, pts, closed, georef);
    } else {
      for (size_t r = 0; r < feat.parts.size(); r++) {
        const size_t written = detail::write_part(coords, feat.parts[r], true, georef);
        if (r == 0 && written == 0) break;  // no exterior: drop the whole area
        n += written;
      }
    }
    if (n == 0) {
      stats.skipped_degenerate++;
      continue;
    }
    if (feat.kind == detail::Feature::Kind::Point) {
      objects << "<object type=\"0\" symbol=\"" << sym->second.id << "\" rotation=\"0\">"
              << "<coords count=\"1\">" << coords.str() << "</coords></object>\n";
    } else {
      objects << "<object type=\"1\" symbol=\"" << sym->second.id << "\"><coords count=\"" << n
              << "\">" << coords.str()
              << "</coords><pattern rotation=\"0\"><coord x=\"0\" y=\"0\"/></pattern></object>\n";
    }
    stats.objects++;
  }
  progress_tracker.set_proportion(0.9);

  const std::string parts =
      "<parts count=\"1\" current=\"0\">\n<part name=\"Blaze\"><objects count=\"" +
      std::to_string(stats.objects) + "\">\n" + objects.str() + "</objects></part>\n</parts>";
  std::ostringstream declination;
  declination << std::fixed << std::setprecision(2) << std::abs(georef.declination_deg)
              << " degrees " << (georef.declination_deg < 0 ? 'W' : 'E') << " on "
              << static_cast<int>(today.year()) << '-' << std::setw(2) << std::setfill('0')
              << static_cast<unsigned>(today.month()) << '-' << std::setw(2)
              << static_cast<unsigned>(today.day());
  const std::string notes = "<notes>" +
                            detail::xml_escape(
                                "Draft generated by Blaze from LiDAR "
                                "(https://trailblaze-software.github.io/Blaze). Map up is magnetic "
                                "north: declination " +
                                declination.str() + " (World Magnetic Model " + model->name +
                                "). Field check before use.") +
                            "</notes>";
  Assert(detail::replace_element(xml, "parts", parts), "symbol set has no <parts>");
  Assert(detail::replace_element(xml, "georeferencing", georef.to_xml()),
         "symbol set has no <georeferencing>");
  if (!detail::replace_element(xml, "notes", notes)) {
    const size_t map_tag_end = xml.find('>', xml.find("<map"));
    xml.insert(map_tag_end + 1, "\n" + notes);
  }

  const auto [templates_el, map_view] =
      detail::templates_xml(templates, output, georef.proj4, stats.templates);
  if (!detail::replace_element(xml, "templates", templates_el)) {
    const size_t parts_end = xml.find("</parts>") + std::string("</parts>").size();
    xml.insert(parts_end, "\n" + templates_el);
  }
  detail::replace_element(xml, "map_view", "");  // drop any existing view state
  if (const size_t view_end = xml.find("</view>"); view_end != std::string::npos) {
    xml.insert(view_end, map_view + "\n");
  } else {
    const size_t barrier_end = xml.rfind("</barrier>");
    Assert(barrier_end != std::string::npos, "symbol set has no <view> or </barrier>");
    xml.insert(barrier_end, "<view>" + map_view + "</view>\n");
  }

  std::ofstream out(output, std::ios::binary);
  if (!out) {
    std::cerr << "Warning: cannot write " << output << std::endl;
    return stats;
  }
  out << xml;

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
