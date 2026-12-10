#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include "libslic3r/CutSurface.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleMeshSlicer.hpp"

using namespace Slic3r;

namespace {

} // namespace

TEST_CASE("Cut mesh distinguishes coplanar and non-intersecting planes", "[Cut][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;

    indexed_triangle_set upper;
    indexed_triangle_set lower;
    cut_mesh(cube, 0., &upper, &lower);
    REQUIRE(upper.indices.size() == 12);
    REQUIRE(lower.empty());

    upper.clear();
    lower.clear();
    cut_mesh(cube, 25., &upper, &lower);
    REQUIRE(upper.empty());
    REQUIRE(lower.indices.size() == 12);
    REQUIRE(its_volume(lower) == Approx(8000.).margin(1e-3));
}

TEST_CASE("Interior cut creates closed pieces with conserved volume", "[Cut][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    indexed_triangle_set upper;
    indexed_triangle_set lower;

    cut_mesh(cube, 7.5f, &upper, &lower);

    REQUIRE_FALSE(upper.empty());
    REQUIRE_FALSE(lower.empty());
    REQUIRE(upper.indices.size() == 20);
    REQUIRE(lower.indices.size() == 20);
    REQUIRE(its_volume(upper) == Approx(5000.).margin(1e-3));
    REQUIRE(its_volume(lower) == Approx(3000.).margin(1e-3));
    REQUIRE(its_volume(upper) + its_volume(lower) ==
            Approx(its_volume(cube)).margin(1e-3));
    REQUIRE(bounding_box(upper).min.z() == Approx(7.5).margin(1e-4));
    REQUIRE(bounding_box(lower).max.z() == Approx(7.5).margin(1e-4));
}

TEST_CASE("CutSurface extracts a finite planar surface patch",
          "[CutSurface][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    ExPolygons shapes;
    shapes.emplace_back(ExPolygon({
        Point(5, 5), Point(15, 5), Point(15, 15), Point(5, 15)
    }));
    const Emboss::ProjectZ projection(21.);

    const SurfaceCut cut = cut_surface(
        shapes, std::vector<indexed_triangle_set>{cube}, projection, 0.f);

    REQUIRE_FALSE(cut.indices.empty());
    REQUIRE(cut.indices.size() >= 2);
    REQUIRE_FALSE(cut.contours.empty());
    REQUIRE(std::all_of(cut.contours.begin(), cut.contours.end(),
                        [](const SurfaceCut::Contour &contour) {
                            return contour.size() >= 3;
                        }));
    REQUIRE(std::all_of(cut.indices.begin(), cut.indices.end(),
                        [&](const Vec3i &triangle) {
                            return triangle.minCoeff() >= 0 &&
                                   triangle.maxCoeff() <
                                       static_cast<int>(cut.vertices.size());
                        }));
    const BoundingBoxf3 bounds = bounding_box(cut);
    REQUIRE(bounds.min.x() >= Approx(5.).margin(1e-4));
    REQUIRE(bounds.min.y() >= Approx(5.).margin(1e-4));
    REQUIRE(bounds.max.x() <= Approx(15.).margin(1e-4));
    REQUIRE(bounds.max.y() <= Approx(15.).margin(1e-4));
}
