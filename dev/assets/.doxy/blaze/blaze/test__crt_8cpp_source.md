

# File test\_crt.cpp

[**File List**](files.md) **>** [**crt**](dir_c47672f86e16ff8bd68ad864d5061fa3.md) **>** [**tests**](dir_6a846db63eb14b5442902f16a0ee6c97.md) **>** [**test\_crt.cpp**](test__crt_8cpp.md)

[Go to the documentation of this file](test__crt_8cpp.md)


```C++
#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

#include "crt/crt.hpp"
#include "io/crs.hpp"
#include "io/gpkg.hpp"
#include "polyline/polyline.hpp"
#include "testing/output_dir.hpp"

TEST(Crt, ListsTheLayersWithSymbolCodes) {
  const fs::path gpkg = blaze::test::unique_test_output_path("crt_src", ".gpkg");
  {
    GPKGWriter writer(gpkg.string(), user_crs_to_wkt("EPSG:32755"), "Contour");
    for (const char* layer :
         {"101_Contour", "Contour", "streams", "404_Rough_Open_Land_With_Trees"}) {
      writer.write_polyline(Polyline{layer, "", {{700000, 6000000}, {700050, 6000020}}});
    }
  }
  write_crt(gpkg, MapSpec::ISSprOM, ProgressTracker());
  std::ifstream crt(fs::path(gpkg).replace_extension(".crt"));
  std::vector<std::string> lines;
  for (std::string line; std::getline(crt, line);) lines.push_back(line);
  // Sprint maps' streams are 305 (ISSprOM has no 304); "Contour" has no code.
  EXPECT_EQ(lines, (std::vector<std::string>{"101 101_Contour", "305 streams",
                                             "404 404_Rough_Open_Land_With_Trees"}));
}

TEST(Crt, NothingForAMissingGpkg) {
  const fs::path gpkg = blaze::test::unique_test_output_path("crt_missing", ".gpkg");
  write_crt(gpkg, MapSpec::ISOM, ProgressTracker());
  EXPECT_FALSE(fs::exists(fs::path(gpkg).replace_extension(".crt")));
}
```


