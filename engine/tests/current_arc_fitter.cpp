#include <catch2/catch.hpp>

#include <cmath>
#include <vector>

#include "libslic3r/ArcFitter.hpp"

using namespace Slic3r;

namespace {

Points circle_points(double radius, double start, double end, size_t count)
{
    Points points;
    points.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const double angle =
            start + (end - start) * double(i) / double(count - 1);
        points.emplace_back(Point::new_scale(
            10. + radius * std::cos(angle),
            10. + radius * std::sin(angle)));
    }
    return points;
}

void require_contiguous(const std::vector<PathFittingData> &paths)
{
    REQUIRE_FALSE(paths.empty());
    for (size_t i = 1; i < paths.size(); ++i)
        REQUIRE(paths[i].start_point_index ==
                paths[i - 1].end_point_index);
}

} // namespace

TEST_CASE("Current arc fitter separates circular and linear G-code paths",
          "[GCode][ArcFitter][Current]")
{
    const double tolerance = scale_(0.05);
    const Points circle = circle_points(10., 0., PI / 2., 13);
    std::vector<PathFittingData> fitted;
    ArcFitter::do_arc_fitting(circle, fitted, tolerance);
    REQUIRE(fitted.size() == 1);
    CHECK(fitted.front().is_arc_move());
    CHECK(fitted.front().arc_data.is_valid());
    CHECK(fitted.front().start_point_index == 0);
    CHECK(fitted.front().end_point_index == circle.size() - 1);
    CHECK(fitted.front().reverse_arc_path());
    CHECK(fitted.front().is_arc_move());
    CHECK(fitted.front().arc_data.start_point == circle.back());
    CHECK(fitted.front().arc_data.end_point == circle.front());

    Points straight{
        Point::new_scale(0., 0.), Point::new_scale(1., 0.),
        Point::new_scale(2., 0.), Point::new_scale(3., 0.)};
    std::vector<PathFittingData> linear;
    ArcFitter::do_arc_fitting(straight, linear, tolerance);
    REQUIRE(linear.size() == 1);
    CHECK(linear.front().is_linear_move());
    ArcFitter::do_arc_fitting_and_simplify(
        straight, linear, tolerance);
    CHECK(straight.size() == 2);
    REQUIRE(linear.size() == 1);
    CHECK(linear.front().end_point_index == 1);

    Points mixed{
        Point::new_scale(0., 0.), Point::new_scale(2., 0.),
        Point::new_scale(4., 0.)};
    const Points curved = circle_points(10., PI, 1.5 * PI, 13);
    mixed.insert(mixed.end(), curved.begin() + 1, curved.end());
    std::vector<PathFittingData> segments;
    ArcFitter::do_arc_fitting_and_simplify(mixed, segments, tolerance);
    require_contiguous(segments);
    CHECK(std::any_of(segments.begin(), segments.end(),
        [](const PathFittingData &path) {
            return path.path_type == EMovePathType::Linear_move;
        }));
    CHECK(std::any_of(segments.begin(), segments.end(),
        [](const PathFittingData &path) {
            return path.path_type == EMovePathType::Arc_move_ccw ||
                   path.path_type == EMovePathType::Arc_move_cw;
        }));
    CHECK(mixed.size() < curved.size() + 3);
}

TEST_CASE("Current arc fitter preserves short and zero-tolerance paths",
          "[GCode][ArcFitter][Current]")
{
    Points two{
        Point::new_scale(0., 0.), Point::new_scale(5., 5.)};
    std::vector<PathFittingData> fitted;
    ArcFitter::do_arc_fitting(two, fitted, scale_(0.05));
    REQUIRE(fitted.size() == 1);
    CHECK(fitted.front().is_linear_move());
    CHECK(fitted.front().end_point_index == 1);

    Points three{
        Point::new_scale(0., 0.), Point::new_scale(1., 1.),
        Point::new_scale(2., 0.)};
    fitted.clear();
    ArcFitter::do_arc_fitting_and_simplify(three, fitted, 0.);
    REQUIRE(fitted.size() == 1);
    CHECK(fitted.front().is_linear_move());
    CHECK(fitted.front().end_point_index == 2);
    CHECK(three.size() == 3);
}
