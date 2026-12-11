#include <catch2/catch.hpp>

#include "libslic3r/TriangleSelector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

using namespace Slic3r;

namespace {

indexed_triangle_set make_plane(float size = 10.f)
{
    indexed_triangle_set plane;
    plane.vertices = {
        Vec3f(0.f, 0.f, 0.f),
        Vec3f(size, 0.f, 0.f),
        Vec3f(size, size, 0.f),
        Vec3f(0.f, size, 0.f)
    };
    plane.indices.emplace_back(0, 1, 2);
    plane.indices.emplace_back(0, 2, 3);
    return plane;
}

Vec3f centroid(const TriangleMesh &mesh, int facet)
{
    const stl_triangle_vertex_indices &indices = mesh.its.indices[facet];
    return (mesh.its.vertices[indices[0]] +
            mesh.its.vertices[indices[1]] +
            mesh.its.vertices[indices[2]]) / 3.f;
}

double triangle_area(const indexed_triangle_set &mesh)
{
    double area = 0.;
    for (const stl_triangle_vertex_indices &triangle : mesh.indices) {
        const Vec3f a = mesh.vertices[triangle[0]];
        const Vec3f b = mesh.vertices[triangle[1]];
        const Vec3f c = mesh.vertices[triangle[2]];
        area += 0.5 * double((b - a).cross(c - a).norm());
    }
    return area;
}

BoundingBoxf3 mesh_bounds(const indexed_triangle_set &mesh)
{
    BoundingBoxf3 box;
    for (const Vec3f &point : mesh.vertices)
        box.merge(point.cast<double>());
    return box;
}

void require_same_paint(const TriangleSelector &lhs, const TriangleSelector &rhs)
{
    for (EnforcerBlockerType state : {
             EnforcerBlockerType::NONE,
             EnforcerBlockerType::ENFORCER,
             EnforcerBlockerType::BLOCKER,
             EnforcerBlockerType::Extruder1,
             EnforcerBlockerType::Extruder3 }) {
        CHECK(lhs.num_facets(state) == rhs.num_facets(state));
        CHECK(triangle_area(lhs.get_facets(state)) ==
              Approx(triangle_area(rhs.get_facets(state))).margin(1e-5));
    }
}

} // namespace

TEST_CASE("TriangleSelector creates a clean tree for its source mesh",
          "[TriangleSelector][Current]")
{
    TriangleMesh mesh(its_make_cube(10., 10., 10.));
    TriangleSelector selector(mesh);

    REQUIRE(selector.get_orig_size_vertices() == int(mesh.its.vertices.size()));
    REQUIRE(selector.get_triangles().size() == mesh.its.indices.size());
    REQUIRE(selector.get_neighbors().size() == mesh.its.indices.size());
    REQUIRE(selector.num_facets(EnforcerBlockerType::NONE) ==
            int(mesh.its.indices.size()));
    CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) == 0);
    CHECK(selector.get_facets(EnforcerBlockerType::NONE).indices.size() ==
          mesh.its.indices.size());

    const Vec3f hit = centroid(mesh, 0);
    CHECK(selector.select_unsplit_triangle(hit, 0) == 0);
    CHECK(selector.select_unsplit_triangle(Vec3f(1e4f, 1e4f, 1e4f), 0) == -1);

    selector.set_facet(0, EnforcerBlockerType::ENFORCER);
    selector.set_facet(1, EnforcerBlockerType::BLOCKER);
    CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) == 1);
    CHECK(selector.num_facets(EnforcerBlockerType::BLOCKER) == 1);

    selector.reset();
    REQUIRE(selector.num_facets(EnforcerBlockerType::NONE) ==
            int(mesh.its.indices.size()));
    CHECK_FALSE(selector.has_facets(EnforcerBlockerType::ENFORCER));
}

TEST_CASE("TriangleSelector gathers facet states without losing geometry",
          "[TriangleSelector][Current]")
{
    TriangleMesh mesh(make_plane());
    TriangleSelector selector(mesh);
    selector.set_facet(0, EnforcerBlockerType::ENFORCER);
    selector.set_facet(1, EnforcerBlockerType::Extruder3);

    REQUIRE(selector.has_facets(EnforcerBlockerType::ENFORCER));
    CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) == 1);
    CHECK(selector.num_facets(EnforcerBlockerType::Extruder3) == 1);

    const indexed_triangle_set enforcers =
        selector.get_facets(EnforcerBlockerType::ENFORCER);
    REQUIRE(enforcers.indices.size() == 1);
    CHECK(triangle_area(enforcers) == Approx(50.));
    const BoundingBoxf3 bounds = mesh_bounds(enforcers);
    CHECK(bounds.min.isApprox(Vec3d::Zero()));
    CHECK(bounds.max == Vec3d(10., 10., 0.));

    std::vector<indexed_triangle_set> by_type;
    selector.get_facets(by_type);
    REQUIRE(by_type.size() == size_t(EnforcerBlockerType::ExtruderMax) + 1);
    CHECK(by_type[int(EnforcerBlockerType::ENFORCER)].indices.size() == 1);
    CHECK(by_type[int(EnforcerBlockerType::Extruder3)].indices.size() == 1);
    CHECK(by_type[int(EnforcerBlockerType::NONE)].indices.empty());

    selector.shift_states_above(EnforcerBlockerType::Extruder2, 1);
    CHECK(selector.num_facets(EnforcerBlockerType::Extruder3) == 0);
    CHECK(selector.num_facets(EnforcerBlockerType::Extruder4) == 1);

    selector.replace_state(EnforcerBlockerType::Extruder4,
                           EnforcerBlockerType::BLOCKER);
    selector.fill_unpainted(EnforcerBlockerType::Extruder1);
    CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) == 1);
    CHECK(selector.num_facets(EnforcerBlockerType::BLOCKER) == 1);
    CHECK(selector.num_facets(EnforcerBlockerType::Extruder1) == 1);
}

TEST_CASE("TriangleSelector patch insertion optionally divides a facet",
          "[TriangleSelector][Current]")
{
    TriangleMesh mesh(make_plane());
    const Vec3f center(2.f, 1.f, 0.f);
    const Vec3f camera(2.f, 2.f, 20.f);
    const Transform3d identity = Transform3d::Identity();
    const double full_area = triangle_area(mesh.its);

    SECTION("a brush without splitting paints whole intersected facets")
    {
        TriangleSelector selector(mesh);
        selector.select_patch(
            0,
            TriangleSelector::SinglePointCursor::cursor_factory(
                center, camera, 2.5f, TriangleSelector::SPHERE, identity,
                TriangleSelector::ClippingPlane()),
            EnforcerBlockerType::ENFORCER, identity, false);
        CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) > 0);
        CHECK(selector.get_triangles().size() == mesh.its.indices.size());
        CHECK(triangle_area(selector.get_facets(EnforcerBlockerType::ENFORCER)) ==
              Approx(100.));
    }

    SECTION("a splitting brush creates deterministic subfacet paint")
    {
        TriangleSelector selector(mesh);
        selector.select_patch(
            0,
            TriangleSelector::SinglePointCursor::cursor_factory(
                center, camera, 2.5f, TriangleSelector::SPHERE, identity,
                TriangleSelector::ClippingPlane()),
            EnforcerBlockerType::ENFORCER, identity, true);

        const indexed_triangle_set painted =
            selector.get_facets(EnforcerBlockerType::ENFORCER);
        const double painted_area = triangle_area(painted);
        CHECK(selector.get_triangles().size() > mesh.its.indices.size());
        CHECK(painted_area > 0.);
        CHECK(painted_area < full_area);
        CHECK(mesh_bounds(painted).max.x() < 10.);
        CHECK(selector.select_unsplit_triangle(center, 0) >= 0);
    }
}

TEST_CASE("TriangleSelector seed and bucket fills select then apply leaves",
          "[TriangleSelector][Current]")
{
    TriangleMesh plane(make_plane());

    SECTION("seed fill follows a coplanar component")
    {
        TriangleSelector selector(plane);
        selector.seed_fill_select_triangles(
            centroid(plane, 0), 0, Transform3d::Identity(),
            TriangleSelector::ClippingPlane(), 1.f);
        CHECK(selector.get_seed_fill_contour().empty());
        int state = -1;
        const indexed_triangle_set selected = selector.get_seed_fill_mesh(state);
        CHECK(state == int(EnforcerBlockerType::NONE));
        CHECK(selected.indices.size() == plane.its.indices.size());

        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::ENFORCER);
        CHECK(selector.num_facets(EnforcerBlockerType::ENFORCER) == 2);
        CHECK(selector.get_seed_fill_contour().empty());
    }

    SECTION("bucket fill can stay on one leaf")
    {
        TriangleSelector selector(plane);
        selector.bucket_fill_select_triangles(
            centroid(plane, 0), 0, TriangleSelector::ClippingPlane(), -1.f,
            false);
        int state = -1;
        CHECK(selector.get_seed_fill_mesh(state).indices.size() == 2);
        CHECK_FALSE(selector.get_seed_fill_contour().empty());
        selector.seed_fill_apply_on_triangles(EnforcerBlockerType::BLOCKER);
        CHECK(selector.num_facets(EnforcerBlockerType::BLOCKER) == 1);
        CHECK(selector.num_facets(EnforcerBlockerType::NONE) == 1);
    }
}

TEST_CASE("TriangleSelector subdivision and strict gathering repair T-joints",
          "[TriangleSelector][Current]")
{
    TriangleMesh mesh(make_plane());
    TriangleSelector selector(mesh);

    auto evaluator =
        [](int, const std::array<Vec3f, 3> &vertices)
            -> TriangleSelector::FacetSubdivisionMeasurement {
        const float center_x =
            (vertices[0].x() + vertices[1].x() + vertices[2].x()) / 3.f;
        const double area =
            0.5 * double((vertices[1] - vertices[0])
                             .cross(vertices[2] - vertices[0]).norm());
        return {
            center_x < 4.f ? EnforcerBlockerType::ENFORCER
                           : EnforcerBlockerType::NONE,
            area,
            area
        };
    };

    const TriangleSelector::FacetSubdivisionResult result =
        selector.set_facets_with_subdivision(
            {0}, evaluator, 4, 0., 0., 1);
    CHECK(result.nodes_created == 4);
    CHECK(result.depth_limit_reached);
    CHECK_FALSE(result.node_budget_exhausted);
    CHECK(selector.get_facets(EnforcerBlockerType::ENFORCER).indices.size() > 0);
    CHECK(selector.get_facets(EnforcerBlockerType::NONE).indices.size() > 0);

    const indexed_triangle_set loose =
        selector.get_facets_strict(EnforcerBlockerType::NONE);
    CHECK(loose.indices.size() >
          selector.get_facets(EnforcerBlockerType::NONE).indices.size());
    CHECK(triangle_area(selector.get_facets(EnforcerBlockerType::ENFORCER)) +
              triangle_area(selector.get_facets(EnforcerBlockerType::NONE)) ==
          Approx(100.));
}

TEST_CASE("TriangleSelector region painting observes bounds, budgets and transforms",
          "[TriangleSelector][RegionPaint][Current]")
{
    SECTION("partial coverage refines only as far as the semantic depth budget")
    {
        TriangleMesh mesh(make_plane());
        TriangleSelector selector(mesh);
        auto coverage = [](const std::array<Vec3f, 3> &vertices) {
            const auto [min_it, max_it] = std::minmax_element(
                vertices.begin(), vertices.end(),
                [](const Vec3f &a, const Vec3f &b) { return a.x() < b.x(); });
            if (max_it->x() <= 4.f)
                return TriangleSelector::RegionCoverage::Full;
            if (min_it->x() >= 4.f)
                return TriangleSelector::RegionCoverage::None;
            return TriangleSelector::RegionCoverage::Partial;
        };

        const TriangleSelector::RegionPaintResult result =
            selector.paint_region(
                {0}, coverage, EnforcerBlockerType::ENFORCER, 0.5f, 4, 3);
        CHECK(result.facets_touched == 1);
        CHECK(result.node_budget_exhausted);
        CHECK(result.nodes_created == 4);
        const indexed_triangle_set painted =
            selector.get_facets(EnforcerBlockerType::ENFORCER);
        CHECK_FALSE(painted.indices.empty());
        CHECK(triangle_area(painted) > 0.);
        CHECK(triangle_area(painted) < 100.);
    }

    SECTION("world-space edge limits can stop a mesh-local split")
    {
        TriangleMesh mesh(make_plane(1.f));
        auto always_partial = [](const std::array<Vec3f, 3> &) {
            return TriangleSelector::RegionCoverage::Partial;
        };
        TriangleSelector local(mesh);
        TriangleSelector shrunk(mesh);
        const TriangleSelector::RegionPaintResult local_result =
            local.paint_region(
                {0}, always_partial, EnforcerBlockerType::ENFORCER,
                0.2f, 4, 1);

        Transform3f scale = Transform3f::Identity();
        scale(0, 0) = 0.1f;
        scale(1, 1) = 0.1f;
        scale(2, 2) = 0.1f;
        const TriangleSelector::RegionPaintResult transformed_result =
            shrunk.paint_region(
                {0}, always_partial, EnforcerBlockerType::ENFORCER,
                0.2f, 4, 1, nullptr, nullptr, &scale);

        CHECK(local_result.nodes_created > 0);
        CHECK(transformed_result.nodes_created == 0);
        CHECK(shrunk.num_facets(EnforcerBlockerType::ENFORCER) == 2);
        CHECK(shrunk.num_facets(EnforcerBlockerType::NONE) == 0);
    }
}

TEST_CASE("TriangleSelector serializes split trees and supports compacting",
          "[TriangleSelector][Current]")
{
    TriangleMesh mesh(make_plane());
    TriangleSelector source(mesh);
    source.paint_region(
        {0},
        [](const std::array<Vec3f, 3> &vertices) {
            return vertices[0].x() < 6.f && vertices[1].x() < 6.f &&
                           vertices[2].x() < 6.f
                       ? TriangleSelector::RegionCoverage::Full
                       : TriangleSelector::RegionCoverage::Partial;
        },
        EnforcerBlockerType::Extruder3, 1.f, 32, 2);
    source.set_facet(1, EnforcerBlockerType::BLOCKER);

    const auto data = source.serialize();
    REQUIRE(data.first.size() >= 2);
    REQUIRE(data.second.size() >= 4);
    CHECK(TriangleSelector::has_facets(
        data, EnforcerBlockerType::Extruder3));

    TriangleSelector restored(mesh);
    restored.deserialize(data);
    require_same_paint(source, restored);
    const std::size_t compact_before = restored.get_triangles().size();
    restored.set_facet(0, EnforcerBlockerType::NONE);
    restored.garbage_collect();
    CHECK(restored.get_triangles().size() <= compact_before);
    CHECK(restored.num_facets(EnforcerBlockerType::BLOCKER) == 1);
    CHECK(restored.num_facets(EnforcerBlockerType::NONE) == 1);
}

TEST_CASE("TriangleSelector cursors honor clipping and uniform scaling",
          "[TriangleSelector][Cursor][Current]")
{
    TriangleSelector::ClippingPlane clip({1.f, 0.f, 0.f, 1.f});
    Transform3d scale_twice = Transform3d::Identity();
    scale_twice.linear() *= 2.;
    const Vec3f camera(0.f, 0.f, 10.f);

    TriangleSelector::Sphere sphere(
        Vec3f(0.f, 0.f, 0.f), camera, 3.f, scale_twice, clip);
    CHECK_FALSE(sphere.is_mesh_point_inside(Vec3f(1.2f, 0.f, 0.f)));
    CHECK(sphere.is_mesh_point_inside(Vec3f(0.75f, 0.f, 0.f)));
    CHECK_FALSE(sphere.is_mesh_point_inside(Vec3f(1.6f, 0.f, 0.f)));
    CHECK(sphere.is_mesh_point_inside(Vec3f(-0.5f, 0.f, 0.f)));
}
