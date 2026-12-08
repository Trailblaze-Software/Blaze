"""The plugin's World Magnetic Model against NOAA's test values: the same file
(src/lib/io/tests/WMM2025_TestValues.txt) Blaze's C++ implementation is tested with."""

import datetime
import importlib.util
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("wmm", REPO / "qgis_plugin" / "blaze_loader" / "wmm.py")
assert _spec and _spec.loader
wmm = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(wmm)

TEST_VALUES = REPO / "src" / "lib" / "io" / "tests" / "WMM2025_TestValues.txt"


def test_matches_noaa_test_values():
    model = wmm.load_model()
    assert model.name == "WMM-2025"
    points = 0
    for line in TEST_VALUES.read_text().splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        # Decimal year, height above the WGS 84 ellipsoid (km), latitude, longitude,
        # declination (degrees, 2 dp), inclination, H, X, Y, Z (nT), ...
        year, height, lat, lon, declination, _, _, x, y, z = map(float, line.split()[:10])
        assert model.field(lat, lon, height, year) == pytest.approx((x, y, z), abs=0.01), line
        assert model.declination(lat, lon, height, year) == pytest.approx(declination, abs=0.005), line
        points += 1
    assert points == 100


def test_rejects_other_files():
    with pytest.raises(ValueError):
        wmm.Model(TEST_VALUES)


def test_decimal_year():
    assert wmm.decimal_year(datetime.date(2025, 1, 1)) == 2025.0
    assert wmm.decimal_year(datetime.date(2025, 7, 2)) == 2025 + 182 / 365
    assert wmm.decimal_year(datetime.date(2028, 12, 31)) == 2028 + 365 / 366  # leap year


def test_plugin_declination(cqp_module):
    """create_qgis_project loads wmm.py from its own directory: south-east
    Australia's declination is about 12.6 degrees east."""
    assert 11 < cqp_module.get_magnetic_declination(149.1, -35.3) < 14
