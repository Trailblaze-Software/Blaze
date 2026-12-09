"""Magnetic declination from the World Magnetic Model (NOAA NCEI and the British
Geological Survey, public domain; https://www.ncei.noaa.gov/products/world-magnetic-model),
following its technical report.

The coefficients are NOAA's WMM.COF, unmodified: assets/wmm/WMM.COF, which Blaze
(src/lib/io/wmm.hpp) reads too, packaged next to this file by package_plugin.py.
A model is valid for five years from its epoch: for the next, replace WMM.COF.
"""

import datetime
import math
from pathlib import Path

DEGREE = 12
_HERE = Path(__file__).resolve().parent
# Packaged plugin, then a source checkout.
COF_PATHS = (_HERE / "WMM.COF", _HERE.parent.parent / "assets" / "wmm" / "WMM.COF")


class Model:
    """A WMM.COF file: a header "epoch name date", then "n m g h g_dot h_dot" for
    every degree and order, ended by a line of 9s."""

    def __init__(self, path):
        lines = Path(path).read_text().splitlines()
        head = lines[0].split() if lines else []
        try:
            self.epoch, self.name = float(head[0]), head[1]  # valid until epoch + 5
        except (IndexError, ValueError):
            raise ValueError(f"{path}: not a WMM coefficient file") from None
        # Gauss coefficients (nT) and their rates of change (nT per year), by degree n and order m.
        self.g, self.h, self.g_dot, self.h_dot = ([[0.0] * (DEGREE + 1) for _ in range(DEGREE + 1)] for _ in range(4))
        rows = 0
        for line in lines[1:]:
            v = line.split()
            if len(v) != 6:
                break  # the line of 9s
            n, m = int(v[0]), int(v[1])
            if not (1 <= n <= DEGREE and 0 <= m <= n):
                raise ValueError(f"{path}: degree {n}, order {m}")
            self.g[n][m], self.h[n][m], self.g_dot[n][m], self.h_dot[n][m] = map(float, v[2:])
            rows += 1
        if rows != DEGREE * (DEGREE + 3) // 2:
            raise ValueError(f"{path}: not a degree-{DEGREE} WMM coefficient file")

    def field(self, lat_deg, lon_deg, height_km, year):
        """(north, east, down) in nT at a WGS 84 latitude and longitude (degrees) and
        height above the ellipsoid (km), at a decimal year."""
        n_max = DEGREE
        a, f, re = 6378.137, 1 / 298.257223563, 6371.2  # WGS 84 (km), geomagnetic reference radius
        e2 = f * (2 - f)
        # Geodetic to geocentric spherical coordinates.
        phi, lam = math.radians(lat_deg), math.radians(lon_deg)
        rc = a / math.sqrt(1 - e2 * math.sin(phi) ** 2)
        p = (rc + height_km) * math.cos(phi)
        z = (rc * (1 - e2) + height_km) * math.sin(phi)
        r = math.hypot(p, z)
        phi_c = math.asin(z / r)
        # Associated Legendre functions of the geocentric colatitude (Gauss normalised)
        # and their derivatives, with the factors that make them Schmidt semi-normalised.
        ct, st = math.sin(phi_c), math.cos(phi_c)
        P, dP, S = ([[0.0] * (n_max + 1) for _ in range(n_max + 1)] for _ in range(3))
        P[0][0] = S[0][0] = 1.0
        for n in range(1, n_max + 1):
            S[n][0] = S[n - 1][0] * (2 * n - 1) / n
            for m in range(n + 1):
                if m > 0:
                    S[n][m] = S[n][m - 1] * math.sqrt((n - m + 1) * (2.0 if m == 1 else 1.0) / (n + m))
                if m == n:
                    P[n][m] = st * P[n - 1][m - 1]
                    dP[n][m] = st * dP[n - 1][m - 1] + ct * P[n - 1][m - 1]
                else:
                    P[n][m] = ct * P[n - 1][m]
                    dP[n][m] = ct * dP[n - 1][m] - st * P[n - 1][m]
                    if n > 1:
                        k = ((n - 1) ** 2 - m * m) / ((2 * n - 1) * (2 * n - 3))
                        P[n][m] -= k * P[n - 2][m]
                        dP[n][m] -= k * dP[n - 2][m]
        # The field in geocentric components.
        dt = year - self.epoch
        x = y = down = 0.0
        for n in range(1, n_max + 1):
            ar = (re / r) ** (n + 2)
            for m in range(n + 1):
                g = (self.g[n][m] + dt * self.g_dot[n][m]) * S[n][m]
                h = (self.h[n][m] + dt * self.h_dot[n][m]) * S[n][m]
                cm, sm = math.cos(m * lam), math.sin(m * lam)
                x += ar * (g * cm + h * sm) * dP[n][m]
                y += ar * m * (g * sm - h * cm) * P[n][m] / st
                down -= (n + 1) * ar * (g * cm + h * sm) * P[n][m]
        # Rotated to geodetic north and down.
        psi = phi_c - phi
        return x * math.cos(psi) - down * math.sin(psi), y, x * math.sin(psi) + down * math.cos(psi)

    def declination(self, lat_deg, lon_deg, height_km, year):
        """The angle from true north to magnetic north (degrees, east positive)."""
        x, y, _ = self.field(lat_deg, lon_deg, height_km, year)
        return math.degrees(math.atan2(y, x))


def load_model():
    """The model in the first of COF_PATHS that exists."""
    for path in COF_PATHS:
        if path.exists():
            return Model(path)
    raise FileNotFoundError("WMM.COF not found in " + ", ".join(str(p) for p in COF_PATHS))


def decimal_year(date):
    """A date as the model's decimal year (1 January is .0)."""
    start = datetime.date(date.year, 1, 1)
    return date.year + (date - start).days / (datetime.date(date.year + 1, 1, 1) - start).days
