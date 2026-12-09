

# File test\_wmm.cpp

[**File List**](files.md) **>** [**io**](dir_65bc51589f8002bfcb72faf47ab41180.md) **>** [**tests**](dir_48b62e9add78df78566b95ab9cc595a8.md) **>** [**test\_wmm.cpp**](test__wmm_8cpp.md)

[Go to the documentation of this file](test__wmm_8cpp.md)


```C++
#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <sstream>
#include <string>

#include "io/wmm.hpp"
#include "utilities/filesystem.hpp"
#include "utilities/resources.hpp"

// NOAA's test values for the model in assets/wmm (WMM2025_TestValues.txt from
// WMM2025COF.zip, unmodified; qgis_plugin/tests/test_wmm.py checks the plugin's
// implementation against the same file).
TEST(Wmm, MatchesNoaaTestValues) {
  const auto model = wmm::read_model(AssetRetriever::get_asset("wmm/WMM.COF"));
  ASSERT_TRUE(model.has_value());
  EXPECT_EQ(model->name, "WMM-2025");
  std::ifstream in(fs::path(__FILE__).parent_path() / "WMM2025_TestValues.txt");
  ASSERT_TRUE(in);
  int points = 0;
  for (std::string line; std::getline(in, line);) {
    if (line.empty() || line[0] == '#') continue;
    // Decimal year, height above the WGS 84 ellipsoid (km), latitude, longitude,
    // declination (degrees, 2 dp), inclination, H, X, Y, Z (nT), ...
    double year, height, lat, lon, declination, inclination, h, x, y, z;
    ASSERT_TRUE(std::istringstream(line) >> year >> height >> lat >> lon >> declination >>
                inclination >> h >> x >> y >> z)
        << line;
    const wmm::Field f = wmm::field(*model, lat, lon, height, year);
    EXPECT_NEAR(f.x, x, 0.01) << line;
    EXPECT_NEAR(f.y, y, 0.01) << line;
    EXPECT_NEAR(f.z, z, 0.01) << line;
    EXPECT_NEAR(wmm::declination(*model, lat, lon, height, year), declination, 0.005) << line;
    points++;
  }
  EXPECT_EQ(points, 100);
}

TEST(Wmm, RejectsOtherFiles) {
  EXPECT_FALSE(wmm::read_model("no such file.COF").has_value());
  EXPECT_FALSE(wmm::read_model(fs::path(__FILE__).parent_path() / "WMM2025_TestValues.txt"));
}

TEST(Wmm, DecimalYear) {
  using namespace std::chrono;
  EXPECT_DOUBLE_EQ(wmm::decimal_year(2025y / January / 1), 2025.0);
  EXPECT_DOUBLE_EQ(wmm::decimal_year(2025y / July / 2), 2025 + 182.0 / 365);
  EXPECT_DOUBLE_EQ(wmm::decimal_year(2028y / December / 31), 2028 + 365.0 / 366);  // leap year
}
```


