#include <catch2/catch.hpp>

#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <vector>

using namespace Slic3r;

namespace {

indexed_triangle_set make_plane()
{
    return {
        {{0, 1, 2}, {0, 2, 3}},
        {{0.f, 0.f, 0.f}, {2.f, 0.f, 0.f},
         {2.f, 3.f, 0.f}, {0.f, 3.f, 0.f}}
    };
}

void require_vec(const Vec3d &actual, const Vec3d &expected, double margin = 1e-5)
{
    REQUIRE((actual - expected).cwiseAbs().maxCoeff() <= margin);
}

struct RemoveFile
{
    const char *path;
    ~RemoveFile() { std::remove(path); }
};

} // namespace

TEST_CASE("TriangleMesh transforms geometry and cached bounds coherently",
          "[TriangleMesh][Current]")
{
    TriangleMesh mesh = make_cube(2., 3., 4.);
    mesh.scale(Vec3f(2.f, 0.5f, 1.f));
    mesh.translate(Vec3f(1.f, 2.f, -1.f));

    require_vec(mesh.size(), Vec3d(4., 1.5, 4.));
    require_vec(mesh.center(), Vec3d(3., 2.75, 1.));
    REQUIRE(mesh.volume() == Approx(24.).margin(1e-4));

    mesh.rotate_z(float(PI / 2.));
    require_vec(mesh.size(), Vec3d(1.5, 4., 4.));
    require_vec(mesh.center(), Vec3d(-2.75, 3., 1.), 1e-4);

    mesh.align_to_origin();
    REQUIRE(mesh.bounding_box().min == Vec3d::Zero());

    Matrix3d reflection = Matrix3d::Identity();
    reflection(0, 0) = -1.;
    mesh.transform(reflection, true);
    CHECK(mesh.volume() == Approx(24.).margin(1e-4));
    CHECK(mesh.stats().manifold());
    CHECK_FALSE(mesh.stats().has_any_issue());

    Transform3d shifted = Transform3d::Identity();
    shifted.translation() = Vec3d(10., -3., 2.);
    const BoundingBoxf3 moved = mesh.transformed_bounding_box(shifted);
    CHECK((moved.min - Vec3d(8.5, -3., 2.)).cwiseAbs().maxCoeff() < 1e-5);
    CHECK((moved.max - Vec3d(10., 1., 6.)).cwiseAbs().maxCoeff() < 1e-5);
}

TEST_CASE("TriangleMesh merges disconnected solids and splits them back",
          "[TriangleMesh][Current]")
{
    TriangleMesh combined = make_cube(2., 2., 2.);
    TriangleMesh second = make_cube(3., 2., 4.);
    second.translate(10.f, 0.f, 0.f);
    combined.merge(second);

    REQUIRE(combined.is_splittable());
    CHECK(combined.stats().number_of_parts == 2);
    CHECK(combined.facets_count() == 24);
    CHECK(combined.volume() == Approx(32.).margin(1e-4));

    std::vector<std::unordered_map<int, int>> relationships;
    std::vector<TriangleMesh> parts =
        combined.split_and_save_relationship(relationships);
    REQUIRE(parts.size() == 2);
    REQUIRE(relationships.size() == 2);
    CHECK(parts.front().volume() == Approx(8.).margin(1e-4));
    CHECK(parts.back().volume() == Approx(24.).margin(1e-4));
    CHECK(parts.front().facets_count() == 12);
    CHECK(parts.back().facets_count() == 12);
    CHECK(std::all_of(relationships.begin(), relationships.end(),
                      [](const auto &mapping) { return mapping.size() == 12; }));
}

TEST_CASE("TriangleMesh reports normals volume and diagnostics for synthetic meshes",
          "[TriangleMesh][Current]")
{
    indexed_triangle_set plane_its = make_plane();
    TriangleMesh plane(plane_its);
    const std::vector<Vec3f> normals = its_face_normals(plane.its);

    REQUIRE(normals.size() == 2);
    CHECK(normals[0].isApprox(Vec3f::UnitZ()));
    CHECK(normals[1].isApprox(Vec3f::UnitZ()));
    CHECK(plane.volume() == Approx(0.));
    CHECK(its_average_edge_length(plane.its) ==
          Approx((10. + 2. * std::sqrt(13.)) / 6.).margin(1e-5));
    CHECK(plane.stats().open_edges == 4);
    CHECK(plane.stats().number_of_parts == 1);
    CHECK(plane.stats().manifold());
    CHECK(plane.stats().has_open_edges());

    TriangleMesh cube = make_cube(2., 3., 4.);
    CHECK(cube.volume() == Approx(24.).margin(1e-4));
    CHECK(cube.stats().volume == Approx(24.).margin(1e-4));
    CHECK(cube.stats().number_of_facets == 12);
    CHECK(cube.stats().number_of_parts == 1);
    CHECK(cube.stats().open_edges == 0);
    CHECK_FALSE(cube.stats().has_any_issue());
}

TEST_CASE("TriangleMesh slicing preserves planar area and outside-plane state",
          "[TriangleMesh][Current]")
{
    TriangleMesh cube = make_cube(2., 3., 4.);
    const std::vector<ExPolygons> slices = cube.slice({-1., 1.5, 5.});

    REQUIRE(slices.size() == 3);
    CHECK(slices[0].empty());
    REQUIRE(slices[1].size() == 1);
    CHECK(std::abs(double(slices[1][0].area()) * SCALING_FACTOR * SCALING_FACTOR) ==
          Approx(6.).margin(1e-3));
    CHECK(slices[2].empty());
}

TEST_CASE("TriangleMesh convex hulls retain the synthetic extents",
          "[TriangleMesh][Current]")
{
    TriangleMesh cube = make_cube(2., 3., 4.);
    Polygon projection = cube.convex_hull();
    REQUIRE(projection.points.size() == 4);
    const std::vector<Point> expected{
        Point::new_scale(0., 0.), Point::new_scale(2., 0.),
        Point::new_scale(2., 3.), Point::new_scale(0., 3.)
    };
    for (const Point &point : expected)
        CHECK(std::find(projection.points.begin(), projection.points.end(), point) !=
              projection.points.end());

    TriangleMesh hull = cube.convex_hull_3d();
    CHECK_FALSE(hull.empty());
    CHECK(hull.volume() == Approx(cube.volume()).margin(1e-3));
    require_vec(hull.bounding_box().min, Vec3d::Zero());
    require_vec(hull.bounding_box().max, Vec3d(2., 3., 4.));
}

TEST_CASE("TriangleMesh STL roundtrip preserves indexed topology",
          "[TriangleMesh][Current][STL]")
{
    const char *ascii_path = "current_triangle_mesh_ascii_test.stl";
    const char *binary_path = "current_triangle_mesh_binary_test.stl";
    RemoveFile remove_ascii{ascii_path};
    RemoveFile remove_binary{binary_path};

    TriangleMesh source = make_cube(2., 3., 4.);
    REQUIRE(source.write_ascii(ascii_path));
    REQUIRE(source.write_binary(binary_path));

    for (const char *path : {ascii_path, binary_path}) {
        TriangleMesh restored;
        REQUIRE(restored.ReadSTLFile(path));
        CHECK(restored.its.indices.size() == source.its.indices.size());
        CHECK(restored.its.vertices.size() == source.its.vertices.size());
        CHECK(restored.volume() == Approx(source.volume()).margin(1e-3));
        require_vec(restored.bounding_box().min, Vec3d::Zero());
        require_vec(restored.bounding_box().max, Vec3d(2., 3., 4.));

        stl_file raw;
        REQUIRE(stl_open(&raw, path));
        indexed_triangle_set converted;
        stl_generate_shared_vertices(&raw, converted);
        CHECK(converted.indices.size() == 12);
        CHECK(converted.vertices.size() >= 8);
        CHECK(converted.vertices.size() <= 36);
        CHECK(its_volume(converted) == Approx(24.).margin(1e-3));
    }
}

TEST_CASE("TriangleMesh STL import repairs reversed facets and supports empty STL",
          "[TriangleMesh][Current][STL]")
{
    const char *path = "current_triangle_mesh_repair_test.stl";
    RemoveFile remove_file{path};
    REQUIRE(make_cube(2., 2., 2.).write_binary(path));

    stl_file raw;
    REQUIRE(stl_open(&raw, path));
    stl_reverse_all_facets(&raw);
    TriangleMesh repaired;
    REQUIRE(repaired.from_stl(raw, true));
    CHECK(repaired.volume() == Approx(8.).margin(1e-4));
    CHECK_FALSE(repaired.stats().has_any_issue());

    stl_file empty_stl;
    empty_stl.stats.number_of_facets = 0;
    TriangleMesh empty;
    REQUIRE(empty.from_stl(empty_stl, true));
    CHECK(empty.empty());
    CHECK(empty.volume() == Approx(0.));
    CHECK(empty.stats().number_of_facets == 0);
}

TEST_CASE("TriangleMesh repair helpers compact valid indexed data",
          "[TriangleMesh][Current]")
{
    indexed_triangle_set mesh = make_plane();
    mesh.vertices.push_back(mesh.vertices[0]);
    mesh.vertices.push_back(mesh.vertices[1]);
    mesh.indices.push_back(Vec3i(4, 5, 1));
    mesh.indices.push_back(Vec3i(0, 0, 1));
    mesh.vertices.push_back(Vec3f(99.f, 99.f, 99.f));

    CHECK(its_merge_vertices(mesh) == 2);
    REQUIRE(mesh.vertices.size() == 5);
    CHECK(its_remove_degenerate_faces(mesh) == 2);
    CHECK(mesh.indices.size() == 2);
    CHECK(its_compactify_vertices(mesh) == 1);
    CHECK(mesh.vertices.size() == 4);
    CHECK(its_num_open_edges(mesh) == 4);
    CHECK(its_number_of_patches(mesh) == 1);
}

TEST_CASE("TriangleMesh handles empty and unavailable inputs deterministically",
          "[TriangleMesh][Current]")
{
    TriangleMesh empty;
    CHECK(empty.empty());
    CHECK(empty.facets_count() == 0);
    CHECK(empty.volume() == Approx(0.));
    CHECK(empty.size() == Vec3d::Zero());
    CHECK(empty.memsize() >= sizeof(TriangleMeshStats));
    CHECK(empty.slice({0.}).size() == 1);
    CHECK(empty.slice({0.}).front().empty());
    CHECK(its_face_normals(empty.its).empty());
    CHECK(its_average_edge_length(empty.its) == 0.f);
    CHECK(its_merge_vertices(empty.its) == 0);
    CHECK(its_remove_degenerate_faces(empty.its) == 0);
    CHECK(its_compactify_vertices(empty.its) == 0);

    TriangleMesh unavailable;
    CHECK_FALSE(unavailable.ReadSTLFile("current_triangle_mesh_does_not_exist.stl"));
    CHECK(unavailable.empty());
    CHECK(unavailable.volume() == Approx(0.));
    CHECK_FALSE(its_store_triangle(empty.its,
                                  "current_triangle_mesh_unexpected.obj", 0));
}
