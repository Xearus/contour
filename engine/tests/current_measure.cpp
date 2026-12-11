#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>

#include "libslic3r/Measure.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;
using namespace Slic3r::Measure;

namespace {

const SurfaceFeature &find_plane(const Measuring &measuring, const Vec3d &normal)
{
    for (int i = 0; i < measuring.get_num_of_planes(); ++i) {
        const auto &features = measuring.get_plane_features(i);
        REQUIRE_FALSE(features.empty());
        const SurfaceFeature &plane = features.back();
        REQUIRE(plane.get_type() == SurfaceFeatureType::Plane);
        if (plane_normal(plane).isApprox(normal.normalized(), 1e-6)) {
            const auto [index, ignored_normal, ignored_origin] = plane.get_plane();
            REQUIRE(index == i);
            return plane;
        }
    }
    FAIL("Expected plane normal was not extracted");
    return measuring.get_plane_features(0).back();
}

size_t feature_count(const std::vector<SurfaceFeature> &features,
                     SurfaceFeatureType type)
{
    return static_cast<size_t>(std::count_if(
        features.begin(), features.end(),
        [type](const SurfaceFeature &feature) {
            return feature.get_type() == type;
        }));
}

} // namespace

TEST_CASE("Measuring extracts six complete cube planes and no feature for an invalid face",
          "[Measure][Current]")
{
    const indexed_triangle_set cube = its_make_cube(10., 6., 8.);
    const Measuring measuring(cube);

    REQUIRE(measuring.get_num_of_planes() == 6);
    REQUIRE(measuring.get_its().indices.size() == 12);
    for (int plane = 0; plane < measuring.get_num_of_planes(); ++plane) {
        REQUIRE(measuring.get_plane_triangle_indices(plane).size() == 2);
        const auto &features = measuring.get_plane_features(plane);
        REQUIRE(features.size() == 5);
        REQUIRE(feature_count(features, SurfaceFeatureType::Edge) == 4);
        REQUIRE(feature_count(features, SurfaceFeatureType::Plane) == 1);
    }

    REQUIRE_FALSE(
        measuring.get_feature(12, Vec3d(5., 3., 0.), Transform3d::Identity(), false)
            .has_value());
}

TEST_CASE("Measuring picks cube planes edges corners and world-transformed corners",
          "[Measure][Current]")
{
    const Measuring measuring(its_make_cube(10., 6., 8.));
    const Transform3d identity = Transform3d::Identity();

    const auto face = measuring.get_feature(0, Vec3d(5., 3., 0.), identity, false);
    REQUIRE(face.has_value());
    REQUIRE(face->get_type() == SurfaceFeatureType::Plane);

    const auto edge = measuring.get_feature(0, Vec3d(5., 0., 0.), identity, false);
    REQUIRE(edge.has_value());
    REQUIRE(edge->get_type() == SurfaceFeatureType::Edge);
    const auto [edge_start, edge_end] = edge->get_edge();
    REQUIRE((edge_end - edge_start).norm() == Approx(10.));

    const auto corner =
        measuring.get_feature(0, Vec3d(0., 0., 0.), identity, false);
    REQUIRE(corner.has_value());
    REQUIRE(corner->get_type() == SurfaceFeatureType::Point);
    REQUIRE(corner->get_point().isApprox(Vec3d(0., 0., 0.), 1e-12));

    Transform3d world = Transform3d::Identity();
    world.translation() = Vec3d(3., -2., 4.);
    const auto moved =
        measuring.get_feature(0, Vec3d(0., 0., 0.), world, false);
    REQUIRE(moved.has_value());
    REQUIRE(moved->get_point().isApprox(Vec3d(3., -2., 4.), 1e-12));
}

TEST_CASE("Measuring extracts every triangular prism boundary plane",
          "[Measure][Current]")
{
    const Measuring measuring(its_make_prism(8.f, 12.f, 5.f));

    REQUIRE(measuring.get_num_of_planes() == 5);
    size_t edge_count = 0;
    size_t triangle_count = 0;
    for (int plane = 0; plane < measuring.get_num_of_planes(); ++plane) {
        const auto &features = measuring.get_plane_features(plane);
        edge_count += feature_count(features, SurfaceFeatureType::Edge);
        triangle_count += measuring.get_plane_triangle_indices(plane).size();
        REQUIRE(features.back().get_type() == SurfaceFeatureType::Plane);
        REQUIRE(feature_count(features, SurfaceFeatureType::Plane) == 1);
    }
    REQUIRE(edge_count == 18);
    REQUIRE(triangle_count == 8);

    const SurfaceFeature &bottom = find_plane(measuring, Vec3d(0., 0., -1.));
    const auto [index, normal, origin] = bottom.get_plane();
    REQUIRE(index >= 0);
    REQUIRE(normal.isApprox(Vec3d(0., 0., -1.), 1e-12));
    REQUIRE(origin.z() == Approx(0.).margin(1e-12));
}

TEST_CASE("Point measurements report Euclidean and component distances",
          "[Measure][Current]")
{
    const SurfaceFeature a(Vec3d(1., -2., 3.));
    const SurfaceFeature b(Vec3d(4., 2., 15.));
    const MeasurementResult result = get_measurement(a, b);

    REQUIRE(result.distance_strict.has_value());
    REQUIRE(result.distance_strict->dist == Approx(13.));
    REQUIRE(result.distance_strict->from.isApprox(a.get_point(), 1e-12));
    REQUIRE(result.distance_strict->to.isApprox(b.get_point(), 1e-12));
    REQUIRE(result.distance_xyz.has_value());
    REQUIRE(result.distance_xyz->isApprox(Vec3d(3., 4., 12.), 1e-12));
    REQUIRE_FALSE(result.angle.has_value());
    REQUIRE(can_set_xyz_distance(a, b));
}

TEST_CASE("Point edge and crossing edge measurements have exact distances and angles",
          "[Measure][Current]")
{
    const SurfaceFeature edge(
        SurfaceFeatureType::Edge, Vec3d(0., 0., 0.), Vec3d(8., 0., 0.));
    const SurfaceFeature point(Vec3d(4., 3., 0.));
    const MeasurementResult point_edge = get_measurement(point, edge);
    REQUIRE(point_edge.distance_strict.has_value());
    REQUIRE(point_edge.distance_strict->dist == Approx(3.));
    REQUIRE(point_edge.distance_strict->to.isApprox(Vec3d(4., 0., 0.), 1e-12));
    REQUIRE(point_edge.distance_infinite.has_value());
    REQUIRE(point_edge.distance_infinite->dist == Approx(3.));

    const SurfaceFeature crossing(
        SurfaceFeatureType::Edge, Vec3d(0., -2., 0.), Vec3d(0., 2., 0.));
    const MeasurementResult edge_edge = get_measurement(edge, crossing);
    REQUIRE(edge_edge.distance_infinite.has_value());
    REQUIRE(edge_edge.distance_infinite->dist == Approx(0.).margin(1e-12));
    REQUIRE(edge_edge.angle.has_value());
    REQUIRE(edge_edge.angle->angle == Approx(0.5 * PI));
    REQUIRE(edge_edge.angle->center.isApprox(Vec3d(0., 0., 0.), 1e-12));
    REQUIRE(edge_edge.angle->coplanar);
}

TEST_CASE("Measured parallel cube planes report separation and assembly action",
          "[Measure][Current]")
{
    const Measuring measuring(its_make_cube(10., 6., 8.));
    const SurfaceFeature &bottom = find_plane(measuring, Vec3d(0., 0., -1.));
    const SurfaceFeature &top = find_plane(measuring, Vec3d(0., 0., 1.));

    const MeasurementResult measurement = get_measurement(bottom, top);
    REQUIRE(measurement.distance_infinite.has_value());
    REQUIRE(measurement.distance_infinite->dist == Approx(8.));
    REQUIRE_FALSE(measurement.angle.has_value());

    const AssemblyAction action = get_assembly_action(bottom, top);
    REQUIRE_FALSE(action.can_set_to_parallel);
    REQUIRE(action.can_set_to_center_coincidence);
    REQUIRE(action.can_set_feature_1_reverse_rotation);
    REQUIRE(action.can_set_feature_2_reverse_rotation);
    REQUIRE(action.can_around_center_of_faces);
    REQUIRE(action.has_parallel_distance);
    REQUIRE(action.parallel_distance == Approx(-8.));
    REQUIRE(action.angle_radian == Approx(0.));
}

TEST_CASE("Measured perpendicular cube planes report a right angle and assembly action",
          "[Measure][Current]")
{
    const Measuring measuring(its_make_cube(10., 6., 8.));
    const SurfaceFeature &front = find_plane(measuring, Vec3d(-1., 0., 0.));
    const SurfaceFeature &top = find_plane(measuring, Vec3d(0., 0., 1.));

    const MeasurementResult measurement = get_measurement(front, top);
    REQUIRE_FALSE(measurement.has_distance_data());
    REQUIRE(measurement.angle.has_value());
    REQUIRE(measurement.angle->angle == Approx(0.5 * PI));

    const AssemblyAction action = get_assembly_action(front, top);
    REQUIRE(action.can_set_to_parallel);
    REQUIRE_FALSE(action.has_parallel_distance);
    REQUIRE(action.can_set_to_center_coincidence);
    REQUIRE(action.angle_radian == Approx(0.5 * PI));
}

TEST_CASE("Measuring extracts exact cylindrical cap circles",
          "[Measure][Current]")
{
    constexpr double radius = 4.;
    constexpr double height = 9.;
    constexpr double sector_angle = 2. * PI / 16.;
    const Measuring measuring(its_make_cylinder(radius, height, sector_angle));

    REQUIRE(measuring.get_num_of_planes() == 18);
    std::vector<SurfaceFeature> circles;
    for (int plane = 0; plane < measuring.get_num_of_planes(); ++plane) {
        for (const SurfaceFeature &feature : measuring.get_plane_features(plane)) {
            if (feature.get_type() == SurfaceFeatureType::Circle)
                circles.push_back(feature);
        }
    }
    REQUIRE(circles.size() == 2);

    std::sort(circles.begin(), circles.end(),
              [](const SurfaceFeature &a, const SurfaceFeature &b) {
                  return std::get<0>(a.get_circle()).z() <
                         std::get<0>(b.get_circle()).z();
              });
    for (size_t i = 0; i < circles.size(); ++i) {
        const auto [center, extracted_radius, normal] = circles[i].get_circle();
        REQUIRE(center.x() == Approx(0.).margin(1e-7));
        REQUIRE(center.y() == Approx(0.).margin(1e-7));
        REQUIRE(center.z() == Approx(i == 0 ? 0. : height).margin(1e-7));
        REQUIRE(extracted_radius == Approx(radius).margin(1e-7));
        REQUIRE(std::abs(normal.z()) == Approx(1.).margin(1e-12));
    }

    const MeasurementResult cap_distance =
        get_measurement(circles[0], circles[1], true);
    REQUIRE(cap_distance.distance_strict.has_value());
    REQUIRE(cap_distance.distance_strict->dist == Approx(height));
    REQUIRE(can_set_xyz_distance(circles[0], circles[1]));
}
