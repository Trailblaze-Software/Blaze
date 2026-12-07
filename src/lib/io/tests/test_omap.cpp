#include <cpl_minixml.h>
#include <gtest/gtest.h>
#include <ogr_spatialref.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "io/gpkg.hpp"
#include "io/omap.hpp"
#include "polyline/polyline.hpp"
#include "testing/output_dir.hpp"
#include "utilities/coordinate.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/progress_tracker.hpp"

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

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

size_t count_of(const std::string& haystack, const std::string& needle) {
  size_t n = 0;
  for (size_t p = haystack.find(needle); p != std::string::npos;
       p = haystack.find(needle, p + needle.size())) {
    n++;
  }
  return n;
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
  const std::string xml = read_file(omap::symbol_set_for(MapSpec::ISOM, 15000));
  const auto symbols = omap::parse_symbols(xml);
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
      {gpkg, gpkg.parent_path() / "missing.gpkg"}, out, omap::symbol_set_for(MapSpec::ISOM, 15000),
      MapSpec::ISOM, ProgressTracker());
  EXPECT_EQ(stats.objects, 3u);
  EXPECT_EQ(stats.skipped_wrong_geometry, 1u);
  EXPECT_EQ(stats.skipped_unknown_layer, 1u);

  const std::string xml = read_file(out);
  // Well-formed XML.
  CPLXMLNode* root = CPLParseXMLString(xml.c_str());
  ASSERT_NE(root, nullptr);
  CPLDestroyXMLNode(root);

  // Point symbols contain <object> elements of their own: count only the map's.
  const size_t parts_begin = xml.find("<parts ");
  const std::string parts_xml = xml.substr(parts_begin, xml.find("</parts>") - parts_begin);
  EXPECT_EQ(count_of(parts_xml, "<object "), 3u);
  EXPECT_EQ(count_of(xml, "<parts "), 1u);
  EXPECT_NE(parts_xml.find("<objects count=\"3\">"), std::string::npos);
  EXPECT_EQ(xml.find("projected_crs id=\"Local\""), std::string::npos);
  EXPECT_NE(xml.find("+proj=utm +zone=55 +south"), std::string::npos);
  // 200 km east of the central meridian: k = 0.9996 (1 + x^2 / 2R^2) ~ 1.000093.
  {
    const size_t p = xml.find("grid_scale_factor=\"") + 19;
    EXPECT_NEAR(std::stod(xml.substr(p, 12)), 1.000093, 2e-6);
  }
  // Convergence ~ dlon * sin(lat) = 2.22 deg * sin(-36.1 deg) ~ -1.31 deg; grivation 0.
  EXPECT_NE(xml.find("declination=\"-1.31\""), std::string::npos);
  // Ref point: centre of the data extent (E-50..E+200, N-50..N+200).
  EXPECT_NE(xml.find("<ref_point x=\"700075\" y=\"6000075\"/>"), std::string::npos);
  // Southern hemisphere, east of the central meridian (147E).
  EXPECT_NE(xml.find("ref_point_deg lat=\"-"), std::string::npos);

  const auto symbols = omap::parse_symbols(read_file(omap::symbol_set_for(MapSpec::ISOM, 15000)));
  EXPECT_NE(xml.find("<object type=\"1\" symbol=\"" + std::to_string(symbols.at("405").id) + "\">"),
            std::string::npos);
  // Forest: exterior (5 coords incl. close) + hole (4) = 9, both rings closed with flag 18.
  const size_t forest = xml.find("symbol=\"" + std::to_string(symbols.at("405").id) + "\"");
  const size_t forest_end = xml.find("</object>", forest);
  const std::string forest_xml = xml.substr(forest, forest_end - forest);
  EXPECT_NE(forest_xml.find("<coords count=\"9\">"), std::string::npos);
  EXPECT_EQ(count_of(forest_xml, " 18;"), 2u);
  // 1:15000, 1 m = 66.67 map units; (E, N) is 75 m west and south of the ref point
  // -> x = -75 m, y = +75 m (Mapper's y axis points down).
  const double k = 1e6 / 15000.0;
  const auto gsf_pos = xml.find("grid_scale_factor=\"") + 19;
  const double gsf = std::stod(xml.substr(gsf_pos, 12));
  const long long x = std::llround(-75 * k / gsf), y = std::llround(75 * k / gsf);
  EXPECT_NE(forest_xml.find(std::to_string(x) + " " + std::to_string(y) + ";"), std::string::npos);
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
  const omap::OmapExportStats stats = omap::write_omap(
      {gpkg}, out, omap::symbol_set_for(MapSpec::ISOM, 15000), MapSpec::ISOM, ProgressTracker(),
      {{dir / "missing.tif", true},
       {dir / "sub" / "slope.tif", false},
       {dir / "ground.tif", false},
       {dir / "fine_slope.tif", true}});
  EXPECT_EQ(stats.templates, 2u);

  const std::string xml = read_file(out);
  CPLXMLNode* root = CPLParseXMLString(xml.c_str());
  ASSERT_NE(root, nullptr);
  CPLDestroyXMLNode(root);

  EXPECT_NE(xml.find("<templates count=\"2\" first_front_template=\"2\">"), std::string::npos);
  // The GeoTIFFs themselves, as GDAL templates; no copies are written.
  EXPECT_EQ(count_of(xml, "<template type=\"GdalTemplate\""), 2u);
  EXPECT_NE(xml.find("relpath=\"sub/slope.tif\" georef=\"true\""), std::string::npos);
  EXPECT_NE(xml.find("relpath=\"fine_slope.tif\" georef=\"true\""), std::string::npos);
  EXPECT_NE(
      xml.find("path=\"" + (dir / "fine_slope.tif").lexically_normal().generic_string() + "\""),
      std::string::npos);
  EXPECT_EQ(xml.find("ground.tif"), std::string::npos);
  EXPECT_FALSE(fs::exists(dir / "templates"));
  EXPECT_NE(xml.find("<crs_spec language=\"PROJ.4\">+proj=utm +zone=55 +south"), std::string::npos);
  EXPECT_EQ(xml.find("missing.tif"), std::string::npos);
  // One map view, inside <view>, with the visibility in template order.
  EXPECT_EQ(count_of(xml, "<map_view "), 1u);
  EXPECT_NE(xml.find("<ref template=\"0\" visible=\"false\" opacity=\"1\"/>"
                     "<ref template=\"1\" visible=\"true\" opacity=\"1\"/>"),
            std::string::npos);
  EXPECT_LT(xml.find("<map_view "), xml.find("</view>"));
}

TEST(Omap, BundledSymbolSets) {
  // Each specification and scale resolves to a bundled set with its own scale.
  const std::pair<MapSpec, double> cases[] = {
      {MapSpec::ISOM, 15000}, {MapSpec::ISOM, 10000}, {MapSpec::ISSprOM, 4000}};
  const char* expected_scale[] = {"scale=\"15000\"", "scale=\"10000\"", "scale=\"4000\""};
  for (size_t i = 0; i < std::size(cases); i++) {
    const fs::path set = omap::symbol_set_for(cases[i].first, cases[i].second);
    ASSERT_TRUE(fs::exists(set)) << set;
    const std::string xml = read_file(set);
    EXPECT_NE(xml.find(expected_scale[i]), std::string::npos) << set;
    const auto symbols = omap::parse_symbols(xml);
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
  const fs::path set = omap::symbol_set_for(MapSpec::ISSprOM, 4000);
  const auto stats = omap::write_omap({gpkg}, out, set, MapSpec::ISSprOM, ProgressTracker());
  EXPECT_EQ(stats.objects, 2u);
  EXPECT_EQ(stats.skipped_missing_symbol, 0u);
  const std::string xml = read_file(out);
  const auto symbols = omap::parse_symbols(read_file(set));
  EXPECT_NE(xml.find("<object type=\"1\" symbol=\"" + std::to_string(symbols.at("305").id) + "\">"),
            std::string::npos);
  EXPECT_NE(xml.find("<georeferencing scale=\"4000\""), std::string::npos);
}
