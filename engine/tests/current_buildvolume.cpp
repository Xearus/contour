#include <catch2/catch.hpp>

#include "libslic3r/BuildVolume.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <cmath>
#include <limits>
#include <vector>

using namespace Slic3r;

namespace {

using State = BuildVolume::ObjectState;
using Type = BuildVolume::Type;

std::vector<Vec2d> rectangle(double width, double height)
{
    return {{0., 0.}, {width, 0.}, {width, height}, {0., height}};
}

std::vector<Vec2d> regular_polygon(Vec2d center, double radius, int vertices)
{
    std::vector<Vec2d> result;
    result.reserve(vertices);
    for (int i = 0; i < vertices; ++i) {
        const double angle = 2. * PI * double(i) / double(vertices);
        result.emplace_back(center.x() + radius * std::cos(angle),
                            center.y() + radius * std::sin(angle));
    }
    return result;
}

Transform3f translated(float x, float y, float z)
{
    Transform3f transform = Transform3f::Identity();
    transform.translation() << x, y, z;
    return transform;
}

BoundingBoxf3 box(double min_x, double min_y, double min_z,
                  double max_x, double max_y, double max_z)
{
    return {Vec3d(min_x, min_y, min_z), Vec3d(max_x, max_y, max_z)};
}

void require_vec2(const Vec2d &actual, const Vec2d &expected, double tolerance = 1e-7)
{
    REQUIRE(actual.x() == Approx(expected.x()).margin(tolerance));
    REQUIRE(actual.y() == Approx(expected.y()).margin(tolerance));
}

void require_bbox(const BoundingBoxf3 &actual, const Vec3d &min, const Vec3d &max,
                  double tolerance = 1e-6)
{
    for (int axis = 0; axis < 3; ++axis) {
        REQUIRE(actual.min[axis] == Approx(min[axis]).margin(tolerance));
        REQUIRE(actual.max[axis] == Approx(max[axis]).margin(tolerance));
    }
}

Eigen::AlignedBox<float, 3> path_bbox(Vec3f min, Vec3f max)
{
    return {min, max};
}

} // namespace

TEST_CASE("BuildVolume default state and all public type names", "[BuildVolume][Current]")
{
    BuildVolume volume;
    REQUIRE_FALSE(volume.valid());
    REQUIRE(volume.type() == Type::Invalid);
    REQUIRE(volume.type_name() == BuildVolume::type_name(Type::Invalid));
    REQUIRE(volume.printable_height() == Approx(0.));
    REQUIRE(volume.printable_area().empty());
    REQUIRE(volume.extruder_areas().empty());
    REQUIRE(volume.extruder_heights().empty());
    REQUIRE(volume.polygon().points.empty());
    REQUIRE(volume.get_extruder_area_count() == 0);

    REQUIRE(BuildVolume::type_name(Type::Invalid) == "Invalid");
    REQUIRE(BuildVolume::type_name(Type::Rectangle) == "Rectangle");
    REQUIRE(BuildVolume::type_name(Type::Circle) == "Circle");
    REQUIRE(BuildVolume::type_name(Type::Convex) == "Convex");
    REQUIRE(BuildVolume::type_name(Type::Custom) == "Custom");

    const indexed_triangle_set cube = its_make_cube(2., 3., 4.);
    REQUIRE(volume.object_state(cube, Transform3f::Identity(), false) == State::Inside);
}

TEST_CASE("Rectangle BuildVolume exposes scaled and unscaled derived geometry",
          "[BuildVolume][Current]")
{
    const std::vector<Vec2d> bed = rectangle(100., 80.);
    const BuildVolume volume(bed, 60., {}, {});

    REQUIRE(volume.valid());
    REQUIRE(volume.type() == Type::Rectangle);
    REQUIRE(volume.type_name() == "Rectangle");
    REQUIRE(volume.printable_area() == bed);
    REQUIRE(volume.printable_height() == Approx(60.));
    REQUIRE(volume.polygon().points.size() == 4);
    REQUIRE(volume.polygon().points.front() == Point(0, 0));
    REQUIRE(volume.polygon().points[1] == Point(scale_(100.), 0.));
    REQUIRE(volume.polygon().points[2].x() == Approx(scale_(100.)).margin(1.));
    REQUIRE(volume.polygon().points[2].y() == Approx(scale_(80.)).margin(1.));
    REQUIRE(volume.bounding_box().min == Point(0, 0));
    REQUIRE(volume.bounding_box().max.x() == Approx(scale_(100.)).margin(1.));
    REQUIRE(volume.bounding_box().max.y() == Approx(scale_(80.)).margin(1.));
    REQUIRE(volume.convex_hull().points == volume.polygon().points);
    require_vec2(volume.bed_center(), {50., 40.});
    require_bbox(volume.bounding_volume(), Vec3d(0., 0., 0.), Vec3d(100., 80., 60.));
    require_vec2(volume.bounding_volume2d().min, {0., 0.});
    require_vec2(volume.bounding_volume2d().max, {100., 80.});
    require_vec2(volume.circle().center, {scale_(50.), scale_(40.)});
    REQUIRE(volume.circle().radius == Approx(scale_(std::hypot(50., 40.))));

    const indexed_triangle_set unscaled = volume.bounding_mesh(false);
    const indexed_triangle_set scaled = volume.bounding_mesh(true);
    REQUIRE(unscaled.indices.size() == 12);
    REQUIRE(scaled.indices.size() == unscaled.indices.size());
    require_bbox(bounding_box(unscaled), Vec3d(0., 0., 0.), Vec3d(100., 80., 60.));
    require_bbox(bounding_box(scaled), Vec3d(0., 0., 0.),
                 Vec3d(scale_(100.), scale_(80.), scale_(60.)));
}

TEST_CASE("Circle, convex, and custom beds retain distinct public geometry",
          "[BuildVolume][Current]")
{
    SECTION("regular polygon is recognized as a circle") {
        const std::vector<Vec2d> bed = regular_polygon({5., -3.}, 20., 48);
        const BuildVolume volume(bed, 35., {}, {});
        REQUIRE(volume.type() == Type::Circle);
        require_vec2(volume.circle().center, {scale_(5.), scale_(-3.)}, 2.);
        REQUIRE(volume.circle().radius == Approx(scale_(20.)).margin(2.));
        REQUIRE(volume.bounding_box().size().x() == Approx(scale_(40.)).margin(2.));
        REQUIRE(volume.bounding_box().size().y() == Approx(scale_(40.)).margin(2.));
        require_vec2(volume.bed_center(), {5., -3.}, 1e-9);
        REQUIRE(volume.convex_hull().points.size() <= bed.size());
        REQUIRE(volume.convex_hull().points.size() >= bed.size() - 2);
    }

    SECTION("triangle is classified as convex") {
        const std::vector<Vec2d> bed{{-20., -10.}, {30., -10.}, {5., 30.}};
        const BuildVolume volume(bed, 12., {}, {});
        REQUIRE(volume.type() == Type::Convex);
        REQUIRE(volume.polygon().points.size() == 3);
        REQUIRE(volume.convex_hull().points.size() == 3);
        REQUIRE(volume.convex_hull().area() == Approx(volume.polygon().area()));
        require_vec2(volume.bed_center(), {5., 10.});
        for (const Point &point : volume.convex_hull().points)
            REQUIRE(volume.bounding_box().contains(point));
        REQUIRE(volume.circle().radius > 0.);
    }

    SECTION("concave outline is custom but exposes a convex hull") {
        const std::vector<Vec2d> bed{
            {0., 0.}, {40., 0.}, {40., 10.}, {10., 10.}, {10., 40.}, {0., 40.}};
        const BuildVolume volume(bed, 15., {}, {});
        REQUIRE(volume.type() == Type::Custom);
        REQUIRE(volume.polygon().area() < volume.convex_hull().area());
        REQUIRE(volume.convex_hull().points.size() == 5);
        REQUIRE(volume.bounding_box().min == Point(0, 0));
            REQUIRE(volume.bounding_box().max.x() == Approx(scale_(40.)).margin(1.));
            REQUIRE(volume.bounding_box().max.y() == Approx(scale_(40.)).margin(1.));
        require_vec2(volume.bed_center(), {20., 20.});
        for (const Point &point : volume.polygon().points)
            REQUIRE(volume.bounding_box().contains(point));
    }
}

TEST_CASE("Rectangle mesh and bbox states cover printable volume semantics",
          "[BuildVolume][Current]")
{
    const BuildVolume volume(rectangle(100., 80.), 60., {}, {});
    const indexed_triangle_set cube = its_make_cube(10., 10., 10.);
    const Transform3f inside = translated(5.f, 10.f, 1.f);
    const Transform3f crossing = translated(95.f, 10.f, 1.f);
    const Transform3f outside = translated(110.f, 10.f, 1.f);
    const Transform3f high_crossing = translated(5.f, 10.f, 55.f);
    const Transform3f below = translated(5.f, 10.f, -20.f);

    REQUIRE(volume.object_state(cube, inside, false) == State::Inside);
    REQUIRE(volume.object_state(cube, crossing, false) == State::Colliding);
    REQUIRE(volume.object_state(cube, outside, false) == State::Outside);
    REQUIRE(volume.object_state(cube, high_crossing, false) == State::Colliding);
    REQUIRE(volume.object_state(cube, below, true) == State::Below);

    REQUIRE(volume.volume_state_bbox(box(5., 5., 1., 15., 15., 11.)) == State::Inside);
    REQUIRE(volume.volume_state_bbox(box(95., 5., 1., 105., 15., 11.)) == State::Colliding);
    REQUIRE(volume.volume_state_bbox(box(110., 5., 1., 120., 15., 11.)) == State::Outside);
    REQUIRE(volume.volume_state_bbox(box(5., 5., -10., 15., 15., -5.),
                                     false) == State::Outside);
    REQUIRE(volume.volume_state_bbox(box(5., 5., -10., 15., 15., -5.),
                                     true) == State::Inside);
}

TEST_CASE("Non-rectangular mesh states use the selected build-volume model",
          "[BuildVolume][Current]")
{
    const indexed_triangle_set cube = its_make_cube(4., 4., 4.);

    const BuildVolume circle(regular_polygon({0., 0.}, 20., 48), 20., {}, {});
    REQUIRE(circle.object_state(cube, translated(-2.f, -2.f, 1.f), false) == State::Inside);
    REQUIRE(circle.object_state(cube, translated(17.f, 1.f, 1.f), false) == State::Colliding);
    REQUIRE(circle.object_state(cube, translated(25.f, 25.f, 1.f), false) == State::Outside);

    const BuildVolume convex({{-20., -10.}, {30., -10.}, {5., 30.}}, 20., {}, {});
    REQUIRE(convex.object_state(cube, translated(-2.f, -2.f, 1.f), false) == State::Inside);
    REQUIRE(convex.object_state(cube, translated(20.f, 20.f, 1.f), false) == State::Outside);

    const BuildVolume custom(
        {{0., 0.}, {40., 0.}, {40., 10.}, {10., 10.}, {10., 40.}, {0., 40.}},
        20., {}, {});
    REQUIRE(custom.type() == Type::Custom);
    // Custom collision detection intentionally uses the public volume's convex hull.
    REQUIRE(custom.object_state(cube, translated(15.f, 15.f, 1.f), false) == State::Inside);
    REQUIRE(custom.object_state(cube, translated(37.f, 11.f, 1.f), false) == State::Colliding);
    REQUIRE(custom.object_state(cube, translated(45.f, 45.f, 1.f), false) == State::Outside);
}

TEST_CASE("Zero height means unbounded z for objects and bounding meshes",
          "[BuildVolume][Current]")
{
    const BuildVolume volume(rectangle(20., 20.), 0., {}, {});
    const indexed_triangle_set cube = its_make_cube(2., 2., 100.);
    REQUIRE(volume.object_state(cube, translated(2.f, 2.f, 1.f), false) == State::Inside);
    REQUIRE(volume.volume_state_bbox(box(2., 2., 1., 4., 4., 1'000.)) == State::Inside);
    require_bbox(bounding_box(volume.bounding_mesh(false)),
                 Vec3d::Zero(), Vec3d(20., 20., 0.));
}

TEST_CASE("Extruder build areas expose counts, intersections, and per-area states",
          "[BuildVolume][Current]")
{
    const std::vector<Vec2d> bed = rectangle(100., 80.);
    const BuildVolume one(bed, 60., {bed}, {60.});
    REQUIRE(one.get_extruder_area_count() == 1);
    REQUIRE(one.get_extruder_area_volume(0).same_with_bed);
    REQUIRE(one.get_extruder_area_volume(0).type == Type::Rectangle);
    require_bbox(one.get_extruder_area_volume(0).bboxf,
                 Vec3d(0., 0., 0.), Vec3d(100., 80., 60.));

    const std::vector<Vec2d> narrow = rectangle(60., 80.);
    const BuildVolume two(bed, 60., {bed, narrow}, {60., 30.});
    REQUIRE(two.get_extruder_area_count() == 2);
    REQUIRE(two.get_extruder_area_volume(0).same_with_bed);
    REQUIRE_FALSE(two.get_extruder_area_volume(1).same_with_bed);
    REQUIRE(two.get_extruder_area_volume(1).type == Type::Rectangle);
    REQUIRE(two.get_extruder_area_volume(1).bbox.min == Point(0, 0));
    REQUIRE(two.get_extruder_area_volume(1).bbox.max.x() ==
            Approx(scale_(60.)).margin(1.));
    REQUIRE(two.get_extruder_area_volume(1).bbox.max.y() ==
            Approx(scale_(80.)).margin(1.));
    REQUIRE(two.get_extruder_area_volume(1).bboxf.min.z() <
            -std::numeric_limits<double>::max() / 2.);
    REQUIRE(two.get_extruder_area_volume(1).bboxf.max.z() == Approx(30.));
    REQUIRE(two.get_shared_volume().type == static_cast<int>(Type::Rectangle));
    REQUIRE(two.get_shared_volume().data == std::array<float, 4>({0.f, 0.f, 60.f, 80.f}));
    REQUIRE(two.get_shared_volume().zs == std::array<float, 2>({0.f, 30.f}));

    const indexed_triangle_set cube = its_make_cube(8., 8., 8.);
    const Transform3f inside = translated(2.f, 2.f, 1.f);
    const Transform3f only_first = translated(70.f, 2.f, 1.f);
    const Transform3f too_high = translated(2.f, 2.f, 25.f);

    std::vector<bool> areas;
    REQUIRE(two.check_object_state_with_extruder_area(cube, inside, 0) == State::Inside);
    REQUIRE(two.check_object_state_with_extruder_area(cube, inside, 1) == State::Inside);
    REQUIRE(two.check_object_state_with_extruder_areas(cube, inside, areas) == State::Inside);
    REQUIRE(areas == std::vector<bool>({true, true}));

    REQUIRE(two.check_object_state_with_extruder_area(cube, only_first, 0) == State::Inside);
    REQUIRE(two.check_object_state_with_extruder_area(cube, only_first, 1) == State::Limited);
    REQUIRE(two.check_object_state_with_extruder_areas(cube, only_first, areas) == State::Limited);
    REQUIRE(areas == std::vector<bool>({true, false}));
    REQUIRE(two.check_object_state_with_extruder_area(cube, too_high, 1) == State::Limited);

    const BoundingBoxf3 accepted = box(2., 2., 1., 10., 10., 9.);
    const BoundingBoxf3 limited = box(70., 2., 1., 78., 10., 9.);
    REQUIRE(two.check_volume_bbox_state_with_extruder_area(accepted, 0) == State::Inside);
    REQUIRE(two.check_volume_bbox_state_with_extruder_area(accepted, 1) == State::Inside);
    REQUIRE(two.check_volume_bbox_state_with_extruder_area(limited, 0) == State::Inside);
    REQUIRE(two.check_volume_bbox_state_with_extruder_area(limited, 1) == State::Limited);
    REQUIRE(two.check_volume_bbox_state_with_extruder_areas(limited, areas) == State::Limited);
    REQUIRE(areas == std::vector<bool>({true, false}));
}

TEST_CASE("G-code and interleaved paths are contained by position vertices",
          "[BuildVolume][Current]")
{
    const BuildVolume rectangle_volume(rectangle(20., 20.), 10., {}, {});
    const std::vector<float> inside_vertices{
        0.f, 0.f, 1.f, 2.f, 2.f, 2.f,
        0.f, 0.f, 1.f, 18.f, 18.f, 8.f};
    const std::vector<float> outside_vertices{
        0.f, 0.f, 1.f, 2.f, 2.f, 2.f,
        0.f, 0.f, 1.f, 21.f, 2.f, 2.f};
    REQUIRE(rectangle_volume.all_paths_inside_vertices_and_normals_interleaved(
        inside_vertices, path_bbox({2.f, 2.f, 2.f}, {18.f, 18.f, 8.f})));
    REQUIRE_FALSE(rectangle_volume.all_paths_inside_vertices_and_normals_interleaved(
        outside_vertices, path_bbox({2.f, 2.f, 2.f}, {21.f, 18.f, 8.f})));

    const BuildVolume circle(regular_polygon({0., 0.}, 10., 48), 10., {}, {});
    const std::vector<float> circle_inside{
        0.f, 0.f, 1.f, 9.f, 0.f, 4.f,
        0.f, 0.f, 1.f, -9.f, 0.f, 4.f};
    const std::vector<float> circle_outside{
        0.f, 0.f, 1.f, 9.f, 0.f, 4.f,
        0.f, 0.f, 1.f, 11.f, 0.f, 4.f};
    REQUIRE(circle.all_paths_inside_vertices_and_normals_interleaved(
        circle_inside, path_bbox({-9.f, 0.f, 4.f}, {9.f, 0.f, 4.f})));
    REQUIRE_FALSE(circle.all_paths_inside_vertices_and_normals_interleaved(
        circle_outside, path_bbox({9.f, 0.f, 4.f}, {11.f, 0.f, 4.f})));

    GCodeProcessorResult result;
    GCodeProcessorResult::MoveVertex move;
    move.type = EMoveType::Extrude;
    move.extrusion_role = erPerimeter;
    move.width = 0.4f;
    move.height = 0.2f;
    move.position = {9.f, 0.f, 4.f};
    result.moves.push_back(move);
    REQUIRE(circle.all_paths_inside(result, box(-10., -10., 0., 10., 10., 4.)));
    result.moves.back().position = {11.f, 0.f, 4.f};
    REQUIRE_FALSE(circle.all_paths_inside(result, box(-10., -10., 0., 11., 10., 4.)));

    result.moves.back().position = {100.f, 100.f, 4.f};
    result.moves.back().type = EMoveType::Travel;
    REQUIRE(circle.all_paths_inside(result, box(100., 100., 4., 100., 100., 4.)));
}
