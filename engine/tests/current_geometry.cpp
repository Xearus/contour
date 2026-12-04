#include <catch2/catch.hpp>

#include "libslic3r/Format/STL.hpp"
#include "libslic3r/Geometry/ConvexHull.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Polygon.hpp"

using namespace Slic3r;

TEST_CASE("Convex point threshold means minimum turn sharperness", "[Geometry][Current]")
{
    Polygon square({Point(100, 100), Point(200, 100),
                    Point(200, 200), Point(100, 200)});
    REQUIRE(square.convex_points().size() == 4);
    REQUIRE(square.convex_points(PI / 2. - 1e-3).size() == 4);
    REQUIRE(square.convex_points(PI / 2. + 1e-3).empty());

    square.make_clockwise();
    REQUIRE(square.concave_points().size() == 4);
    REQUIRE(square.concave_points(PI / 2. - 1e-3).size() == 4);
    REQUIRE(square.concave_points(PI / 2. + 1e-3).empty());
}

TEST_CASE("Projected transformed mesh agrees with cached 2D convex hull", "[Model][Current]")
{
    Model model;
    const std::string source = std::string(TEST_DATA_DIR) + "/test_3mf/Prusa.stl";
    REQUIRE(load_stl(source.c_str(), &model));
    model.add_default_instances();

    ModelObject *object = model.objects.front();
    object->center_around_origin(false);
    ModelInstance *instance = object->instances.front();
    Vec3d rotation = instance->get_rotation();
    rotation(X) = -M_PI / 4.0;
    instance->set_rotation(rotation);
    instance->set_offset(Vec3d::Zero());
    instance->set_scaling_factor({2.0, 2.0, 2.0});

    Points projected;
    for (const ModelVolume *volume : object->volumes) {
        if (!volume->is_model_part())
            continue;
        const Transform3d transform =
            instance->get_transformation().get_matrix() * volume->get_matrix();
        for (const Vec3f &vertex : volume->mesh().its.vertices) {
            const Vec3d point = transform * vertex.cast<double>();
            projected.emplace_back(coord_t(scale_(point.x())),
                                   coord_t(scale_(point.y())));
        }
    }

    const Polygon direct = Geometry::convex_hull(projected);
    const Polygon cached = object->convex_hull_2d(instance->get_transformation().get_matrix());
    REQUIRE(cached.is_valid());
    REQUIRE(cached.area() == Approx(direct.area()));
    REQUIRE(cached.points == direct.points);
}
