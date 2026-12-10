#include <gtest/gtest.h>

#include "isom/colors.hpp"

// =============================================================================
// RGBColor tests
// =============================================================================

TEST(RGBColor, Construction) {
  RGBColor c(128, 64, 32);
  EXPECT_EQ(c.getRed(), 128);
  EXPECT_EQ(c.getGreen(), 64);
  EXPECT_EQ(c.getBlue(), 32);
  EXPECT_EQ(c.getAlpha(), 255);  // Default alpha
}

TEST(RGBColor, ConstructionWithAlpha) {
  RGBColor c(128, 64, 32, 100);
  EXPECT_EQ(c.getRed(), 128);
  EXPECT_EQ(c.getGreen(), 64);
  EXPECT_EQ(c.getBlue(), 32);
  EXPECT_EQ(c.getAlpha(), 100);
}

TEST(RGBColor, DefaultConstruction) {
  RGBColor c;
  EXPECT_EQ(c.getRed(), 0);
  EXPECT_EQ(c.getGreen(), 0);
  EXPECT_EQ(c.getBlue(), 0);
  EXPECT_EQ(c.getAlpha(), 0);
}

TEST(RGBColor, IndexOperator) {
  RGBColor c(10, 20, 30, 40);
  EXPECT_EQ(c[0], 10);
  EXPECT_EQ(c[1], 20);
  EXPECT_EQ(c[2], 30);
  EXPECT_EQ(c[3], 40);
}

// =============================================================================
// CMYKColor tests
// =============================================================================

TEST(CMYKColor, Construction) {
  CMYKColor c(50, 30, 20, 10);
  EXPECT_EQ(c.getCyan(), 50);
  EXPECT_EQ(c.getMagenta(), 30);
  EXPECT_EQ(c.getYellow(), 20);
  EXPECT_EQ(c.getBlack(), 10);
}

TEST(CMYKColor, DefaultConstruction) {
  CMYKColor c;
  EXPECT_EQ(c.getCyan(), 0);
  EXPECT_EQ(c.getMagenta(), 0);
  EXPECT_EQ(c.getYellow(), 0);
  EXPECT_EQ(c.getBlack(), 0);
}

TEST(CMYKColor, Addition) {
  CMYKColor a(30, 20, 10, 5);
  CMYKColor b(40, 50, 60, 70);
  CMYKColor result = a + b;
  EXPECT_EQ(result.getCyan(), 70);
  EXPECT_EQ(result.getMagenta(), 70);
  EXPECT_EQ(result.getYellow(), 70);
  EXPECT_EQ(result.getBlack(), 75);
}

TEST(CMYKColor, AdditionClamping) {
  CMYKColor a(80, 80, 80, 80);
  CMYKColor b(30, 30, 30, 30);
  CMYKColor result = a + b;
  // Should be clamped to 100
  EXPECT_EQ(result.getCyan(), 100);
  EXPECT_EQ(result.getMagenta(), 100);
  EXPECT_EQ(result.getYellow(), 100);
  EXPECT_EQ(result.getBlack(), 100);
}

TEST(CMYKColor, Multiply) {
  CMYKColor c(50, 40, 30, 20);
  CMYKColor result = c * 0.5;
  EXPECT_EQ(result.getCyan(), 25);
  EXPECT_EQ(result.getMagenta(), 20);
  EXPECT_EQ(result.getYellow(), 15);
  EXPECT_EQ(result.getBlack(), 10);
}

// =============================================================================
// CMYK <-> RGB conversion tests
// =============================================================================

// CMYK shows as it prints (assets/colour/ISOcoated_v2_300_bas.icc, FOGRA39,
// relative colorimetric with black point compensation): no ink is paper white,
// and the IOF colours look as they do on paper, not as the inks' complements
// (brown red, green neon, blue cyan). The values are LittleCMS 2's, evaluating
// the profile without its precalculated shortcut (cmsFLAGS_NOOPTIMIZE), rounded.
TEST(ColorConversion, CMYKToRGBIsAsPrinted) {
  struct Case {
    CMYKColor cmyk;
    int r, g, b;
  };
  for (const Case& c : {Case{CMYKColor(0, 0, 0, 0), 255, 255, 255},
                        Case{CMYKColor(25, 75, 100, 0), 194, 86, 24},   // brown
                        Case{CMYKColor(10, 35, 50, 0), 230, 178, 134},  // brown 50%
                        Case{CMYKColor(100, 0, 0, 0), 0, 158, 227},     // blue
                        Case{CMYKColor(80, 0, 100, 0), 4, 165, 53},     // green
                        Case{CMYKColor(24, 0, 30, 0), 207, 229, 196},   // green 30%
                        Case{CMYKColor(0, 27, 79, 0), 252, 194, 69},    // yellow
                        Case{CMYKColor(0, 14, 40, 0), 255, 224, 169},   // yellow 50%
                        Case{CMYKColor(0, 0, 0, 100), 24, 23, 21},      // black
                        Case{CMYKColor(35, 85, 0, 0), 176, 63, 144},    // purple
                        Case{CMYKColor(100, 0, 80, 30), 0, 118, 73},    // dark green
                        Case{CMYKColor(38, 27, 100, 0), 177, 166, 22},  // olive green
                        Case{CMYKColor(50, 40, 40, 60), 77, 78, 77},
                        Case{CMYKColor(100, 100, 100, 100), 0, 0, 0}}) {
    SCOPED_TRACE(::testing::PrintToString(c.cmyk));
    const RGBColor rgb = c.cmyk.toRGB();
    // 1 for rounding: the two agree to within 0.1 before it.
    EXPECT_NEAR(rgb.getRed(), c.r, 1);
    EXPECT_NEAR(rgb.getGreen(), c.g, 1);
    EXPECT_NEAR(rgb.getBlue(), c.b, 1);
  }
}

TEST(ColorConversion, RGBToCMYKPrintsAsTheRGB) {
  for (const CMYKColor& ink :
       {CMYKColor(25, 75, 100, 0), CMYKColor(10, 35, 50, 0), CMYKColor(100, 0, 80, 30),
        CMYKColor(35, 85, 0, 0), CMYKColor(0, 0, 0, 20), CMYKColor(38, 27, 100, 0)}) {
    SCOPED_TRACE(::testing::PrintToString(ink));
    const RGBColor shown = ink.toRGB(), back = shown.toCMYK().toRGB();
    EXPECT_NEAR(back.getRed(), shown.getRed(), 2);
    EXPECT_NEAR(back.getGreen(), shown.getGreen(), 2);
    EXPECT_NEAR(back.getBlue(), shown.getBlue(), 2);
  }
}

TEST(ColorConversion, TintsRound) {
  // ISOM 403 rough open land, yellow 50%: 13.5% magenta and 39.5% yellow.
  const CMYKColor half = CMYKColor(0, 27, 79, 0) * 0.5;
  EXPECT_EQ(half.getMagenta(), 14);
  EXPECT_EQ(half.getYellow(), 40);
  const CMYKColor green30 = CMYKColor(80, 0, 100, 0) * 0.3;  // ISOM 406
  EXPECT_EQ(green30.getCyan(), 24);
  EXPECT_EQ(green30.getYellow(), 30);
}

TEST(ColorConversion, RGBToCMYK_White) {
  RGBColor rgb(255, 255, 255);
  CMYKColor cmyk = rgb.toCMYK();
  EXPECT_EQ(cmyk.getCyan(), 0);
  EXPECT_EQ(cmyk.getMagenta(), 0);
  EXPECT_EQ(cmyk.getYellow(), 0);
  EXPECT_EQ(cmyk.getBlack(), 0);
}

TEST(ColorConversion, RoundTripRGBToCMYKToRGB) {
  // A colour ink can print (bright purples, say, it cannot): its inks print as it.
  RGBColor original(150, 100, 60);
  CMYKColor cmyk = original.toCMYK();
  RGBColor back = cmyk.toRGB();
  EXPECT_NEAR(back.getRed(), original.getRed(), 3);
  EXPECT_NEAR(back.getGreen(), original.getGreen(), 3);
  EXPECT_NEAR(back.getBlue(), original.getBlue(), 3);
}

// =============================================================================
// ColorVariant helper tests
// =============================================================================

TEST(ColorVariant, ToRGB) {
  ColorVariant cv_rgb = RGBColor(100, 200, 50);
  RGBColor rgb = to_rgb(cv_rgb);
  EXPECT_EQ(rgb.getRed(), 100);
  EXPECT_EQ(rgb.getGreen(), 200);
  EXPECT_EQ(rgb.getBlue(), 50);

  ColorVariant cv_cmyk = CMYKColor(0, 0, 0, 0);
  RGBColor rgb_from_cmyk = to_rgb(cv_cmyk);
  EXPECT_EQ(rgb_from_cmyk.getRed(), 255);
  EXPECT_EQ(rgb_from_cmyk.getGreen(), 255);
  EXPECT_EQ(rgb_from_cmyk.getBlue(), 255);
}

TEST(ColorVariant, ToCMYK) {
  ColorVariant cv_cmyk = CMYKColor(50, 30, 20, 10);
  CMYKColor cmyk = to_cmyk(cv_cmyk);
  EXPECT_EQ(cmyk.getCyan(), 50);
  EXPECT_EQ(cmyk.getMagenta(), 30);
  EXPECT_EQ(cmyk.getYellow(), 20);
  EXPECT_EQ(cmyk.getBlack(), 10);
}
