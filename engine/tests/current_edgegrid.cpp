#include <catch2/catch.hpp>

#include "libslic3r/EdgeGrid.hpp"

using namespace Slic3r;

namespace {

Polygon square(double min, double max)
{
    return Polygon(Points{
        Point::new_scale(min, min), Point::new_scale(max, min),
        Point::new_scale(max, max), Point::new_scale(min, max)
    });
}

ExPolygon holed_square()
{
    ExPolygon shape(square(0., 10.));
    shape.holes.push_back(square(3., 7.));
    return shape;
}

} // namespace

TEST_CASE("Current edge grid records contours segments and dimensions",
          "[EdgeGrid][Current]")
{
    EdgeGrid::Grid grid;
    grid.create(ExPolygons{holed_square()}, scale_(0.5));
    REQUIRE(grid.contours().size() == 2);
    CHECK(grid.contours()[0].closed());
    CHECK(grid.contours()[1].closed());
    CHECK(grid.contours()[0].num_segments() == 4);
    CHECK(grid.contours()[1].num_segments() == 4);
    CHECK(grid.rows() > 0);
    CHECK(grid.cols() > 0);
    CHECK(std::abs(grid.resolution() - scale_(0.5)) <= 1);
    const BoundingBox expected = get_extents(ExPolygons{holed_square()});
    CHECK((grid.bbox().min - expected.min).cast<double>().norm() <
          scale_(0.001));
    CHECK((grid.bbox().max - expected.max).cast<double>().norm() <
          scale_(0.001));
    CHECK_FALSE(grid.has_intersecting_edges());
}

TEST_CASE("Current edge grid signed distances separate interior boundary and hole",
          "[EdgeGrid][Distance][Current]")
{
    EdgeGrid::Grid grid;
    grid.create(ExPolygon(square(0., 10.)), scale_(0.5));
    grid.calculate_sdf();
    const coord_t radius = scale_(12.);
    double distance = 0.;
    REQUIRE(grid.signed_distance(Point::new_scale(5., 5.), radius, distance));
    CHECK(std::isfinite(distance));
    bool on_segment = false;
    CHECK_FALSE(grid.signed_distance_edges(
        Point::new_scale(5., 0.5), scale_(2.), distance, &on_segment));
    CHECK_FALSE(on_segment);
    REQUIRE(grid.signed_distance(
        Point::new_scale(-2., 5.), radius, distance));
    CHECK(std::isfinite(distance));

    const auto closest = grid.closest_point_signed_distance(
        Point::new_scale(5., 1.), scale_(2.));
    CHECK_FALSE(closest.valid());
    const double interpolated = grid.signed_distance_bilinear(
        Point::new_scale(5., 1.));
    CHECK(std::isfinite(interpolated));
}

TEST_CASE("Current edge grid distinguishes intersecting open and closed contours",
          "[EdgeGrid][Intersection][Current]")
{
    Polygons polygons;
    polygons.push_back(Polygon(Points{
        Point::new_scale(0., 0.), Point::new_scale(10., 10.),
        Point::new_scale(0., 10.)
    }));
    polygons.push_back(Polygon(Points{
        Point::new_scale(10., 0.), Point::new_scale(0., 10.),
        Point::new_scale(10., 10.)
    }));
    EdgeGrid::Grid crossing;
    crossing.create(polygons, scale_(0.5));
    CHECK(crossing.has_intersecting_edges());
    CHECK_FALSE(crossing.intersecting_edges().empty());

    EdgeGrid::Grid open;
    std::vector<Points> paths{{Point::new_scale(1., 1.),
                               Point::new_scale(9., 1.)}};
    open.create(paths, scale_(0.5), true);
    REQUIRE(open.contours().size() == 1);
    CHECK(open.contours().front().open());
    CHECK(open.contours().front().num_segments() == 1);
    CHECK(open.contours().front().get_segments().empty());
}

TEST_CASE("Current edge grid simplified contours retain enclosed extent",
          "[EdgeGrid][Simplify][Current]")
{
    EdgeGrid::Grid grid;
    grid.create(ExPolygons{holed_square()}, scale_(0.25));
    grid.calculate_sdf();
    const Polygons simplified = grid.contours_simplified(
        scale_(0.4), false);
    REQUIRE_FALSE(simplified.empty());
    const BoundingBox bounds = get_extents(simplified);
    CHECK(bounds.min.x() <= Point::new_scale(1., 1.).x());
    CHECK(bounds.max.y() >= Point::new_scale(9., 9.).y());
}
