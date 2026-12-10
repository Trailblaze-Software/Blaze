#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <numbers>
#include <set>
#include <vector>

#include "config_input/config_input.hpp"
#include "contour/contour.hpp"
#include "contour/contour_gen.hpp"
#include "contour/form_lines.hpp"
#include "contour/slope_lines.hpp"
#include "isom/colors.hpp"
#include "lib/grid/grid.hpp"
#include "utilities/progress_tracker.hpp"

namespace {

using Point = Coordinate2D<double>;

// A DEM of `z(x, y)` over [0, width] x [0, height] at `res` metres.
GeoGrid<double> dem_of(double width, double height, double res,
                       const std::function<double(double, double)>& z) {
  const size_t w = static_cast<size_t>(width / res), h = static_cast<size_t>(height / res);
  GeoGrid<double> g(w, h, GeoTransform(0.0, height, res, -res), GeoProjection());
  for (size_t r = 0; r < h; r++) {
    for (size_t c = 0; c < w; c++) g[{c, r}] = z((c + 0.5) * res, height - (r + 0.5) * res);
  }
  return g;
}

ContourConfigs configs() {
  const RGBColor brown(0, 0, 0, 0);
  return ContourConfigs({{"formline", ContourConfig{2.5, 1, brown, 0.1}},
                         {"normal", ContourConfig{5.0, 1, brown, 0.14}},
                         {"index", ContourConfig{25.0, 1, brown, 0.25}}});
}

std::vector<Contour> form_lines_of(const std::vector<Contour>& contours) {
  std::vector<Contour> out;
  for (const Contour& c : contours) {
    if (form_lines::is_form_line(configs(), c.height())) out.push_back(c);
  }
  return out;
}

double length_of(const Contour& c) { return length_of(c.points()); }

// Contours at 5 m (x = 100) and 10 m (x = 200), but the ground rises steeply to
// 7.5 m by x = 120 and then gently: a terrace only the 7.5 m form line shows.
double terrace(double x, double) {
  if (x < 100) return 0.05 * x;
  if (x < 120) return 5 + 0.125 * (x - 100);
  if (x < 200) return 7.5 + 2.5 * (x - 120) / 80;
  return 10 + 0.05 * (x - 200);
}

// Never on a flat.
bool nowhere(const Point&) { return false; }

// A slope of 5 m per 100 m, rising to the east, with a gully cut into it around
// (160, 150) that bends the 7.5 m form line far up it and the contours either
// side barely.
double gully(double x, double y) {
  return 0.05 * x - 2.5 * std::exp(-std::pow((y - 150) / 20, 2) - std::pow((x - 160) / 30, 2));
}

}  // namespace

TEST(FormLines, DropsThoseMidwayBetweenContours) {
  // On an even slope every form line is an intermediate contour.
  const GeoGrid<double> dem = dem_of(600, 300, 5, [](double x, double) { return 0.05 * x; });
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  ASSERT_FALSE(form_lines_of(all).empty());
  const std::vector<Contour> kept =
      form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM);
  EXPECT_TRUE(form_lines_of(kept).empty());
  EXPECT_EQ(kept.size(), all.size() - form_lines_of(all).size());
}

TEST(FormLines, KeepsThemOnFlats) {
  // An even slope with contours 200 m apart (over 10 mm at 1:15 000): the form
  // lines midway stay, to show the ground, and a creek across doesn't cut them.
  const GeoGrid<double> dem = dem_of(600, 400, 5, [](double x, double) { return 0.025 * x; });
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  const std::vector<std::vector<Point>> creek = {{{600, 200}, {0, 200}}};
  const std::vector<Contour> kept =
      form_lines_of(form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM, creek));
  std::vector<const Contour*> at_7_5;
  for (const Contour& c : kept) {
    if (c.height() == 7.5) at_7_5.push_back(&c);
  }
  ASSERT_EQ(at_7_5.size(), 1u);
  EXPECT_GT(length_of(*at_7_5.front()), 200);
  const form_lines::Creeks creeks(creek);
  const std::vector<bool> crossed = creeks.crossed(at_7_5.front()->points(), false);
  EXPECT_EQ(std::count(crossed.begin(), crossed.end(), true), 1);
  // 100 m apart (an even slope of 0.05, DropsThoseMidwayBetweenContours): not a flat.
}

TEST(FormLines, KeepsATerrace) {
  const GeoGrid<double> dem = dem_of(400, 300, 5, terrace);
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  const std::vector<Contour> kept =
      form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM);
  std::set<double> heights;
  for (const Contour& c : form_lines_of(kept)) heights.insert(c.height());
  EXPECT_EQ(heights, std::set<double>{7.5});
  // In one piece, all but the ends: within 50 m of the edge of the data, the 10 m
  // contour 80 m away is out of reach and the terrace can't be told.
  const std::vector<Contour> form_lines = form_lines_of(kept);
  ASSERT_EQ(form_lines.size(), 1u);
  double min_y = 300, max_y = 0;
  for (const Point& p : form_lines[0].points()) {
    min_y = std::min(min_y, p.y());
    max_y = std::max(max_y, p.y());
  }
  EXPECT_LT(min_y, 50);
  EXPECT_GT(max_y, 250);
}

TEST(FormLines, OnlyOneBetweenNeighbouringContours) {
  // Form lines every 1.25 m between 5 m contours (x = 100 and 200). The ground
  // rises steeply to 8.75 m by x = 110: all three form lines show the step, the
  // 8.75 m one most, and only it is kept.
  const RGBColor brown(0, 0, 0, 0);
  const ContourConfigs fine({{"formline", ContourConfig{1.25, 1, brown, 0.1}},
                             {"normal", ContourConfig{5.0, 1, brown, 0.14}},
                             {"index", ContourConfig{25.0, 1, brown, 0.25}}});
  auto profile = [](double x, double) {
    if (x < 100) return 0.05 * x;
    if (x < 110) return 5 + 0.375 * (x - 100);
    if (x < 200) return 8.75 + 1.25 * (x - 110) / 90;
    return 10 + 0.05 * (x - 200);
  };
  const GeoGrid<double> dem = dem_of(400, 300, 2, profile);
  const std::vector<Contour> all = generate_contours(dem, fine, ProgressTracker());
  std::set<double> before, after;
  for (const Contour& c : all) {
    if (form_lines::is_form_line(fine, c.height())) before.insert(c.height());
  }
  EXPECT_EQ(before, (std::set<double>{1.25, 2.5, 3.75, 6.25, 7.5, 8.75, 11.25, 12.5, 13.75, 16.25,
                                      17.5, 18.75}));
  for (const Contour& c : form_lines::select_form_lines(all, fine, dem, MapSpec::ISOM)) {
    if (form_lines::is_form_line(fine, c.height())) after.insert(c.height());
  }
  EXPECT_EQ(after, std::set<double>{8.75});
}

TEST(FormLines, KeepsAReentrantWithEndsParallelToTheContours) {
  const GeoGrid<double> dem = dem_of(600, 300, 3, gully);
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  const std::vector<Contour> kept =
      form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM);
  const std::vector<Contour> form_lines = form_lines_of(kept);
  ASSERT_EQ(form_lines.size(), 1u);
  const Contour& f = form_lines[0];
  EXPECT_EQ(f.height(), 7.5);
  EXPECT_FALSE(f.is_loop());
  // Up the gully, and not the whole line (it runs y = 0 to 300).
  double max_x = 0;
  for (const Point& p : f.points()) max_x = std::max(max_x, p.x());
  EXPECT_GT(max_x, 175);
  EXPECT_LT(length_of(f), 250);
  // Two dashes and a gap at least: 4.2 mm at 1:15 000.
  EXPECT_GE(length_of(f), 63);
  // Each end midway between the contours (x = 100 and 200) and parallel to them.
  for (const bool front : {true, false}) {
    const auto& pts = f.points();
    const Point end = front ? pts.front() : pts.back();
    const Point next = front ? pts[std::min<size_t>(2, pts.size() - 1)]
                             : pts[pts.size() - 1 - std::min<size_t>(2, pts.size() - 1)];
    EXPECT_NEAR(end.x(), 150, 12) << (front ? "front" : "back");
    const Point d = next - end;
    EXPECT_GT(std::abs(d.y()) / d.magnitude(), std::cos(25 * std::numbers::pi / 180))
        << (front ? "front" : "back");
  }
}

TEST(FormLines, LeavesAGullyWithACreekToTheCreek) {
  const GeoGrid<double> dem = dem_of(600, 300, 3, gully);
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  // A creek down the gully.
  const std::vector<std::vector<Point>> creek = {{{300, 150}, {200, 151}, {0, 150}}};
  EXPECT_TRUE(
      form_lines_of(form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM, creek))
          .empty());
  // One somewhere else doesn't count.
  const std::vector<std::vector<Point>> elsewhere = {{{300, 40}, {0, 40}}};
  EXPECT_EQ(
      form_lines_of(form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM, elsewhere))
          .size(),
      1u);
}

TEST(FormLines, CutAtACreekAndKeptWhereStillWorthIt) {
  // The terrace: a creek across the form line cuts it in two, each still showing
  // the terrace; one beside it changes nothing.
  const GeoGrid<double> dem = dem_of(400, 300, 5, terrace);
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  const std::vector<std::vector<Point>> across = {{{300, 150}, {0, 150}}};
  const std::vector<Contour> cut =
      form_lines_of(form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM, across));
  ASSERT_EQ(cut.size(), 2u);
  const form_lines::Creeks creeks(across);
  for (const Contour& c : cut) {
    const std::vector<bool> crossed = creeks.crossed(c.points(), false);
    EXPECT_EQ(std::count(crossed.begin(), crossed.end(), true), 0);
    EXPECT_GE(length_of(c), 63);
  }
  const std::vector<std::vector<Point>> beside = {{{126, 300}, {126, 0}}};
  EXPECT_EQ(form_lines_of(form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM, beside))
                .size(),
            1u);
}

TEST(FormLines, CreeksCrossing) {
  const form_lines::Creeks creeks({{{100, -50}, {100, 0}, {101, 50}}});
  EXPECT_TRUE(creeks.crosses({0, 10}, {200, 10}));
  EXPECT_FALSE(creeks.crosses({0, 10}, {99, 10}));      // stops short
  EXPECT_FALSE(creeks.crosses({0, 60}, {200, 60}));     // beyond its end
  EXPECT_FALSE(creeks.crosses({102, -40}, {103, 40}));  // beside it
  EXPECT_EQ(creeks.crossed({{0, 10}, {50, 10}, {150, 10}, {200, 10}}, false),
            (std::vector<bool>{false, true, false}));
  // Closed: the last segment runs back to the start.
  EXPECT_EQ(creeks.crossed({{50, 10}, {90, 10}, {90, 20}}, true),
            (std::vector<bool>{false, false, false}));
  EXPECT_EQ(creeks.crossed({{50, 10}, {150, 10}, {150, 20}}, true),
            (std::vector<bool>{true, false, true}));
}

TEST(FormLines, CutAtCreeksKeepsLongEnoughPieces) {
  const form_lines::Creeks creeks({{{100, -100}, {100, 100}}});
  std::vector<Point> line;
  for (int x = 0; x <= 300; x += 5) line.push_back({double(x), 0});
  const auto cut = form_lines::cut_at(Contour(7.5, std::vector<Point>(line)), creeks, 63, nowhere);
  ASSERT_EQ(cut.size(), 2u);
  EXPECT_DOUBLE_EQ(cut[0].points().back().x(), 95);
  EXPECT_DOUBLE_EQ(cut[1].points().front().x(), 105);
  EXPECT_EQ(form_lines::cut_at(Contour(7.5, std::vector<Point>(line)), creeks, 100, nowhere).size(),
            1u);
  // A ring the creek crosses twice: two open pieces.
  std::vector<Point> ring;
  for (int deg = 0; deg < 360; deg += 5) {
    ring.push_back({100 + 60 * std::cos(deg * std::numbers::pi / 180),
                    60 * std::sin(deg * std::numbers::pi / 180)});
  }
  ring.push_back(ring.front());
  const auto opened = form_lines::cut_at(Contour(7.5, std::move(ring)), creeks, 63, nowhere);
  ASSERT_EQ(opened.size(), 2u);
  for (const Contour& c : opened) EXPECT_FALSE(c.is_loop());
}

TEST(FormLines, KeepsKnollsAtLeastOneMetreHigh) {
  // On flat ground at 1 m, a knoll 3 m high at (100, 150) and one 2 m high at
  // (300, 150): each has just a 2.5 m form line round it, 1.9 m and 0.9 m above
  // the ground around it.
  const GeoGrid<double> dem = dem_of(400, 300, 2, [](double x, double y) {
    return 1 + 3 * std::exp(-(std::pow(x - 100, 2) + std::pow(y - 150, 2)) / (40 * 40)) +
           2 * std::exp(-(std::pow(x - 300, 2) + std::pow(y - 150, 2)) / (30 * 30));
  });
  const std::vector<Contour> all = generate_contours(dem, configs(), ProgressTracker());
  ASSERT_EQ(form_lines_of(all).size(), 2u);
  const std::vector<Contour> kept =
      form_lines::select_form_lines(all, configs(), dem, MapSpec::ISOM);
  const std::vector<Contour> form_lines = form_lines_of(kept);
  ASSERT_EQ(form_lines.size(), 1u);
  EXPECT_TRUE(form_lines[0].is_loop());
  EXPECT_LT(form_lines[0].points().front().x(), 200);
}

TEST(SlopeLines, OneOnEachDepressionPointingIn) {
  // A depression 8 m deep at (150, 150): closed 5 m and 10 m contours and a
  // 7.5 m form line round it.
  const Point centre(150, 150);
  auto depth = [&](double x, double y) {
    return std::exp(-(std::pow(x - centre.x(), 2) + std::pow(y - centre.y(), 2)) / (50 * 50));
  };
  const GeoGrid<double> dem =
      dem_of(300, 300, 3, [&](double x, double y) { return 12 - 8 * depth(x, y); });
  const std::vector<Contour> contours = generate_contours(dem, configs(), ProgressTracker());
  ASSERT_EQ(contours.size(), 3u);
  const Extent2D all{0, 300, 0, 300};
  const auto lines = slope_lines::place_slope_lines(contours, configs(), dem, all, MapSpec::ISOM);
  ASSERT_EQ(lines.size(), 3u);
  std::multiset<std::string> layers;
  for (const slope_lines::SlopeLine& s : lines) {
    layers.insert(s.layer);
    const Point in = centre - s.anchor;
    EXPECT_GT((s.direction.x() * in.x() + s.direction.y() * in.y()) / in.magnitude(), 0.95);
  }
  EXPECT_EQ(layers, (std::multiset<std::string>{"101.1_Slope_Line", "101.1_Slope_Line",
                                                "103.1_Slope_Line_Form_Line"}));
  // On index contours the code differs between the specifications.
  EXPECT_EQ(slope_lines::layer_for("102_Index_Contour", MapSpec::ISOM), "102.2_Slope_Line_Index");
  EXPECT_EQ(slope_lines::layer_for("102_Index_Contour", MapSpec::ISSprOM),
            "102.1_Slope_Line_Index");
  // The tile the depression's centre is in places them.
  EXPECT_TRUE(
      slope_lines::place_slope_lines(contours, configs(), dem, {0, 140, 0, 300}, MapSpec::ISOM)
          .empty());
  // A knoll has none.
  const GeoGrid<double> knoll =
      dem_of(300, 300, 3, [&](double x, double y) { return 4 + 8 * depth(x, y); });
  EXPECT_TRUE(slope_lines::place_slope_lines(generate_contours(knoll, configs(), ProgressTracker()),
                                             configs(), knoll, all, MapSpec::ISOM)
                  .empty());
}

TEST(SlopeLines, NoneOutsideDepressions) {
  // A gully is a re-entrant, not a depression: no slope line.
  const GeoGrid<double> dem = dem_of(600, 300, 3, gully);
  const std::vector<Contour> contours = generate_contours(dem, configs(), ProgressTracker());
  EXPECT_TRUE(
      slope_lines::place_slope_lines(contours, configs(), dem, {0, 600, 0, 300}, MapSpec::ISOM)
          .empty());
}

TEST(ContourGen, JoinsOnlyTheEndsAllowed) {
  const std::vector<Contour> pieces = {Contour(5, {{0, 0}, {10, 0}}),
                                       Contour(5, {{15, 0}, {25, 0}})};
  EXPECT_EQ(join_contours(pieces, 10).size(), 1u);
  const auto never = [](const Point&, const Point&) { return false; };
  EXPECT_EQ(join_contours(pieces, 10, never).size(), 2u);
  // Nor closes a nearly closed one.
  const std::vector<Contour> hook = {Contour(5, {{0, 0}, {10, 0}, {10, 10}, {0, 2}})};
  EXPECT_TRUE(join_contours(hook, 10)[0].is_loop());
  EXPECT_FALSE(join_contours(hook, 10, never)[0].is_loop());
}
