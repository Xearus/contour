#include <catch2/catch.hpp>

#include "libslic3r/CutSurface.hpp"
#include "libslic3r/CutUtils.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleMeshSlicer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

using namespace Slic3r;

namespace {

bool finite(const indexed_triangle_set &mesh)
{
    return std::all_of(mesh.vertices.begin(), mesh.vertices.end(),
                       [](const Vec3f &v) { return v.allFinite(); });
}

double surface_area(const indexed_triangle_set &mesh)
{
    double result = 0.;
    for (const stl_triangle_vertex_indices &triangle : mesh.indices) {
        const Vec3f a = mesh.vertices[triangle[0]];
        const Vec3f b = mesh.vertices[triangle[1]];
        const Vec3f c = mesh.vertices[triangle[2]];
        result += 0.5 * double((b - a).cross(c - a).norm());
    }
    return result;
}

double solid_volume(const indexed_triangle_set &mesh)
{
    return std::abs(its_volume(mesh));
}

ModelObject *add_cube_object(Model &model, const Vec3d &size = Vec3d(20., 20., 20.))
{
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(size.x(), size.y(), size.z()));
    object->add_instance();
    return object;
}

Transform3d plane_at(double z)
{
    Transform3d result = Transform3d::Identity();
    result.translation().z() = z;
    return result;
}

void require_dimensions(const BoundingBoxf3 &bounds, const Vec3d &expected,
                        double margin = 1e-3)
{
    CHECK(bounds.size().x() == Approx(expected.x()).margin(margin));
    CHECK(bounds.size().y() == Approx(expected.y()).margin(margin));
    CHECK(bounds.size().z() == Approx(expected.z()).margin(margin));
}

void require_finite_valid_indices(const indexed_triangle_set &mesh)
{
    REQUIRE(finite(mesh));
    REQUIRE(std::all_of(mesh.indices.begin(), mesh.indices.end(),
                        [&mesh](const Vec3i &triangle) {
                            return triangle.minCoeff() >= 0 &&
                                   triangle.maxCoeff() <
                                       static_cast<int>(mesh.vertices.size());
                        }));
}

} // namespace

TEST_CASE("Current cut clipping creates finite closed disjoint halves",
          "[CutUtils][Cut][Clipping][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    indexed_triangle_set upper;
    indexed_triangle_set lower;
    std::vector<int> upper_source_faces;
    std::vector<int> lower_source_faces;
    std::vector<int> progress;

    cut_mesh(cube, 7.5f, &upper, &lower, true, &upper_source_faces,
             &lower_source_faces, [&](int value) { progress.push_back(value); });

    require_finite_valid_indices(upper);
    require_finite_valid_indices(lower);
    REQUIRE(upper_source_faces.size() == upper.indices.size());
    REQUIRE(lower_source_faces.size() == lower.indices.size());
    REQUIRE(upper.indices.size() == 20);
    REQUIRE(lower.indices.size() == 20);
    CHECK(solid_volume(upper) == Approx(5000.).margin(1e-3));
    CHECK(solid_volume(lower) == Approx(3000.).margin(1e-3));
    CHECK(solid_volume(upper) + solid_volume(lower) ==
          Approx(8000.).margin(1e-3));
    require_dimensions(bounding_box(upper), Vec3d(20., 20., 12.5));
    require_dimensions(bounding_box(lower), Vec3d(20., 20., 7.5));
    CHECK(bounding_box(upper).min.z() == Approx(7.5).margin(1e-4));
    CHECK(bounding_box(lower).max.z() == Approx(7.5).margin(1e-4));
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.front() == 0);
    CHECK(progress.back() == 100);
    CHECK(std::is_sorted(progress.begin(), progress.end()));

    SECTION("an open cap request still returns the complementary volumes")
    {
        indexed_triangle_set open_upper;
        indexed_triangle_set open_lower;
        cut_mesh(cube, 7.5f, &open_upper, &open_lower, false);
        require_finite_valid_indices(open_upper);
        require_finite_valid_indices(open_lower);
        CHECK(open_upper.indices.size() < upper.indices.size());
        CHECK(open_lower.indices.size() < lower.indices.size());
        require_dimensions(bounding_box(open_upper), Vec3d(20., 20., 12.5));
        require_dimensions(bounding_box(open_lower), Vec3d(20., 20., 7.5));
    }
}

TEST_CASE("Current arbitrary plane clipping conserves cube volume",
          "[CutUtils][Cut][Plane][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    const std::array<Vec3d, 4> vertical_plane{{
        Vec3d(10., -5., -5.), Vec3d(10., 25., -5.),
        Vec3d(10., 25., 25.), Vec3d(10., -5., 25.)
    }};
    indexed_triangle_set side_a;
    indexed_triangle_set side_b;

    cut_mesh(cube, vertical_plane, &side_a, &side_b, true);

    require_finite_valid_indices(side_a);
    require_finite_valid_indices(side_b);
    CHECK(solid_volume(side_a) == Approx(4000.).margin(1e-3));
    CHECK(solid_volume(side_b) == Approx(4000.).margin(1e-3));
    const BoundingBoxf3 bounds_a = bounding_box(side_a);
    const BoundingBoxf3 bounds_b = bounding_box(side_b);
    CHECK(bounds_a.size().x() == Approx(10.).margin(1e-3));
    CHECK(bounds_b.size().x() == Approx(10.).margin(1e-3));
    CHECK(std::max(bounds_a.min.x(), bounds_b.min.x()) ==
          Approx(std::min(bounds_a.max.x(), bounds_b.max.x())).margin(1e-3));
}

TEST_CASE("Current invalid cut planes produce empty finite results",
          "[CutUtils][Cut][InvalidPlane][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    for (const float z : {-1.f, 21.f, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()}) {
        indexed_triangle_set upper;
        indexed_triangle_set lower;
        cut_mesh(cube, z, &upper, &lower);

        if (z < 0.f) {
            CHECK(upper.indices.size() == cube.indices.size());
            CHECK(solid_volume(upper) == Approx(8000.).margin(1e-3));
            CHECK(lower.empty());
        } else if (std::isfinite(z)) {
            CHECK(upper.empty());
            CHECK(lower.indices.size() == cube.indices.size());
            CHECK(solid_volume(lower) == Approx(8000.).margin(1e-3));
        } else if (std::isinf(z)) {
            CHECK(upper.empty());
            CHECK(lower.indices.size() == cube.indices.size());
            CHECK(solid_volume(lower) == Approx(8000.).margin(1e-3));
        } else {
            CHECK(upper.empty());
            CHECK(lower.empty());
        }
        require_finite_valid_indices(upper);
        require_finite_valid_indices(lower);
    }
}

TEST_CASE("Current Cut exposes two transformed parts and cancellation",
          "[CutUtils][Cut][Part][Current]")
{
    Model model;
    ModelObject *source = add_cube_object(model);

    Cut cut(source, 0, plane_at(7.5), ModelObjectCutAttribute::KeepUpper |
                                      ModelObjectCutAttribute::KeepLower);
    std::vector<int> progress;
    cut.set_progress([&](int value, const char *) { progress.push_back(value); },
                     [] { return false; });
    const ModelObjectPtrs &parts = cut.perform_with_plane();

    REQUIRE(parts.size() == 2);
    REQUIRE(source->volumes.size() == 1);
    REQUIRE(std::all_of(parts.begin(), parts.end(), [](const ModelObject *part) {
        return part->volumes.size() == 1;
    }));
    const indexed_triangle_set upper = parts[0]->volumes[0]->mesh().its;
    const indexed_triangle_set lower = parts[1]->volumes[0]->mesh().its;
    require_finite_valid_indices(upper);
    require_finite_valid_indices(lower);
    CHECK(solid_volume(upper) == Approx(5000.).margin(1e-3));
    CHECK(solid_volume(lower) == Approx(3000.).margin(1e-3));
    CHECK(parts[0]->instance_bounding_box(0).min.z() ==
          Approx(parts[1]->instance_bounding_box(0).max.z()).margin(1e-3));
    CHECK(parts[0]->instance_bounding_box(0).size().z() ==
          Approx(12.5).margin(1e-3));
    CHECK(parts[1]->instance_bounding_box(0).size().z() ==
          Approx(7.5).margin(1e-3));
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.front() == 0);
    CHECK(progress.back() == 100);
    CHECK(std::is_sorted(progress.begin(), progress.end()));
    CHECK_FALSE(cut.was_canceled());

    Cut canceled(source, 0, plane_at(10.),
                 ModelObjectCutAttribute::KeepUpper |
                 ModelObjectCutAttribute::KeepLower);
    canceled.set_progress(nullptr, [] { return true; });
    CHECK(canceled.perform_with_plane().empty());
    CHECK(canceled.was_canceled());
}

TEST_CASE("Current Cut distributes selected parts and joins cut-to-parts halves",
          "[CutUtils][Cut][Part][Current]")
{
    Model contour_model;
    ModelObject *contour_source = contour_model.add_object();
    contour_source->add_volume(make_cube(8., 9., 10.));
    ModelVolume *second =
        contour_source->add_volume(make_cube(6., 7., 8.));
    second->set_offset(Vec3d(20., 0., 0.));
    contour_source->add_instance();
    Cut contour_cut(contour_source, 0, plane_at(0.),
                    ModelObjectCutAttribute::KeepUpper |
                    ModelObjectCutAttribute::KeepLower);
    const ModelObjectPtrs &contour_parts =
        contour_cut.perform_by_contour({{true, false}, {false, false}}, 0);
    REQUIRE(contour_parts.size() == 2);
    CHECK(contour_parts[0]->parts_count() == 1);
    CHECK(contour_parts[1]->parts_count() == 1);
    CHECK(solid_volume(contour_parts[0]->volumes[0]->mesh().its) ==
          Approx(720.).margin(1e-3));
    CHECK(solid_volume(contour_parts[1]->volumes[0]->mesh().its) ==
          Approx(336.).margin(1e-3));

    Model plane_model;
    ModelObject *plane_source = add_cube_object(plane_model);
    Cut plane_cut(plane_source, 0, plane_at(10.),
                  ModelObjectCutAttribute::KeepUpper |
                  ModelObjectCutAttribute::KeepLower |
                  ModelObjectCutAttribute::CutToParts);
    const ModelObjectPtrs &plane_parts = plane_cut.perform_with_plane();
    REQUIRE(plane_parts.size() == 1);
    REQUIRE(plane_parts.front()->volumes.size() == 2);
    CHECK(solid_volume(plane_parts.front()->volumes[0]->mesh().its) ==
          Approx(4000.).margin(1e-3));
    CHECK(solid_volume(plane_parts.front()->volumes[1]->mesh().its) ==
          Approx(4000.).margin(1e-3));
    for (const ModelVolume *volume : plane_parts.front()->volumes)
        require_finite_valid_indices(volume->mesh().its);
}

TEST_CASE("Current connector primitives and connector cutting remain finite",
          "[CutUtils][Connector][Triangle][Current]")
{
    for (const CutConnectorShape shape : {
             CutConnectorShape::Triangle, CutConnectorShape::Square,
             CutConnectorShape::Hexagon, CutConnectorShape::Circle}) {
        const indexed_triangle_set connector =
            ModelObject::get_connector_mesh(
                CutConnectorAttributes(CutConnectorType::Plug,
                                       CutConnectorStyle::Prizm, shape),
                CutConnectorParas{});
        require_finite_valid_indices(connector);
        CHECK(solid_volume(connector) > 0.);
        CHECK(bounding_box(connector).size().z() == Approx(1.).margin(1e-4));
    }

    Model model;
    ModelObject *source = add_cube_object(model);
    source->cut_connectors.emplace_back(
        Vec3d::Zero(), Transform3d::Identity(), 2.f, 4.f, 0.f, 0.f,
        CutConnectorAttributes(CutConnectorType::Plug,
                               CutConnectorStyle::Prizm,
                               CutConnectorShape::Circle));
    source->apply_cut_connectors("plug");
    REQUIRE(source->volumes.size() == 2);
    ModelVolume *connector = source->volumes.back();
    REQUIRE(connector->cut_info.is_connector);
    CHECK_FALSE(connector->cut_info.is_processed);
    CHECK(connector->type() == ModelVolumeType::NEGATIVE_VOLUME);
    require_dimensions(connector->mesh().bounding_box(),
                       Vec3d(2., 2., 1.), 1e-4);

    Cut cut(source, 0, plane_at(10.),
            ModelObjectCutAttribute::KeepUpper |
            ModelObjectCutAttribute::KeepLower);
    const ModelObjectPtrs &parts = cut.perform_with_plane();
    REQUIRE(parts.size() == 2);
    REQUIRE(parts[0]->volumes.size() >= 2);
    REQUIRE(parts[1]->volumes.size() >= 2);
    CHECK(std::count_if(parts[0]->volumes.begin(), parts[0]->volumes.end(),
                        [](const ModelVolume *v) {
                            return v->cut_info.is_connector;
                        }) == 1);
    CHECK(std::count_if(parts[1]->volumes.begin(), parts[1]->volumes.end(),
                        [](const ModelVolume *v) {
                            return v->cut_info.is_connector;
                        }) == 1);
    for (const ModelObject *part : parts)
        for (const ModelVolume *volume : part->volumes)
            require_finite_valid_indices(volume->mesh().its);
}

TEST_CASE("Current CutSurface masks areas and rebuilds finite prisms",
          "[CutUtils][CutSurface][Area][Triangle][Current]")
{
    const indexed_triangle_set cube = make_cube(20., 20., 20.).its;
    ExPolygons shapes;
    shapes.emplace_back(ExPolygon({
        Point(5., 5.), Point(15., 5.), Point(15., 15.), Point(5., 15.)
    }));
    const Emboss::ProjectZ projection(21.);

    const std::vector<bool> mask(cube.indices.size(),
                                 true);
    const indexed_triangle_set copied = its_mask(cube, mask);
    CHECK(copied.indices.size() == cube.indices.size());
    CHECK(surface_area(copied) == Approx(surface_area(cube)).margin(1e-4));

    const SurfaceCut patch = cut_surface(
        shapes, std::vector<indexed_triangle_set>{cube}, projection, 0.f);
    require_finite_valid_indices(patch);
    REQUIRE_FALSE(patch.contours.empty());
    CHECK(surface_area(patch) == Approx(100.).margin(1e-3));
    const BoundingBoxf3 patch_bounds = bounding_box(patch);
    CHECK(patch_bounds.min.x() == Approx(5.).margin(1e-4));
    CHECK(patch_bounds.max.x() == Approx(15.).margin(1e-4));
    CHECK(patch_bounds.min.y() == Approx(5.).margin(1e-4));
    CHECK(patch_bounds.max.y() == Approx(15.).margin(1e-4));

    const indexed_triangle_set prism =
        cut2model(patch, Emboss::ProjectZ(19.));
    require_finite_valid_indices(prism);
    require_dimensions(bounding_box(prism), Vec3d(10., 10., 1.));
    CHECK(solid_volume(prism) == Approx(100.).margin(2e-2));

    const indexed_triangle_set area =
        its_cut_AoI(cube, BoundingBox(Point(5., 5.), Point(15., 15.)),
                    projection);
    require_finite_valid_indices(area);
    REQUIRE_FALSE(area.empty());
    CHECK(area.indices.size() < cube.indices.size());
    CHECK(surface_area(area) > 0.);
}
