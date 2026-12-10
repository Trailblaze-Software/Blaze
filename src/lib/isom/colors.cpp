#include "colors.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "lib/assert/assert.hpp"
#include "utilities/resources.hpp"

namespace {

// How CMYK colours look printed, worked out from an ICC profile of the printing
// condition: FOGRA39 (ISO 12647-2:2004, coated paper), the one the IOF's ISOM
// 2017-2 PDF is made for. The profile is basICColor's ISO Coated v2 300%
// (zlib licence, as Scribus ships it), unmodified in assets/colour; of the
// FOGRA39 profiles it is the closest to Fogra's measurements (FOGRA39L, mean
// dE2000 0.02). The IOF defines map colours in CMYK only; converting them
// straight (red = 1 - cyan, ...) treats the inks as perfect, and makes brown
// red, green neon and blue cyan.
//
// The conversion is relative colorimetric with black point compensation to
// sRGB, evaluated directly from the profile's tables as LittleCMS does (to
// within 0.1 of an 8-bit step).

using Values = std::array<double, 4>;

uint32_t big_endian(const std::string& icc, size_t at, int bytes) {
  Assert(at + bytes <= icc.size(), "the CMYK printing profile is cut short");
  uint32_t v = 0;
  for (int i = 0; i < bytes; i++) v = v << 8 | static_cast<unsigned char>(icc[at + i]);
  return v;
}

// An ICC lut8 or lut16 tag (mft1, mft2): a curve per input, a grid of outputs
// over the inputs, and a curve per output, all as 0..1.
class IccLut {
 public:
  IccLut(const std::string& icc, size_t at) : m_wide(icc.compare(at, 4, "mft2") == 0) {
    const bool wide = m_wide;
    Assert(wide || icc.compare(at, 4, "mft1") == 0, "ICC tag is not a lut8 or lut16");
    m_inputs = big_endian(icc, at + 8, 1);
    m_outputs = big_endian(icc, at + 9, 1);
    m_grid = big_endian(icc, at + 10, 1);
    Assert(m_inputs >= 3 && m_inputs <= 4 && m_outputs <= 4 && m_grid >= 2,
           "unsupported ICC lut shape");
    const size_t in_entries = wide ? big_endian(icc, at + 48, 2) : 256,
                 out_entries = wide ? big_endian(icc, at + 50, 2) : 256;
    size_t p = at + (wide ? 52 : 48);
    const auto read = [&](size_t n) {
      std::vector<double> v(n);
      for (double& x : v) {
        x = wide ? big_endian(icc, p, 2) / 65535.0 : big_endian(icc, p, 1) / 255.0;
        p += wide ? 2 : 1;
      }
      return v;
    };
    for (int i = 0; i < m_inputs; i++) m_in.push_back(read(in_entries));
    m_table = read(m_outputs * static_cast<size_t>(std::pow(m_grid, m_inputs)));
    for (int o = 0; o < m_outputs; o++) m_out.push_back(read(out_entries));
  }

  // A lut16 (ICC v2 encoding) rather than a lut8.
  bool wide() const { return m_wide; }

  Values operator()(Values x) const {
    for (int i = 0; i < m_inputs; i++) x[i] = curve(m_in[i], x[i]);
    Values y;
    if (m_inputs == 3) {
      y = tetrahedral(0, &x[0]);
    } else {  // Linear along the first input, tetrahedral in the others.
      const auto [k, t] = cell(m_grid, x[0]);
      const size_t slice = static_cast<size_t>(m_grid) * m_grid * m_grid;
      const Values a = tetrahedral(k * slice, &x[1]), b = tetrahedral((k + 1) * slice, &x[1]);
      for (int o = 0; o < m_outputs; o++) y[o] = a[o] + t * (b[o] - a[o]);
    }
    for (int o = 0; o < m_outputs; o++) y[o] = curve(m_out[o], y[o]);
    return y;
  }

 private:
  bool m_wide;
  int m_inputs, m_outputs, m_grid;
  std::vector<std::vector<double>> m_in, m_out;
  std::vector<double> m_table;  // first input slowest

  // The cell of `n` points that `v` (0..1) falls in, and how far along it.
  static std::pair<int, double> cell(int n, double v) {
    const double at = std::clamp(v, 0.0, 1.0) * (n - 1);
    const int i = std::min(static_cast<int>(at), n - 2);
    return {i, at - i};
  }

  static double curve(const std::vector<double>& t, double v) {
    const auto [i, f] = cell(static_cast<int>(t.size()), v);
    return t[i] + f * (t[i + 1] - t[i]);
  }

  // Over the last three inputs, from grid point `base` on: from the cell's
  // corner, one step along each input, the largest fraction first.
  Values tetrahedral(size_t base, const double* x) const {
    std::array<int, 3> lo, order = {0, 1, 2}, step = {0, 0, 0};
    std::array<double, 3> f;
    for (int d = 0; d < 3; d++) std::tie(lo[d], f[d]) = cell(m_grid, x[d]);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return f[a] > f[b]; });
    const auto corner = [&] {
      const size_t i = base +
                       (static_cast<size_t>(lo[0] + step[0]) * m_grid + lo[1] + step[1]) * m_grid +
                       lo[2] + step[2];
      return &m_table[i * m_outputs];
    };
    const double* from = corner();
    Values y;
    std::copy(from, from + m_outputs, y.begin());
    for (const int d : order) {
      step[d] = 1;
      const double* to = corner();
      for (int o = 0; o < m_outputs; o++) y[o] += f[d] * (to[o] - from[o]);
      from = to;
    }
    return y;
  }
};

constexpr std::array<double, 3> D50 = {0.9642, 1.0, 0.8249};

std::array<double, 3> xyz_from_lab(double l, double a, double b) {
  const double fy = (l + 16) / 116, f[3] = {fy + a / 500, fy, fy - b / 200};
  std::array<double, 3> xyz;
  for (int i = 0; i < 3; i++) {
    const double t = f[i];
    xyz[i] = D50[i] * (t > 6.0 / 29 ? t * t * t : 3 * std::pow(6.0 / 29, 2) * (t - 4.0 / 29));
  }
  return xyz;
}

class Printing {
 public:
  Printing() {
    const fs::path path = AssetRetriever::get_asset("colour/ISOcoated_v2_300_bas.icc");
    std::ifstream in(path, std::ios::binary);
    const std::string icc((std::istreambuf_iterator<char>(in)), {});
    Assert(icc.size() > 132 && icc.compare(16, 8, "CMYKLab ") == 0,
           path.string() + " is missing or not a CMYK printing profile");
    const auto tag = [&](const char* name) {
      for (uint32_t i = 0, n = big_endian(icc, 128, 4); i < n; i++) {
        if (icc.compare(132 + 12 * i, 4, name) == 0) return big_endian(icc, 136 + 12 * i, 4);
      }
      Assert(false, path.string() + " has no " + name + " tag");
      return 0u;
    };
    Assert(icc.compare(tag("A2B1"), 4, "mft2") == 0, "the A2B1 tag is not a lut16");
    m_to_lab = std::make_unique<IccLut>(icc, tag("A2B1"));  // relative colorimetric
    // The black point, as LittleCMS finds it for a CMYK printer and relative
    // colorimetric: L* 0 printed with the perceptual table (B2A0), measured back,
    // made neutral and at most L* 50.
    const IccLut from_lab(icc, tag("B2A0"));
    const double zero = from_lab.wide() ? 0x8000 / 65535.0 : 128 / 255.0;  // a*, b* 0
    m_black = xyz_from_lab(std::min(lab(from_lab({0, zero, zero}))[0], 50.0), 0, 0);
  }

  RGBColor operator()(const CMYKColor& cmyk) const {
    const auto [l, a, b] = lab({cmyk.getCyan() / 100.0, cmyk.getMagenta() / 100.0,
                                cmyk.getYellow() / 100.0, cmyk.getBlack() / 100.0});
    std::array<double, 3> xyz = xyz_from_lab(l, a, b);
    // Black point compensation: the profile's black to XYZ 0, white kept.
    for (int i = 0; i < 3; i++) xyz[i] = D50[i] * (xyz[i] - m_black[i]) / (D50[i] - m_black[i]);
    // To sRGB: its primaries and D65 white, Bradford-adapted to D50 (as LittleCMS
    // builds it), inverted; then its tone curve.
    static constexpr double to_rgb[3][3] = {{3.1341863642, -1.6172089590, -0.4906940640},
                                            {-0.9787485042, 1.9161300968, 0.0334333992},
                                            {0.0719639278, -0.2289938735, 1.4057537329}};
    std::array<unsigned char, 3> rgb;
    for (int c = 0; c < 3; c++) {
      const double v = std::clamp(
          to_rgb[c][0] * xyz[0] + to_rgb[c][1] * xyz[1] + to_rgb[c][2] * xyz[2], 0.0, 1.0);
      const double encoded = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
      rgb[c] = static_cast<unsigned char>(std::lround(255 * encoded));
    }
    return RGBColor(rgb[0], rgb[1], rgb[2]);
  }

 private:
  std::unique_ptr<IccLut> m_to_lab;
  std::array<double, 3> m_black;

  // CMYK (0..1) to L*a*b* through the lut16, whose Lab is ICC v2's (0xFF00 = 100).
  std::array<double, 3> lab(const Values& cmyk) const {
    const Values v = (*m_to_lab)(cmyk);
    const double s = 65535.0 / 65280;
    return {v[0] * s * 100, v[1] * s * 255 - 128, v[2] * s * 255 - 128};
  }
};

RGBColor printed(const CMYKColor& cmyk) {
  static const Printing printing;
  return printing(cmyk);
}

}  // namespace

RGBColor RGBColor::FromCMYK(const CMYKColor& cmyk) {
  // Images convert every pixel, but use few colours.
  thread_local std::unordered_map<uint32_t, RGBColor> seen;
  const uint32_t key = (uint32_t(cmyk.getCyan()) << 24) | (uint32_t(cmyk.getMagenta()) << 16) |
                       (uint32_t(cmyk.getYellow()) << 8) | uint32_t(cmyk.getBlack());
  const auto it = seen.find(key);
  if (it != seen.end()) return it->second;
  if (seen.size() >= 1 << 16) seen.clear();
  return seen.emplace(key, printed(cmyk)).first->second;
}

RGBColor::RGBColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a)
    : m_data{{r, g, b, a}} {
  for (auto i : m_data) {
    Assert(i >= 0 && i <= 255, "Invalid color value");
  }
}

CMYKColor::CMYKColor(unsigned char c, unsigned char m, unsigned char y, unsigned char k)
    : m_data{{c, m, y, k}} {
  for (auto i : m_data) {
    Assert(i >= 0 && i <= 100, "Invalid color value");
  }
}
CMYKColor CMYKColor::FromRGB(const RGBColor& rgb) {
  // The inks that print closest to `rgb` (the inverse of FromCMYK), using less
  // ink where colours print alike: the nearest of every 10% of each ink, then
  // each ink nudged while it gets closer.
  const auto cost = [&](const std::array<int, 4>& inks) {
    const RGBColor p = printed(CMYKColor(inks[0], inks[1], inks[2], inks[3]));
    double cost = 0.05 * (inks[0] + inks[1] + inks[2] + inks[3]);
    for (int ch = 0; ch < 3; ch++) cost += std::pow(p[ch] - rgb[ch], 2);
    return cost;
  };
  std::array<int, 4> best{}, inks;
  double least = cost(best);
  for (int i = 0; i < 11 * 11 * 11 * 11; i++) {
    for (int d = 0, rest = i; d < 4; d++, rest /= 11) inks[3 - d] = 10 * (rest % 11);
    if (const double c = cost(inks); c < least) least = c, best = inks;
  }
  for (const int step : {5, 2, 1}) {
    for (bool closer = true; closer;) {
      closer = false;
      for (int d = 0; d < 4; d++) {
        for (const int sign : {-1, 1}) {
          inks = best;
          inks[d] = std::clamp(inks[d] + sign * step, 0, 100);
          if (const double c = cost(inks); c < least) least = c, best = inks, closer = true;
        }
      }
    }
  }
  return CMYKColor(best[0], best[1], best[2], best[3]);
}
CMYKColor RGBColor::toCMYK() const { return CMYKColor::FromRGB(*this); }

std::map<std::string, ColorVariant> COLOR_MAP;
