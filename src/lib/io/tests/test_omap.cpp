#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <pugixml.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "io/crs.hpp"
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

std::string utm55s_wkt() { return user_crs_to_wkt("EPSG:32755"); }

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

std::vector<omap::detail::MapPoint> coords_of(pugi::xml_node coords) {
  return omap::detail::parse_coords(coords.child_value());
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
// text or as <coord> elements.
std::vector<omap::detail::MapPoint> points_of(pugi::xml_node map, const char* code) {
  std::vector<omap::detail::MapPoint> out;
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
  const std::string utm = utm55s_wkt(), wgs84 = user_crs_to_wkt("EPSG:4326");
  const auto to_wgs84 = make_coord_transform(utm, wgs84), to_utm = make_coord_transform(wgs84, utm);
  double lon = E, lat = N;
  ASSERT_TRUE(transform_xy_h(to_wgs84.get(), lon, lat));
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
  ASSERT_TRUE(transform_xy_h(to_utm.get(), lon_b, lat_b));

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
    // No edit history: Ctrl+Z in a map made from the set would replay it.
    EXPECT_FALSE(map.find_node([](pugi::xml_node n) {
      return std::string_view(n.name()) == "undo" || std::string_view(n.name()) == "redo";
    })) << set;
    const auto symbols = omap::parse_symbols(map);
    // Point symbols' parts, nested inside them, have no id and are not listed.
    for (const auto& [code, info] : symbols) EXPECT_GE(info.id, 0) << set << " " << code;
    // Everything blaze exports has a symbol of the right kind.
    const char* stream = cases[i].first == MapSpec::ISSprOM ? "305" : "304";
    for (const char* code : {"101", "102", "103", stream}) {
      ASSERT_TRUE(symbols.count(code)) << set << " " << code;
      EXPECT_EQ(symbols.at(code).type, omap::SymbolType::Line) << set << " " << code;
    }
    for (const char* code : {"403", "405", "406", "408", "410"}) {
      ASSERT_TRUE(symbols.count(code)) << set << " " << code;
      EXPECT_EQ(symbols.at(code).type, omap::SymbolType::Area) << set << " " << code;
    }
  }
}

TEST(Omap, SlopeLinesPointWhereTheirAzimuthSays) {
  const fs::path gpkg = blaze::test::unique_test_output_path("omap_slope_src", ".gpkg");
  const fs::path out = blaze::test::unique_test_output_path("omap_slope_out", ".omap");
  const double E = 700000, N = 6000000;
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "101.1_Slope_Line", wkbPoint);
    writer.write_point("101.1_Slope_Line", "", {E, N}, {{"azimuth", 90.0}});            // grid east
    writer.write_point(INDEX_SLOPE_LINE_LAYER, "", {E + 50, N}, {{"azimuth", 180.0}});  // south
  }
  ASSERT_EQ(omap::write_omap({gpkg}, out, MapSpec::ISOM, 15000, ProgressTracker()).objects, 2u);
  pugi::xml_document set_doc, doc;
  const auto symbols = omap::parse_symbols(load_map(set_doc, omap::symbol_set_for(MapSpec::ISOM)));
  const pugi::xml_node map = load_map(doc, out);
  const double a =
      map.child("georeferencing").attribute("grivation").as_double() * std::numbers::pi / 180;
  // The symbols point up the paper unrotated, and Mapper turns them
  // counter-clockwise by the rotation (y down: the tip is at (-sin r, -cos r)).
  // Grid east on the paper is (cos a, -sin a), grid south (sin a, cos a).
  const std::pair<const char*, std::array<double, 2>> expected[] = {
      {"101.1", {std::cos(a), -std::sin(a)}}, {"102.2", {std::sin(a), std::cos(a)}}};
  for (const auto& [code, tip] : expected) {
    const pugi::xml_node object = objects_of(map).find_child_by_attribute(
        "object", "symbol", std::to_string(symbols.at(code).id).c_str());
    ASSERT_TRUE(object) << code;
    EXPECT_EQ(object.attribute("type").as_int(), 0);
    const double r = object.attribute("rotation").as_double();
    EXPECT_NEAR(-std::sin(r), tip[0], 1e-9) << code;
    EXPECT_NEAR(-std::cos(r), tip[1], 1e-9) << code;
  }
}

TEST(Omap, FormLinesHaveADashInEachReentrant) {
  // ISOM 103: the gaps between the dashes go on reasonably straight sections, so
  // a re-entrant gets a dash, not a gap. Blaze's contours have higher ground on
  // the left: heading east with the hill to the north, a re-entrant pokes north.
  const fs::path gpkg = blaze::test::unique_test_output_path("omap_dash_src", ".gpkg");
  const fs::path out = blaze::test::unique_test_output_path("omap_dash_out", ".omap");
  const double E = 700000, N = 6000000, RAD = std::numbers::pi / 180;
  using P = Coordinate2D<double>;
  const std::vector<P> vee = {{E, N}, {E + 25, N + 25}, {E + 50, N + 50}, {E + 100, N}};
  const std::vector<P> spur(vee.rbegin(), vee.rend());  // the hill to the south
  // A rounded re-entrant traced every quarter metre: 120 degrees round a 15 m
  // radius, the bend never sharper than 1 degree at a point.
  std::vector<P> curve;
  const P centre(E + 300, N);
  for (int k = 0; k <= 60; k++)
    curve.emplace_back(centre.x() - 13 - 0.5 * (60 - k), centre.y() + 7.5 - 0.866 * (60 - k));
  for (int deg = 149; deg >= 31; deg--) {
    curve.emplace_back(centre.x() + 15 * std::cos(deg * RAD),
                       centre.y() + 15 * std::sin(deg * RAD));
  }
  for (int k = 0; k <= 60; k++)
    curve.emplace_back(centre.x() + 13 + 0.5 * k, centre.y() + 7.5 - 0.866 * k);
  const std::pair<const char*, std::vector<P>> lines[] = {
      {"vee", vee}, {"spur", spur}, {"curve", curve}, {"contour", vee}};
  {
    GPKGWriter writer(gpkg.string(), utm55s_wkt(), "103_Form_Line");
    for (const auto& [name, pts] : lines) {
      writer.write_polyline(
          Polyline{std::string(name) == "contour" ? "101_Contour" : "103_Form_Line", name, pts});
    }
  }
  ASSERT_EQ(omap::write_omap({gpkg}, out, MapSpec::ISOM, 15000, ProgressTracker()).objects, 4u);
  pugi::xml_document doc;
  const auto objects = nodes(objects_of(load_map(doc, out)).children("object"));
  ASSERT_EQ(objects.size(), 4u);
  // Dash points, in the order the lines were written; all are drawn as curves.
  std::vector<size_t> dash_points;
  for (const pugi::xml_node object : objects) {
    const auto coords = coords_of(object.child("coords"));
    dash_points.push_back(std::count_if(coords.begin(), coords.end(),
                                        [](const auto& p) { return (p[2] & 32) != 0; }));
    EXPECT_TRUE(
        std::any_of(coords.begin(), coords.end(), [](const auto& p) { return (p[2] & 1) != 0; }));
  }
  EXPECT_EQ(dash_points, (std::vector<size_t>{1, 0, 1, 0}));  // spurs and contours: none
}

TEST(Omap, ReentrantDashPointIsAtTheMiddleOfTheBend) {
  // The rounded re-entrant above, in map units at 1:15 000 (y down): the dash point
  // is where it has turned halfway, at its apex.
  const double k = 1e6 / 15000, RAD = std::numbers::pi / 180;
  std::vector<omap::detail::MapPoint> pts;
  const auto add = [&](double x, double y) {
    pts.push_back({std::llround(x * k), std::llround(-y * k), 0});
  };
  for (int i = 0; i <= 60; i++) add(-13 - 0.5 * (60 - i), 7.5 - 0.866 * (60 - i));
  for (int deg = 149; deg >= 31; deg--) add(15 * std::cos(deg * RAD), 15 * std::sin(deg * RAD));
  for (int i = 0; i <= 60; i++) add(13 + 0.5 * i, 7.5 - 0.866 * i);
  omap::detail::mark_reentrants(pts, 2000);
  std::vector<size_t> dash_points;
  for (size_t i = 0; i < pts.size(); i++) {
    if (pts[i][2] & 32) dash_points.push_back(i);
  }
  ASSERT_EQ(dash_points.size(), 1u);
  EXPECT_NEAR(static_cast<double>(pts[dash_points[0]][0]), 0, 1.5 * k);
  EXPECT_NEAR(static_cast<double>(pts[dash_points[0]][1]), -15 * k, 0.1 * k);
}

TEST(Omap, ReentrantDashPointIsAtItsTipEvenNearTheEnd) {
  // A gentle right-hand bend, then a sharp re-entrant less than a dash from the
  // end of the line: the dash point is the re-entrant's tip, not on the bend.
  std::vector<omap::detail::MapPoint> pts;
  const double RAD = std::numbers::pi / 180;
  double x = 0, y = 0, heading = -40 * RAD;  // y down: negative is up the page
  const auto walk = [&](double length, double turn) {
    for (int k = 0; k < length / 100; k++) {
      heading += turn / (length / 100);
      x += 100 * std::cos(heading);
      y += 100 * std::sin(heading);
      pts.push_back({std::llround(x), std::llround(y), 0});
    }
  };
  pts.push_back({0, 0, 0});
  walk(2000, 40 * RAD);  // the bend: right, 40 degrees over a dash
  walk(1000, 0);
  const size_t tip = pts.size() - 1;
  heading += 150 * RAD;
  walk(1600, 0);
  omap::detail::mark_reentrants(pts, 2000);
  std::vector<size_t> dash_points;
  for (size_t i = 0; i < pts.size(); i++) {
    if (pts[i][2] & 32) dash_points.push_back(i);
  }
  EXPECT_EQ(dash_points, std::vector<size_t>{tip});
}

TEST(Omap, ReentrantDashPointIsAtTheSharpCornerOfABluntEnd) {
  // In along a sweep to the right, a short wall, a sharp turn back out: the turn
  // back is the tip, though the line has turned half its turn before it.
  std::vector<omap::detail::MapPoint> pts;
  const double RAD = std::numbers::pi / 180;
  double x = 0, y = 0, heading = -60 * RAD;
  const auto walk = [&](double length, double turn) {
    for (int k = 0; k < length / 100; k++) {
      heading += turn / (length / 100);
      x += 100 * std::cos(heading);
      y += 100 * std::sin(heading);
      pts.push_back({std::llround(x), std::llround(y), 0});
    }
  };
  pts.push_back({0, 0, 0});
  walk(3000, 0);
  walk(1500, 140 * RAD);  // the sweep
  walk(700, 0);           // the wall
  const size_t tip = pts.size() - 1;
  heading += 100 * RAD;
  walk(4000, 0);
  omap::detail::mark_reentrants(pts, 2000);
  std::vector<size_t> dash_points;
  for (size_t i = 0; i < pts.size(); i++) {
    if (pts[i][2] & 32) dash_points.push_back(i);
  }
  EXPECT_EQ(dash_points, std::vector<size_t>{tip});
}

namespace {

// Each node of Mapper path `coords` with the two control points after it if it
// starts a curve; checks the layout.
std::vector<std::array<omap::detail::MapPoint, 4>> curves_of(
    const std::vector<omap::detail::MapPoint>& coords) {
  std::vector<std::array<omap::detail::MapPoint, 4>> out;
  size_t i = 0;
  while (i + 3 < coords.size() && (coords[i][2] & 1)) {
    EXPECT_EQ(coords[i + 1][2], 0);
    EXPECT_EQ(coords[i + 2][2], 0);
    out.push_back({coords[i], coords[i + 1], coords[i + 2], coords[i + 3]});
    i += 3;
  }
  EXPECT_EQ(i + 1, coords.size()) << "a curve must end at the last point";
  return out;
}

// How far `p` is from the curves.
double distance_to(const std::vector<std::array<omap::detail::MapPoint, 4>>& curves,
                   const omap::detail::MapPoint& p) {
  double best = INFINITY;
  for (const auto& c : curves) {
    for (int k = 0; k <= 400; k++) {
      const double t = k / 400.0, s = 1 - t;
      const double w[4] = {s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t};
      double x = 0, y = 0;
      for (int j = 0; j < 4; j++) {
        x += w[j] * static_cast<double>(c[j][0]);
        y += w[j] * static_cast<double>(c[j][1]);
      }
      best =
          std::min(best, std::hypot(x - static_cast<double>(p[0]), y - static_cast<double>(p[1])));
    }
  }
  return best;
}

}  // namespace

TEST(Omap, ContoursAreSmoothCurvesCloseToTheTrace) {
  // A wavy line traced every 1 mm, with a dash point; a closed loop.
  std::vector<omap::detail::MapPoint> wave, loop;
  for (int i = 0; i <= 200; i++) {
    wave.push_back({i * 100, std::llround(1500 * std::sin(i / 20.0)), i == 70 ? 32 : 0});
  }
  for (int deg = 0; deg < 360; deg += 2) {
    loop.push_back({std::llround(5000 * std::cos(deg * std::numbers::pi / 180)),
                    std::llround(5000 * std::sin(deg * std::numbers::pi / 180)), 0});
  }
  loop.push_back({loop[0][0], loop[0][1], 18});
  for (const auto* line : {&wave, &loop}) {
    const auto coords = omap::detail::to_curves(*line, 100);
    const auto curves = curves_of(coords);
    ASSERT_FALSE(curves.empty());
    // Far fewer nodes, every traced point within 0.1 mm (and a unit for rounding).
    EXPECT_LT(curves.size(), line->size() / 5);
    for (const auto& p : *line) EXPECT_LE(distance_to(curves, p), 101) << p[0] << " " << p[1];
    // The ends, and their flags, stay.
    EXPECT_EQ(coords.front()[0], line->front()[0]);
    EXPECT_EQ(coords.back(), line->back());
  }
  // A sharp zigzag, as traced contours have: no loops or spikes anywhere along the
  // curves, so every point of them is near the trace.
  std::vector<omap::detail::MapPoint> zigzag;
  for (int i = 0; i <= 40; i++) zigzag.push_back({i * 300, (i % 2) * 400 + (i / 10) * 1500, 0});
  zigzag.insert(zigzag.begin() + 20, {6000, -3000, 0});  // a spike out and back
  zigzag.insert(zigzag.begin() + 21, {6050, 3000, 0});
  const auto zz = curves_of(omap::detail::to_curves(zigzag, 100));
  for (const auto& c : zz) {
    for (int k = 0; k <= 50; k++) {
      const double tt = k / 50.0, s = 1 - tt;
      const double w[4] = {s * s * s, 3 * s * s * tt, 3 * s * tt * tt, tt * tt * tt};
      double x = 0, y = 0;
      for (int j = 0; j < 4; j++) {
        x += w[j] * static_cast<double>(c[j][0]);
        y += w[j] * static_cast<double>(c[j][1]);
      }
      double nearest = INFINITY;
      for (size_t i = 0; i + 1 < zigzag.size(); i++) {
        const double ax = zigzag[i][0], ay = zigzag[i][1];
        const double bx = zigzag[i + 1][0] - ax, by = zigzag[i + 1][1] - ay;
        const double f =
            std::clamp(((x - ax) * bx + (y - ay) * by) / (bx * bx + by * by), 0.0, 1.0);
        nearest = std::min(nearest, std::hypot(x - ax - f * bx, y - ay - f * by));
      }
      EXPECT_LE(nearest, 101) << "a curve strays at " << x << " " << y;
    }
  }

  // The dash point stays a node.
  const auto coords = omap::detail::to_curves(wave, 100);
  EXPECT_EQ(std::count(coords.begin(), coords.end(),
                       omap::detail::MapPoint{wave[70][0], wave[70][1], 32 | 1}),
            1);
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
