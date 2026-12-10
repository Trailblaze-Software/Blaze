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
  // Slope lines on index contours: ISSprOM's 102.2 is the contour value.
  EXPECT_EQ(symbol_code_for_layer("102.2_Slope_Line_Index", MapSpec::ISOM), "102.2");
  EXPECT_EQ(symbol_code_for_layer("102.1_Slope_Line_Index", MapSpec::ISSprOM), "102.1");
  EXPECT_EQ(symbol_code_for_layer("101.1_Slope_Line", MapSpec::ISSprOM), "101.1");
}
