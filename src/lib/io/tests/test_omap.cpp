#include <gtest/gtest.h>
#include <ogr_spatialref.h>

#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <pugixml.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "io/gpkg.hpp"
#include "io/omap.hpp"
#include "io/wmm.hpp"
#include "polyline/polyline.hpp"
#include "testing/output_dir.hpp"
#include "utilities/coordinate.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"
#include "utilities/resources.hpp"

namespace {

std::string utm55s_wkt() {
  OGRSpatialReference srs;
  EXPECT_EQ(srs.importFromEPSG(32755), OGRERR_NONE);
  char* wkt = nullptr;
  srs.exportToWkt(&wkt);
  std::string out(wkt);
  CPLFree(wkt);
  return out;
}

// The <map> element of a Mapper file, parsed into `doc`.
pugi::xml_node load_map(pugi::xml_document& doc, const fs::path& p) {
  EXPECT_TRUE(doc.load_file(p.c_str())) << p;
  return doc.child("map");
}

pugi::xml_node objects_of(pugi::xml_node map) {
  return map.child("barrier").child("parts").child("part").child("objects");
}

template <typename Range>
std::vector<pugi::xml_node> nodes(const Range& range) {
  return {range.begin(), range.end()};
}

// The points of a <coords> element: x, y and flags (0 if none).
std::vector<std::array<long long, 3>> coords_of(pugi::xml_node coords) {
  std::vector<std::array<long long, 3>> out;
  std::istringstream items(coords.child_value());
  std::string item;
  while (std::getline(items, item, ';')) {
    std::istringstream fields(item);
    std::array<long long, 3> p{0, 0, 0};
    if (fields >> p[0] >> p[1]) {
      fields >> p[2];
      out.push_back(p);
    }
  }
  return out;
}

pugi::xml_node symbol_of(pugi::xml_node map, const char* code) {
  return map.child("barrier").child("symbols").find_child_by_attribute("symbol", "code", code);
}

// The first `attr` of a <tag> in symbol `code`.
long long symbol_value(pugi::xml_node map, const char* code, const char* tag, const char* attr) {
  const pugi::xml_node e = symbol_of(map, code).find_node(
      [&](pugi::xml_node n) { return std::string_view(n.name()) == tag && n.attribute(attr); });
  EXPECT_TRUE(e) << code << " " << tag << " " << attr;
  return e.attribute(attr).as_llong();
}

// Every point of the shapes symbol `code` is drawn with, whether written as
// text (.omap) or as <coord> elements (.xmap).
std::vector<std::array<long long, 3>> points_of(pugi::xml_node map, const char* code) {
  std::vector<std::array<long long, 3>> out;
  for (const pugi::xpath_node c : symbol_of(map, code).select_nodes(".//coords")) {
    const auto points = coords_of(c.node());
    out.insert(out.end(), points.begin(), points.end());
    for (const pugi::xml_node p : c.node().children("coord")) {
      out.push_back({p.attribute("x").as_llong(), p.attribute("y").as_llong(),
                     p.attribute("flags").as_llong()});
    }
  }
  return out;
}

// A small north-up raster at 0.5 m with its top-left corner at (700000, 6000100).
void write_test_tif(const fs::path& path, GDALDataType type, int bands) {
  GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  GDALDataset* ds = driver->Create(path.string().c_str(), 8, 6, bands, type, nullptr);
  ASSERT_NE(ds, nullptr);
  double gt[6] = {700000, 0.5, 0, 6000100, 0, -0.5};
  ds->SetGeoTransform(gt);
  ds->SetProjection(utm55s_wkt().c_str());
  for (int b = 1; b <= bands; b++) ds->GetRasterBand(b)->Fill(100);
  GDALClose(ds);
}

}  // namespace

TEST(Omap, IsomCodeForLayer) {
  EXPECT_EQ(omap::isom_code_for_layer("101_Contour"), "101");
  EXPECT_EQ(omap::isom_code_for_layer("405_Forest"), "405");
  EXPECT_EQ(omap::isom_code_for_layer("301.1_Lake"), "301.1");
  EXPECT_EQ(omap::isom_code_for_layer("410"), "410");
  EXPECT_EQ(omap::isom_code_for_layer("streams"), "304");
  EXPECT_EQ(omap::isom_code_for_layer("streams", MapSpec::ISSprOM), "305");  // ISSprOM has no 304
  EXPECT_EQ(omap::isom_code_for_layer("405_Forest", MapSpec::ISSprOM), "405");
  EXPECT_EQ(omap::isom_code_for_layer("Contour"), std::nullopt);
  EXPECT_EQ(omap::isom_code_for_layer("1010_Thing"), std::nullopt);
  EXPECT_EQ(omap::isom_code_for_layer("405Forest"), std::nullopt);
}

TEST(Omap, ParsesSymbolSet) {
  pugi::xml_document doc;
  const auto symbols = omap::parse_symbols(load_map(doc, omap::symbol_set_for(MapSpec::ISOM)));
  ASSERT_TRUE(symbols.count("101"));
  ASSERT_TRUE(symbols.count("405"));
  ASSERT_TRUE(symbols.count("304"));
  EXPECT_EQ(symbols.at("101").type, omap::SymbolType::Line);
  EXPECT_EQ(symbols.at("405").type, omap::SymbolType::Area);
  // Nested element symbols of point symbols have no id and must not shadow anything.
  for (const auto& [code, info] : symbols) EXPECT_GE(info.id, 0) << code;
}

TEST(Omap, WritesGeoreferencedMap) {
  const fs::path gpkg = blaze::test::unique_test_output_path("omap_src", ".gpkg");
  const fs::path out = blaze::test::unique_test_output_path("omap_out", ".omap");
  const double E = 700000, N = 6000000;
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "Contour");
    // Closed contour loop, open contour, a forest area with a hole, and an
    // unknown layer that must be ignored.
    writer.write_polyline(Polyline{
        "101_Contour", "", {{E, N}, {E + 100, N}, {E + 100, N + 100}, {E, N + 100}, {E, N}}});
    writer.write_polyline(Polyline{"102_Index_Contour", "", {{E - 50, N - 50}, {E + 150, N - 50}}});
    writer.write_polygon(
        "405_Forest", "405", {{E, N}, {E + 200, N}, {E + 200, N + 200}, {E, N + 200}, {E, N}},
        {{{E + 50, N + 50}, {E + 50, N + 60}, {E + 60, N + 60}, {E + 50, N + 50}}});
    writer.write_polyline(Polyline{"something_else", "", {{E, N}, {E + 1, N + 1}}});
    // A line on an area symbol: wrong geometry type, skipped.
    writer.write_polyline(Polyline{"410_Fight", "", {{E, N}, {E + 30, N + 30}}});
  }

  const omap::OmapExportStats stats = omap::write_omap(
      {gpkg, gpkg.parent_path() / "missing.gpkg"}, out, MapSpec::ISOM, 15000, ProgressTracker());
  EXPECT_EQ(stats.objects, 3u);
  EXPECT_EQ(stats.skipped_wrong_geometry, 1u);
  EXPECT_EQ(stats.skipped_unknown_layer, 1u);

  pugi::xml_document doc;
  const pugi::xml_node map = load_map(doc, out);
  ASSERT_TRUE(map);
  EXPECT_EQ(nodes(map.child("barrier").children("parts")).size(), 1u);
  const pugi::xml_node objects = objects_of(map);
  EXPECT_EQ(nodes(objects.children("object")).size(), 3u);
  EXPECT_EQ(objects.attribute("count").as_uint(), 3u);
  const pugi::xml_node georef = map.child("georeferencing"),
                       projected = georef.child("projected_crs");
  EXPECT_STREQ(projected.attribute("id").as_string(), "PROJ.4");
  EXPECT_TRUE(std::string(projected.child_value("spec")).starts_with("+proj=utm +zone=55 +south"));
  // 200 km east of the central meridian: k = 0.9996 (1 + x^2 / 2R^2) ~ 1.000093.
  const double grid_scale_factor = georef.attribute("grid_scale_factor").as_double();
  EXPECT_NEAR(grid_scale_factor, 1.000093, 2e-6);
  // Map up is magnetic north: south-east Australia, declination about 12.5 deg E.
  // Mapper takes the convergence as declination - grivation: ~ dlon * sin(lat) =
  // 2.22 deg * sin(-36.1 deg) ~ -1.31 deg.
  const double declination = georef.attribute("declination").as_double(),
               grivation = georef.attribute("grivation").as_double();
  EXPECT_GT(declination, 11);
  EXPECT_LT(declination, 14);
  EXPECT_NEAR(declination - grivation, -1.31, 0.011);
  // Ref point: centre of the data extent (E-50..E+200, N-50..N+200).
  EXPECT_EQ(projected.child("ref_point").attribute("x").as_llong(), 700075);
  EXPECT_EQ(projected.child("ref_point").attribute("y").as_llong(), 6000075);
  // Southern hemisphere.
  EXPECT_LT(georef.child("geographic_crs").child("ref_point_deg").attribute("lat").as_double(), 0);

  pugi::xml_document set;
  const auto symbols = omap::parse_symbols(load_map(set, omap::symbol_set_for(MapSpec::ISOM)));
  const pugi::xml_node forest = objects.find_child_by_attribute(
      "object", "symbol", std::to_string(symbols.at("405").id).c_str());
  ASSERT_TRUE(forest);
  EXPECT_EQ(forest.attribute("type").as_int(), 1);
  // Forest: exterior (5 coords incl. close) + hole (4) = 9, both rings closed with flag 18.
  const auto coords = coords_of(forest.child("coords"));
  EXPECT_EQ(forest.child("coords").attribute("count").as_uint(), 9u);
  ASSERT_EQ(coords.size(), 9u);
  EXPECT_EQ(coords[4][2], 18);
  EXPECT_EQ(coords[8][2], 18);
  // 1:15000, 1 m = 66.67 map units; (E, N) is 75 m west and south of the ref point,
  // turned by the grivation (Mapper's y axis points down).
  const double k = 1e6 / 15000.0 / grid_scale_factor;
  const double a = grivation * std::numbers::pi / 180;
  EXPECT_EQ(coords[0][0], std::llround((-75 * std::cos(a) + 75 * std::sin(a)) * k));
  EXPECT_EQ(coords[0][1], std::llround((75 * std::sin(a) + 75 * std::cos(a)) * k));
}

TEST(Omap, MapUpIsMagneticNorth) {
  // A 200 m line from (E, N) due magnetic north (today, by the World Magnetic
  // Model) is vertical on the map and points up. Unturned, it would lean ~14 deg.
  const double E = 700000, N = 6000000, L = 200, RAD = std::numbers::pi / 180;
  OGRSpatialReference utm, wgs84;
  utm.importFromEPSG(32755);
  wgs84.SetWellKnownGeogCS("WGS84");
  utm.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  wgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  std::unique_ptr<OGRCoordinateTransformation> to_wgs84(
      OGRCreateCoordinateTransformation(&utm, &wgs84)),
      to_utm(OGRCreateCoordinateTransformation(&wgs84, &utm));
  double lon = E, lat = N;
  ASSERT_TRUE(to_wgs84->Transform(1, &lon, &lat));
  const std::chrono::year_month_day today{
      std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};
  const auto model = wmm::read_model(AssetRetriever::get_asset("wmm/WMM.COF"));
  ASSERT_TRUE(model.has_value());
  const double d = wmm::declination(*model, lat, lon, 0, wmm::decimal_year(today)) * RAD;
  // Step L metres along azimuth d on the WGS 84 ellipsoid (radii of curvature).
  const double a = 6378137, f = 1 / 298.257223563, e2 = f * (2 - f), s = std::sin(lat * RAD);
  const double meridian = a * (1 - e2) / std::pow(1 - e2 * s * s, 1.5),
               normal = a / std::sqrt(1 - e2 * s * s);
  double lon_b = lon + L * std::sin(d) / (normal * std::cos(lat * RAD)) / RAD,
         lat_b = lat + L * std::cos(d) / meridian / RAD;
  ASSERT_TRUE(to_utm->Transform(1, &lon_b, &lat_b));

  const fs::path gpkg = blaze::test::unique_test_output_path("omap_north_src", ".gpkg");
  const fs::path out = blaze::test::unique_test_output_path("omap_north_out", ".omap");
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "Contour");
    writer.write_polyline(Polyline{"101_Contour", "", {{E, N}, {lon_b, lat_b}}});
  }
  ASSERT_EQ(omap::write_omap({gpkg}, out, MapSpec::ISOM, 15000, ProgressTracker()).objects, 1u);
  pugi::xml_document doc;
  const auto line = coords_of(objects_of(load_map(doc, out)).child("object").child("coords"));
  ASSERT_EQ(line.size(), 2u);
  // 0.01 deg (Mapper's precision) over 200 m is 0.035 m, 2.3 map units.
  EXPECT_NEAR(static_cast<double>(line[1][0] - line[0][0]), 0, 5);
  // Up: Mapper's y axis points down.
  EXPECT_NEAR(static_cast<double>(line[1][1] - line[0][1]), -L * 1e6 / 15000, 5);
}

TEST(Omap, AddsExistingTemplatesBehindTheMap) {
  const fs::path dir = blaze::test::unique_test_output_path("omap_templates", "");
  fs::create_directories(dir / "sub");
  const fs::path gpkg = dir / "src.gpkg";
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "Contour");
    writer.write_polyline(Polyline{"101_Contour", "", {{700000, 6000000}, {700100, 6000000}}});
  }
  write_test_tif(dir / "fine_slope.tif", GDT_Byte, 1);
  write_test_tif(dir / "sub" / "slope.tif", GDT_Byte, 4);
  write_test_tif(dir / "ground.tif", GDT_Float64, 1);  // a DEM: Mapper can't show it

  const fs::path out = dir / "map.omap";
  const omap::OmapExportStats stats =
      omap::write_omap({gpkg}, out, MapSpec::ISOM, 15000, ProgressTracker(),
                       {{dir / "missing.tif", true},
                        {dir / "sub" / "slope.tif", false},
                        {dir / "ground.tif", false},
                        {dir / "fine_slope.tif", true}});
  EXPECT_EQ(stats.templates, 2u);

  pugi::xml_document doc;
  const pugi::xml_node barrier = load_map(doc, out).child("barrier");
  const pugi::xml_node list = barrier.child("templates");
  EXPECT_EQ(list.attribute("count").as_uint(), 2u);
  EXPECT_EQ(list.attribute("first_front_template").as_uint(), 2u);  // all behind the map
  // The GeoTIFFs themselves, in order, as georeferenced GDAL templates; no copies are written.
  const auto templates = nodes(list.children("template"));
  ASSERT_EQ(templates.size(), 2u);
  for (const pugi::xml_node t : templates) {
    EXPECT_STREQ(t.attribute("type").as_string(), "GdalTemplate");
    EXPECT_TRUE(t.attribute("georef").as_bool());
    EXPECT_STREQ(t.child("crs_spec").attribute("language").as_string(), "PROJ.4");
    EXPECT_TRUE(std::string(t.child_value("crs_spec")).starts_with("+proj=utm +zone=55 +south"));
  }
  EXPECT_STREQ(templates[0].attribute("relpath").as_string(), "sub/slope.tif");
  EXPECT_STREQ(templates[1].attribute("relpath").as_string(), "fine_slope.tif");
  EXPECT_EQ(templates[1].attribute("path").as_string(),
            (dir / "fine_slope.tif").lexically_normal().generic_string());
  EXPECT_FALSE(fs::exists(dir / "templates"));
  // One map view, with the visibility in template order.
  const pugi::xml_node view = barrier.child("view");
  EXPECT_EQ(nodes(view.children("map_view")).size(), 1u);
  const auto refs = nodes(view.child("map_view").child("templates").children("ref"));
  ASSERT_EQ(refs.size(), 2u);
  EXPECT_EQ(refs[0].attribute("template").as_int(), 0);
  EXPECT_FALSE(refs[0].attribute("visible").as_bool());
  EXPECT_EQ(refs[1].attribute("template").as_int(), 1);
  EXPECT_TRUE(refs[1].attribute("visible").as_bool());
}

TEST(Omap, EnlargesSymbolsForLargerScales) {
  // ISOM 2.9.1, ISSprOM 3.1: on a map at a larger scale than its symbol set's,
  // every length grows in proportion and areas with its square; counts (416's
  // minimum number of tags) and the registration mark (602) stay as they are.
  const fs::path gpkg = blaze::test::unique_test_output_path("omap_scale_src", ".gpkg");
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "Contour");
    writer.write_polyline(Polyline{"101_Contour", "", {{700000, 6000000}, {700100, 6000000}}});
  }
  struct Case {
    MapSpec spec;
    double scale, k;
  };
  for (const Case& c : {Case{MapSpec::ISOM, 15000, 1}, Case{MapSpec::ISOM, 10000, 1.5},
                        Case{MapSpec::ISOM, 5000, 3}, Case{MapSpec::ISSprOM, 3000, 4.0 / 3}}) {
    SCOPED_TRACE(c.scale);
    const fs::path out = blaze::test::unique_test_output_path("omap_scale_out", ".omap");
    ASSERT_EQ(omap::write_omap({gpkg}, out, c.spec, c.scale, ProgressTracker()).objects, 1u);
    pugi::xml_document set_doc, doc;
    const pugi::xml_node set = load_map(set_doc, omap::symbol_set_for(c.spec)),
                         map = load_map(doc, out);
    const pugi::xml_node georef = map.child("georeferencing");
    EXPECT_EQ(georef.attribute("scale").as_double(), c.scale);
    // The 100 m contour, at the map's scale.
    const auto line = coords_of(objects_of(map).child("object").child("coords"));
    ASSERT_EQ(line.size(), 2u);
    EXPECT_NEAR(std::hypot(line[1][0] - line[0][0], line[1][1] - line[0][1]),
                100 * 1e6 / c.scale / georef.attribute("grid_scale_factor").as_double(), 1);

    struct Value {
      const char *code, *tag, *attr;
      int power;  // 1 for a length, 2 for an area, 0 for a count
    };
    for (const Value& v :
         {Value{"101", "line_symbol", "line_width", 1},
          Value{"201", "line_symbol", "segment_length", 1},
          Value{"407", "pattern", "line_spacing", 1}, Value{"704", "font", "size", 1},
          Value{"206", "area_symbol", "min_area", 2},
          Value{"416", "line_symbol", "minimum_mid_symbol_count", 0}}) {
      const double f = v.power == 2 ? c.k * c.k : v.power == 1 ? c.k : 1;
      EXPECT_EQ(symbol_value(map, v.code, v.tag, v.attr),
                std::llround(static_cast<double>(symbol_value(set, v.code, v.tag, v.attr)) * f))
          << v.code << " " << v.attr;
    }
    // The shapes of 201's tags.
    const auto base = points_of(set, "201"), enlarged = points_of(map, "201");
    ASSERT_FALSE(base.empty());
    ASSERT_EQ(enlarged.size(), base.size());
    for (size_t i = 0; i < base.size(); i++) {
      EXPECT_EQ(enlarged[i][0], std::llround(static_cast<double>(base[i][0]) * c.k));
      EXPECT_EQ(enlarged[i][1], std::llround(static_cast<double>(base[i][1]) * c.k));
      EXPECT_EQ(enlarged[i][2], base[i][2]);
    }
    if (c.spec == MapSpec::ISOM) {
      ASSERT_FALSE(points_of(set, "602").empty());
      EXPECT_EQ(points_of(map, "602"), points_of(set, "602"));
    }
  }
}

TEST(Omap, BundledSymbolSets) {
  // Each specification resolves to a bundled set at its own scale.
  const std::pair<MapSpec, double> cases[] = {{MapSpec::ISOM, 15000}, {MapSpec::ISSprOM, 4000}};
  for (size_t i = 0; i < std::size(cases); i++) {
    const fs::path set = omap::symbol_set_for(cases[i].first);
    ASSERT_TRUE(fs::exists(set)) << set;
    pugi::xml_document doc;
    const pugi::xml_node map = load_map(doc, set);
    EXPECT_EQ(map.child("georeferencing").attribute("scale").as_double(), cases[i].second) << set;
    // The elements write_omap fills in.
    for (const char* e : {"notes", "georeferencing"}) EXPECT_TRUE(map.child(e)) << set << " " << e;
    for (const char* e : {"symbols", "parts", "templates", "view"}) {
      EXPECT_TRUE(map.child("barrier").child(e)) << set << " " << e;
    }
    // No edit history: Ctrl+Z in a map made from the set would replay it.
    EXPECT_FALSE(map.find_node([](pugi::xml_node n) {
      return std::string_view(n.name()) == "undo" || std::string_view(n.name()) == "redo";
    })) << set;
    const auto symbols = omap::parse_symbols(map);
    // Everything blaze exports has a symbol of the right kind.
    for (const char* code : {"101", "102", "103", "403", "405", "406", "408", "410"}) {
      ASSERT_TRUE(symbols.count(code)) << set << " " << code;
    }
    const char* stream = cases[i].first == MapSpec::ISSprOM ? "305" : "304";
    ASSERT_TRUE(symbols.count(stream)) << set;
    EXPECT_EQ(symbols.at(stream).type, omap::SymbolType::Line);
  }
}

TEST(Omap, IssprOmMapUsesSprintSymbols) {
  const fs::path gpkg = blaze::test::unique_test_output_path("omap_sprint_src", ".gpkg");
  const fs::path out = blaze::test::unique_test_output_path("omap_sprint_out", ".omap");
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "streams");
    writer.write_polyline(Polyline{"streams", "", {{700000, 6000000}, {700050, 6000020}}});
    writer.write_polygon(
        "405_Forest", "405",
        {{700000, 6000000}, {700100, 6000000}, {700100, 6000100}, {700000, 6000000}}, {});
  }
  const fs::path set = omap::symbol_set_for(MapSpec::ISSprOM);
  const auto stats = omap::write_omap({gpkg}, out, MapSpec::ISSprOM, 4000, ProgressTracker());
  EXPECT_EQ(stats.objects, 2u);
  EXPECT_EQ(stats.skipped_missing_symbol, 0u);
  pugi::xml_document set_doc, doc;
  const auto symbols = omap::parse_symbols(load_map(set_doc, set));
  const pugi::xml_node map = load_map(doc, out);
  const pugi::xml_node stream = objects_of(map).find_child_by_attribute(
      "object", "symbol", std::to_string(symbols.at("305").id).c_str());
  ASSERT_TRUE(stream);
  EXPECT_EQ(stream.attribute("type").as_int(), 1);
  EXPECT_EQ(map.child("georeferencing").attribute("scale").as_int(), 4000);
}
