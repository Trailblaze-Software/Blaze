

# File wmm.hpp

[**File List**](files.md) **>** [**io**](dir_65bc51589f8002bfcb72faf47ab41180.md) **>** [**wmm.hpp**](wmm_8hpp.md)

[Go to the documentation of this file](wmm_8hpp.md)


```C++
#pragma once

// Magnetic declination from the World Magnetic Model (NOAA NCEI and the British
// Geological Survey, public domain; https://www.ncei.noaa.gov/products/world-magnetic-model),
// following its technical report. The coefficients are NOAA's WMM.COF, unmodified,
// in assets/wmm; the QGIS plugin (qgis_plugin/blaze_loader/wmm.py) reads the same
// file. A model is valid for five years from its epoch: for the next, replace WMM.COF.

#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>

#include "utilities/filesystem.hpp"

namespace wmm {

constexpr int DEGREE = 12;

struct Model {
  std::string name;  // e.g. "WMM-2025"
  double epoch = 0;  // decimal year; valid until epoch + 5
  // Gauss coefficients (nT) and their rates of change (nT per year), by degree n and order m.
  double g[DEGREE + 1][DEGREE + 1] = {}, h[DEGREE + 1][DEGREE + 1] = {};
  double g_dot[DEGREE + 1][DEGREE + 1] = {}, h_dot[DEGREE + 1][DEGREE + 1] = {};
};

// A WMM.COF file: a header "epoch name date", then "n m g h g_dot h_dot" for
// every degree and order, ended by a line of 9s. nullopt if it is not one.
inline std::optional<Model> read_model(const fs::path& path) {
  std::ifstream in(path);
  Model model;
  std::string line;
  if (!std::getline(in, line) || !(std::istringstream(line) >> model.epoch >> model.name)) {
    return std::nullopt;
  }
  int rows = 0;
  while (std::getline(in, line)) {
    std::istringstream row(line);
    int n, m;
    double g, h, g_dot, h_dot;
    if (!(row >> n >> m >> g >> h >> g_dot >> h_dot)) break;  // the line of 9s
    if (n < 1 || n > DEGREE || m < 0 || m > n) return std::nullopt;
    model.g[n][m] = g;
    model.h[n][m] = h;
    model.g_dot[n][m] = g_dot;
    model.h_dot[n][m] = h_dot;
    rows++;
  }
  if (rows != DEGREE * (DEGREE + 3) / 2) return std::nullopt;
  return model;
}

// The main field in nT: north, east and down.
struct Field {
  double x, y, z;
};

// The field at a WGS 84 latitude and longitude (degrees) and height above the
// ellipsoid (km), at a decimal year.
inline Field field(const Model& model, double lat_deg, double lon_deg, double height_km,
                   double year) {
  constexpr int N = DEGREE;
  constexpr double A = 6378.137, F = 1 / 298.257223563, E2 = F * (2 - F);  // WGS 84, km
  constexpr double RE = 6371.2;  // geomagnetic reference radius, km
  constexpr double RAD = std::numbers::pi / 180;
  // Geodetic to geocentric spherical coordinates.
  const double phi = lat_deg * RAD, lambda = lon_deg * RAD;
  const double rc = A / std::sqrt(1 - E2 * std::sin(phi) * std::sin(phi));
  const double p = (rc + height_km) * std::cos(phi);
  const double z = (rc * (1 - E2) + height_km) * std::sin(phi);
  const double r = std::hypot(p, z);
  const double phi_c = std::asin(z / r);
  // Associated Legendre functions of the geocentric colatitude (Gauss normalised)
  // and their derivatives, with the factors that make them Schmidt semi-normalised.
  const double ct = std::sin(phi_c), st = std::cos(phi_c);
  double P[N + 1][N + 1] = {}, dP[N + 1][N + 1] = {}, S[N + 1][N + 1] = {};
  P[0][0] = S[0][0] = 1;
  for (int n = 1; n <= N; n++) {
    S[n][0] = S[n - 1][0] * (2 * n - 1) / n;
    for (int m = 0; m <= n; m++) {
      if (m > 0) S[n][m] = S[n][m - 1] * std::sqrt((n - m + 1) * (m == 1 ? 2.0 : 1.0) / (n + m));
      if (m == n) {
        P[n][m] = st * P[n - 1][m - 1];
        dP[n][m] = st * dP[n - 1][m - 1] + ct * P[n - 1][m - 1];
      } else {
        P[n][m] = ct * P[n - 1][m];
        dP[n][m] = ct * dP[n - 1][m] - st * P[n - 1][m];
        if (n > 1) {
          const double k = double((n - 1) * (n - 1) - m * m) / ((2 * n - 1) * (2 * n - 3));
          P[n][m] -= k * P[n - 2][m];
          dP[n][m] -= k * dP[n - 2][m];
        }
      }
    }
  }
  // The field in geocentric components.
  const double dt = year - model.epoch;
  double x = 0, y = 0, down = 0;
  for (int n = 1; n <= N; n++) {
    const double ar = std::pow(RE / r, n + 2);
    for (int m = 0; m <= n; m++) {
      const double g = (model.g[n][m] + dt * model.g_dot[n][m]) * S[n][m];
      const double h = (model.h[n][m] + dt * model.h_dot[n][m]) * S[n][m];
      const double cm = std::cos(m * lambda), sm = std::sin(m * lambda);
      x += ar * (g * cm + h * sm) * dP[n][m];
      y += ar * m * (g * sm - h * cm) * P[n][m] / st;
      down -= (n + 1) * ar * (g * cm + h * sm) * P[n][m];
    }
  }
  // Rotated to geodetic north and down.
  const double psi = phi_c - phi;
  return {x * std::cos(psi) - down * std::sin(psi), y, x * std::sin(psi) + down * std::cos(psi)};
}

// The angle from true north to magnetic north (degrees, east positive).
inline double declination(const Model& model, double lat_deg, double lon_deg, double height_km,
                          double year) {
  const Field f = field(model, lat_deg, lon_deg, height_km, year);
  return std::atan2(f.y, f.x) * 180 / std::numbers::pi;
}

// A date as the model's decimal year (1 January is .0).
inline double decimal_year(std::chrono::year_month_day date) {
  using namespace std::chrono;
  const sys_days start{date.year() / January / 1}, next{(date.year() + years{1}) / January / 1};
  return static_cast<int>(date.year()) +
         static_cast<double>((sys_days{date} - start).count()) / (next - start).count();
}

}  // namespace wmm
```


