#include <catch2/catch.hpp>

#include "libslic3r/Circle.hpp"

using namespace Slic3r;

namespace {

Points arc_points(double start, double end, int count, double radius = 5.)
{
    Points points;
    for (int i = 0; i < count; ++i) {
        const double angle =
            start + (end - start) * double(i) / double(count - 1);
        points.push_back(Point::new_scale(radius * std::cos(angle),
                                          radius * std::sin(angle)));
    }
    return points;
}

} // namespace

TEST_CASE("Current circle fitting handles exact collinear and radius limits",
          "[Circle][Current]")
{
    const Points quarter = arc_points(PI / 2., 0., 9);
    Circle circle;
    REQUIRE(Circle::try_create_circle(quarter, scale_(10.), scale_(0.1), circle));
    CHECK(std::abs(unscale<double>(circle.center.x())) < 0.3);
    CHECK(std::abs(unscale<double>(circle.center.y())) < 0.3);
    CHECK(unscale<double>(circle.radius) == Approx(5.).margin(0.3));
    CHECK_FALSE(circle.is_over_deviation(quarter, scale_(0.1)));
    double deviation = -1.;
    REQUIRE(circle.get_deviation_sum_squared(quarter, scale_(0.1), deviation));
    CHECK(deviation >= 0.);

    Circle rejected;
    const Points collinear{
        Point::new_scale(0., 0.), Point::new_scale(1., 1.),
        Point::new_scale(2., 2.)
    };
    CHECK_FALSE(Circle::try_create_circle(collinear, scale_(1000.),
                                         scale_(0.1), rejected));
    CHECK_FALSE(Circle::try_create_circle(quarter, scale_(4.),
                                         scale_(0.1), rejected));
}

TEST_CASE("Current arc construction clips reverses and splits",
          "[Arc][Current]")
{
    const Point center(0, 0);
    const coord_t radius = scale_(5.);
    ArcSegment arc(center, radius, Point(radius, 0), Point(0, radius),
                   ArcDirection::Arc_Dir_CCW);
    REQUIRE(arc.is_valid());
    CHECK(arc.angle_radians == Approx(PI / 2.));
    CHECK(unscale<double>(arc.length) == Approx(5. * PI / 2.).margin(1e-4));
    CHECK(arc.is_point_inside(Point(scale_(4.), scale_(3.))));
    CHECK_FALSE(arc.is_point_inside(Point(-radius, 0)));

    ArcSegment first, second;
    REQUIRE(arc.split_at(Point(scale_(5. / std::sqrt(2.)),
                               scale_(5. / std::sqrt(2.))), first, second));
    CHECK(first.is_valid());
    CHECK(second.is_valid());
    CHECK(first.length + second.length == Approx(arc.length).margin(1.));
    REQUIRE(arc.reverse());
    CHECK(arc.direction == ArcDirection::Arc_Dir_CW);
    CHECK(arc.start_point == Point(0, radius));
    CHECK(arc.end_point == Point(radius, 0));
    CHECK(arc.length == Approx(ArcSegment(center, radius, Point(radius, 0),
                                         Point(0, radius),
                                         ArcDirection::Arc_Dir_CCW).length));
}

TEST_CASE("Current arc fitting rejects mismatched direction and accepts quarter circle",
          "[Arc][Fitting][Current]")
{
    const coord_t r = scale_(5.);
    const Points quarter = arc_points(0., PI / 2., 9);
    const double chord_length =
        ArcSegment(Point(0, 0), r, quarter.front(), quarter.back(),
                   ArcDirection::Arc_Dir_CCW).length;
    ArcSegment arc;
    REQUIRE(ArcSegment::try_create_arc(
        quarter, arc, chord_length, scale_(10.), scale_(0.05), 0.02));
    CHECK(arc.direction == ArcDirection::Arc_Dir_CCW);
    CHECK(arc.is_point_inside(quarter[1]));
    CHECK(ArcSegment::are_points_within_slice(arc, quarter));
}

TEST_CASE("Current circle helpers report tangents radians and intersections",
          "[Circle][Helpers][Current]")
{
    const Point center = Point::new_scale(4., 5.);
    Circle circle;
    circle.center = center;
    circle.radius = scale_(2.);
    CHECK(circle.get_closest_point(Point::new_scale(10., 5.)).x() ==
          Approx(Point::new_scale(6., 5.).x()).margin(2));
    CHECK(circle.get_polar_radians(Point::new_scale(4., 7.)) ==
          Approx(PI / 2.));
    const Vec3f tangent = Circle::calc_tangential_vector(
        Vec3f(10., 0., 2.), Vec3f(0., 0., 9.), true);
    CHECK(tangent.norm() == Approx(1.f));
    CHECK(std::abs(tangent.z()) < 1e-6f);

    Point perpendicular;
    REQUIRE(Circle::get_closest_perpendicular_point(
        Point::new_scale(-3., 0.), Point::new_scale(3., 0.),
        Point::new_scale(0., 4.), perpendicular));
    CHECK(perpendicular == Point::new_scale(0., 0.));
    CHECK_FALSE(Circle::get_closest_perpendicular_point(
        Point::new_scale(0., 0.), Point::new_scale(0., 3.),
        Point::new_scale(0., 10.), perpendicular));
}
