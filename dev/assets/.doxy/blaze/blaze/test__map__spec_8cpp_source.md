

# File test\_map\_spec.cpp

[**File List**](files.md) **>** [**isom**](dir_95e71238802b7f0c2279a9a971eb5146.md) **>** [**tests**](dir_fd4bfd50a894f2f8cc4c88d12f7e8a3a.md) **>** [**test\_map\_spec.cpp**](test__map__spec_8cpp.md)

[Go to the documentation of this file](test__map__spec_8cpp.md)


```C++
#include <gtest/gtest.h>

#include "isom/map_spec.hpp"

TEST(MapSpec, SymbolCodeForLayer) {
  EXPECT_EQ(symbol_code_for_layer("101_Contour", MapSpec::ISOM), "101");
  EXPECT_EQ(symbol_code_for_layer("405_Forest", MapSpec::ISOM), "405");
  EXPECT_EQ(symbol_code_for_layer("301.1_Lake", MapSpec::ISOM), "301.1");
  EXPECT_EQ(symbol_code_for_layer("410", MapSpec::ISOM), "410");
  EXPECT_EQ(symbol_code_for_layer("streams", MapSpec::ISOM), "304");
  EXPECT_EQ(symbol_code_for_layer("streams", MapSpec::ISSprOM), "305");  // ISSprOM has no 304
  EXPECT_EQ(symbol_code_for_layer("405_Forest", MapSpec::ISSprOM), "405");
  EXPECT_EQ(symbol_code_for_layer("Contour", MapSpec::ISOM), std::nullopt);
  EXPECT_EQ(symbol_code_for_layer("1010_Thing", MapSpec::ISOM), std::nullopt);
  EXPECT_EQ(symbol_code_for_layer("405Forest", MapSpec::ISOM), std::nullopt);
}
```


