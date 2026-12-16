#include <catch2/catch.hpp>

#include <array>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

#include "libslic3r/MeshBoolean.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;

namespace {

TriangleMesh shifted_cube()
{
    TriangleMesh mesh = make_cube(10., 10., 10.);
    mesh.translate(5.f, 0.f, 0.f);
    return mesh;
}

double total_volume(std::vector<TriangleMesh> &meshes)
{
    return std::accumulate(
        meshes.begin(), meshes.end(), 0.,
        [](double total, TriangleMesh &mesh) {
            return total + std::abs(mesh.volume());
        });
}

void require_volume(double volume, double expected)
{
    REQUIRE(std::isfinite(volume));
    CHECK(volume == Approx(expected).margin(expected * 0.01));
}

} // namespace

TEST_CASE("Current CGAL booleans preserve expected cube volumes",
          "[MeshBoolean][CGAL][Current]")
{
    const TriangleMesh source = make_cube(10., 10., 10.);
    const TriangleMesh cut = shifted_cube();

    TriangleMesh difference = source;
    MeshBoolean::cgal::minus(difference, cut);
    require_volume(std::abs(difference.volume()), 500.);

    TriangleMesh joined = source;
    MeshBoolean::cgal::plus(joined, cut);
    require_volume(std::abs(joined.volume()), 1500.);

    TriangleMesh common = source;
    MeshBoolean::cgal::intersect(common, cut);
    require_volume(std::abs(common.volume()), 500.);

    const auto cgal = MeshBoolean::cgal::triangle_mesh_to_cgal(joined);
    REQUIRE(cgal);
    CHECK(MeshBoolean::cgal::does_bound_a_volume(*cgal));
    CHECK_FALSE(MeshBoolean::cgal::empty(*cgal));
    const auto clone = MeshBoolean::cgal::clone(*cgal);
    REQUIRE(clone);
    CHECK(MeshBoolean::cgal::does_bound_a_volume(*clone));
}

TEST_CASE("Current MCUT fallback covers every supported boolean mode",
          "[MeshBoolean][MCUT][Current]")
{
    const TriangleMesh source = make_cube(10., 10., 10.);
    const TriangleMesh cut = shifted_cube();
    const std::array<std::pair<const char *, double>, 4> modes{{
        {"A_NOT_B", 500.}, {"B_NOT_A", 500.},
        {"UNION", 1500.}, {"INTERSECTION", 500.}
    }};

    for (const auto &[mode, volume] : modes) {
        DYNAMIC_SECTION(mode)
        {
            std::vector<TriangleMesh> output;
            std::vector<float> progress;
            bool failed = false;
            MeshBoolean::mcut::make_boolean(
                source, cut, output, mode, nullptr,
                [&progress](float value) { progress.push_back(value); },
                [&failed]() { failed = true; });
            CHECK_FALSE(failed);
            REQUIRE_FALSE(output.empty());
            require_volume(total_volume(output), volume);
            REQUIRE_FALSE(progress.empty());
            CHECK(progress.front() >= 10.f);
            CHECK(progress.back() == Approx(100.f));
        }
    }

    std::vector<TriangleMesh> cancelled;
    MeshBoolean::mcut::make_boolean(
        source, cut, cancelled, "UNION", []() { return true; });
    CHECK(cancelled.empty());
}

TEST_CASE("Current MCUT conversion round-trips disconnected components",
          "[MeshBoolean][MCUT][Conversion][Current]")
{
    TriangleMesh first = make_cube(4., 4., 4.);
    TriangleMesh second = make_cube(3., 3., 3.);
    second.translate(10.f, 0.f, 0.f);
    indexed_triangle_set merged;
    its_merge(merged, first.its);
    its_merge(merged, second.its);

    const auto converted = MeshBoolean::mcut::triangle_mesh_to_mcut(merged);
    REQUIRE(converted);
    CHECK_FALSE(MeshBoolean::mcut::empty(*converted));
    const TriangleMesh round_trip =
        MeshBoolean::mcut::mcut_to_triangle_mesh(*converted);
    CHECK(round_trip.its.vertices.size() == merged.vertices.size());
    CHECK(round_trip.its.indices.size() == merged.indices.size());

    auto empty = MeshBoolean::mcut::triangle_mesh_to_mcut(
        indexed_triangle_set{});
    REQUIRE(empty);
    CHECK(MeshBoolean::mcut::empty(*empty));
}
