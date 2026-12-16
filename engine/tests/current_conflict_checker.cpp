#include <catch2/catch.hpp>

#include <array>

#include "libslic3r/GCode/ConflictChecker.hpp"

using namespace Slic3r;

namespace {

LineWithID segment(double x1, double y1, double x2, double y2,
                   const void *id, ExtrusionRole role = erPerimeter)
{
    return LineWithID(
        Line(Point::new_scale(x1, y1), Point::new_scale(x2, y2)), id, role);
}

ExtrusionLayer extrusion_layer(float bottom_z, double x)
{
    ExtrusionLayer layer;
    layer.bottom_z = bottom_z;
    layer.height = 0.2f;
    layer.layer = nullptr;
    ExtrusionPath path(erPerimeter, 0.1, 0.4f, 0.2f);
    path.polyline = Polyline{
        Point::new_scale(x, 0.), Point::new_scale(x + 2., 2.)};
    layer.paths.push_back(std::move(path));
    return layer;
}

} // namespace

TEST_CASE("Current conflict checker separates object line collisions",
          "[GCode][Conflict][Current]")
{
    const int first = 1;
    const int second = 2;

    REQUIRE_FALSE(ConflictChecker::line_intersect(
        segment(0., 0., 4., 0., &first),
        segment(1., 0., 3., 0., &first)));
    REQUIRE(ConflictChecker::line_intersect(
        segment(0., 0., 4., 0., &first),
        segment(1., 0., 3., 0., &second)));
    REQUIRE(ConflictChecker::line_intersect(
        segment(0., 0., 4., 4., &first),
        segment(0., 4., 4., 0., &second)));
    REQUIRE_FALSE(ConflictChecker::line_intersect(
        segment(0., 0., 2., 2., &first),
        segment(2., 2., 4., 0., &second)));
    REQUIRE_FALSE(ConflictChecker::line_intersect(
        segment(0., 0., 0.5, 0.5, &first, erSupportMaterial),
        segment(0., 0.5, 0.5, 0., &second, erSupportMaterial)));

    LineWithIDs same_object{
        segment(4., 4., 0., 0., &first),
        segment(0., 4., 4., 0., &first)};
    REQUIRE_FALSE(ConflictChecker::find_inter_of_lines(same_object));
    LineWithIDs different_objects{
        segment(4., 4., 0., 0., &first),
        segment(0., 4., 4., 0., &second),
        segment(20., 20., 20., 24., &second),
        segment(24., 24., 24., 20., &first)};
    const auto conflict =
        ConflictChecker::find_inter_of_lines(different_objects);
    REQUIRE(conflict);
    REQUIRE(conflict->_obj1 == &second);
    REQUIRE(conflict->_obj2 == &first);
}

TEST_CASE("Current conflict buckets merge equal heights and advance layers",
          "[GCode][Conflict][Queue][Current]")
{
    const int first = 1;
    const int second = 2;
    LinesBucketQueue queue;
    for (const auto sample :
         std::array<std::pair<const void *, double>, 2>{
             std::make_pair(&first, 0.), std::make_pair(&second, 10.)}) {
        ExtrusionLayers layers;
        layers.push_back(extrusion_layer(0.f, sample.second));
        layers.push_back(extrusion_layer(0.f, sample.second));
        layers.push_back(extrusion_layer(0.2f, sample.second));
        queue.emplace_back_bucket(
            std::move(layers), sample.first,
            Point::new_scale(sample.second, 0.));
    }

    REQUIRE(queue.valid());
    REQUIRE(queue.getCurLines().size() == 4);
    REQUIRE(queue.getCurrBottomZ() == Approx(0.f));
    REQUIRE(queue.getCurLines().size() == 2);
    REQUIRE(queue.getCurrBottomZ() == Approx(0.2f));
    REQUIRE_FALSE(queue.valid());
}
