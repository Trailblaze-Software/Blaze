

# File test\_elvis\_filename.cpp

[**File List**](files.md) **>** [**las**](dir_50e4ddd575fc604ec1609997d931fab5.md) **>** [**tests**](dir_cbe4df00df7a61fa7e328fcb8d7dc5eb.md) **>** [**test\_elvis\_filename.cpp**](test__elvis__filename_8cpp.md)

[Go to the documentation of this file](test__elvis__filename_8cpp.md)


```C++
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <vector>

#include "las/elvis_filename.hpp"
#include "las/las_file.hpp"
#include "las/tile_mode.hpp"
#include "testing/output_dir.hpp"
#include "utilities/progress_tracker.hpp"

namespace {
const Extent2D k_oberon_tile = {760000.0, 762000.0, 6234000.0, 6236000.0};

class RecordingObserver : public ProgressObserver {
 public:
  std::vector<std::string> texts;

 protected:
  void update_progress(double) override {}
  void text_update(const std::string& text, int) override { texts.push_back(text); }
};
}  // namespace

TEST(ElvisFilename, GDA94ForOlderCaptures) {
  EXPECT_EQ(elvis_filename_epsg("Oberon201311-PHO3-C0-AHD_7606234_55_0002_0002.laz", k_oberon_tile),
            28355);
}

TEST(ElvisFilename, GDA2020FromYear2020) {
  EXPECT_EQ(elvis_filename_epsg("ACT2020-12ppm-C3-ELL_6756082_55_0001_0001.las",
                                {675000.0, 675999.9, 6082000.0, 6082999.9}),
            7855);
}

TEST(ElvisFilename, RejectsBoundsOutsideNamedTile) {
  EXPECT_EQ(elvis_filename_epsg("Oberon201311-PHO3-C0-AHD_7606234_55_0002_0002.laz",
                                {0.0, 100.0, 0.0, 100.0}),
            std::nullopt);
}

TEST(ElvisFilename, RejectsOtherNames) {
  EXPECT_EQ(elvis_filename_epsg("survey_7606234.laz", k_oberon_tile), std::nullopt);
  EXPECT_EQ(elvis_filename_epsg("Oberon201311-PHO3-C0-AHD_7606234_99_0002_0002.laz", k_oberon_tile),
            std::nullopt);
}

#ifndef USE_PDAL
// A file with no CRS at all (no WKT, no GeoKeys), named like an ELVIS tile and
// with its points inside that tile's footprint (768-770 km E, 6048-6050 km N).
TEST(ElvisFilename, ReaderFallsBackToFileName) {
  const fs::path dir = blaze::test::unique_test_output_dir();
  fs::create_directories(dir);
  const fs::path file = dir / "Araluen201804-LID2-C3-AHD_7686048_55_0002_0002.laz";
  {
    constexpr double scale = 0.001;
    const double offset_x = 768000.0;
    const double offset_y = 6048000.0;
    std::vector<LASPoint> points;
    for (const auto& [x, y] : {std::pair{768100.0, 6048100.0}, std::pair{769000.0, 6049000.0},
                               std::pair{769900.0, 6049900.0}}) {
      points.emplace_back((x - offset_x) / scale, (y - offset_y) / scale, 500.0 / scale, 1000,
                          LASClassification::Ground);
    }
    std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    laspp::LASWriter writer(out, 128);
    writer.header().transform().scale_factors().x() = scale;
    writer.header().transform().scale_factors().y() = scale;
    writer.header().transform().scale_factors().z() = scale;
    writer.header().transform().offsets().x() = offset_x;
    writer.header().transform().offsets().y() = offset_y;
    writer.header().transform().offsets().z() = 0.0;
    writer.write_points(std::span<const LASPoint>(points));
  }
  {
    laspp::LASReader reader(file);
    EXPECT_EQ(reader_embedded_wkt(reader), "");
    OGRSpatialReference srs;
    ASSERT_EQ(srs.importFromWkt(reader_embedded_wkt(reader, file).c_str()), OGRERR_NONE);
    EXPECT_STREQ(srs.GetAuthorityCode(nullptr), "28355");
  }
  {
    LASFile las(file, ProgressTracker(), "");
    EXPECT_EQ(las.filename_epsg(), 28355);
    EXPECT_FALSE(las.projection().to_string().empty());
  }
  {
    // A run reports the inferred CRS once per file through its progress tracker.
    RecordingObserver observer;
    std::string output_crs_wkt;
    load_input_extents({file}, "", output_crs_wkt, ProgressTracker(&observer));
    EXPECT_EQ(std::count_if(observer.texts.begin(), observer.texts.end(),
                            [](const std::string& t) {
                              return t.find("using EPSG:28355 from its ELVIS file name") !=
                                     std::string::npos;
                            }),
              1);
  }
  fs::remove_all(dir);
}
#endif
```


