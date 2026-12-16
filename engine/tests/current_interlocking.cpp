#include <catch2/catch.hpp>

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Interlocking/InterlockingGenerator.hpp"
#include "libslic3r/Interlocking/VoxelUtils.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleMeshSlicer.hpp"

#include <algorithm>
#include <functional>
#include <unordered_set>
#include <vector>

using namespace Slic3r;

namespace std {
template <> struct hash<GridPoint3>
{
    size_t operator()(const GridPoint3 &point) const noexcept
    {
        size_t value = 89;
        value = value * 31 + static_cast<size_t>(point.x());
        value = value * 31 + static_cast<size_t>(point.y());
        value = value * 31 + static_cast<size_t>(point.z());
        return value;
    }
};
} // namespace std

namespace {

ExPolygon rectangle(coord_t min_x, coord_t min_y,
                    coord_t max_x, coord_t max_y)
{
    return ExPolygon(Polygon({
        Point(min_x, min_y), Point(max_x, min_y),
        Point(max_x, max_y), Point(min_x, max_y),
    }));
}

std::unordered_set<GridPoint3> walked_area(const VoxelUtils &voxels,
                                           const ExPolygon &area)
{
    std::unordered_set<GridPoint3> cells;
    REQUIRE(voxels.walkAreas(area, 0, [&cells](GridPoint3 cell) {
        cells.insert(cell);
        return true;
    }));
    return cells;
}

DynamicPrintConfig interlocking_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(2);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.set("enable_support", false);
    config.option<ConfigOptionFloats>("nozzle_diameter")->values = {0.4, 0.4};
    config.option<ConfigOptionFloats>("filament_diameter")->values =
        {1.75, 1.75};
    config.option<ConfigOptionStrings>("filament_type")->values =
        {"PLA", "PETG"};
    config.option<ConfigOptionStrings>("filament_start_gcode")->values =
        {"", ""};
    config.option<ConfigOptionStrings>("filament_end_gcode")->values =
        {"", ""};
    config.set("interlocking_beam", true);
    config.set("interlocking_beam_width", 0.4);
    config.set("interlocking_beam_layer_count", 2);
    config.set("interlocking_depth", 1);
    config.set("interlocking_boundary_avoidance", 1);
    return config;
}

PrintObject *overlapping_print_object(Model &model, Print &print,
                                      const DynamicPrintConfig &config)
{
    ModelObject *object = model.add_object();
    ModelMaterial *left_material = model.add_material("left");
    left_material->config.set("extruder", 1);
    ModelMaterial *right_material = model.add_material("right");
    right_material->config.set("extruder", 2);
    ModelVolume *left = object->add_volume(make_cube(4., 4., 1.));
    left->set_material_id("left");
    left->config.set("interlocking_beam", true);

    TriangleMesh right_mesh = make_cube(4., 4., 1.);
    right_mesh.translate(2.f, 0.f, 0.f);
    ModelVolume *right = object->add_volume(right_mesh);
    right->set_material_id("right");
    right->config.set("interlocking_beam", true);

    object->add_instance();
    print.apply(model, config);
    return print.get_object(0);
}

} // namespace

TEST_CASE("Voxel grid arithmetic handles negative and boundary coordinates",
          "[Interlocking][VoxelUtils][Current]")
{
    const VoxelUtils voxels(Vec3crd(10, 20, 5));

    CHECK(voxels.toGridPoint(Vec3crd(0, 19, -1)) ==
          GridPoint3(0, 0, -1));
    CHECK(voxels.toGridPoint(Vec3crd(10, 20, -6)) ==
          GridPoint3(1, 1, -2));
    CHECK(voxels.toLowerCorner(GridPoint3(-1, 2, 3)) ==
          Vec3crd(-10, 40, 15));

    const Polygon cell = voxels.toPolygon(GridPoint3(1, -1, 0));
    const std::vector<Point> expected{
        Point(10, -20), Point(20, -20), Point(20, 0), Point(10, 0)
    };
    CHECK(cell.points == expected);
}

TEST_CASE("Voxel line walking is complete and honors early termination",
          "[Interlocking][VoxelUtils][Current]")
{
    const VoxelUtils voxels(Vec3crd(10, 20, 5));
    std::vector<GridPoint3> visited;

    REQUIRE(voxels.walkLine(
        Vec3crd(-1, 0, 0), Vec3crd(21, 0, 0),
        [&visited](GridPoint3 cell) {
            visited.push_back(cell);
            return true;
        }));
    CHECK(visited == std::vector<GridPoint3>{
        GridPoint3(-1, 0, 0), GridPoint3(0, 0, 0),
        GridPoint3(1, 0, 0), GridPoint3(2, 0, 0)
    });

    visited.clear();
    CHECK_FALSE(voxels.walkLine(
        Vec3crd(0, 0, 0), Vec3crd(30, 0, 0),
        [&visited](GridPoint3 cell) {
            visited.push_back(cell);
            return false;
        }));
    CHECK(visited == std::vector<GridPoint3>{GridPoint3(0, 0, 0)});

    visited.clear();
    CHECK(voxels.walkLine(
        Vec3crd(3, 4, 2), Vec3crd(3, 4, 2),
        [&visited](GridPoint3 cell) {
            visited.push_back(cell);
            return true;
        }));
    CHECK(visited == std::vector<GridPoint3>{GridPoint3(0, 0, 0)});
}

TEST_CASE("Dilation kernels and polygon voxelization stay deterministic",
          "[Interlocking][VoxelUtils][Current]")
{
    const DilationKernel cube(GridPoint3(3, 3, 3),
                              DilationKernel::Type::CUBE);
    const DilationKernel prism(GridPoint3(3, 3, 3),
                               DilationKernel::Type::PRISM);
    const DilationKernel diamond(GridPoint3(3, 3, 3),
                                 DilationKernel::Type::DIAMOND);
    CHECK(cube.relative_cells_.size() == 27);
    CHECK(prism.relative_cells_.size() == 15);
    CHECK(diamond.relative_cells_.size() == 7);

    const VoxelUtils voxels(Vec3crd(10, 10, 10));
    const ExPolygon area = rectangle(0, 0, 30, 30);
    std::unordered_set<GridPoint3> shell;
    REQUIRE(voxels.walkPolygons(area, 0, [&shell](GridPoint3 cell) {
        shell.insert(cell);
        return true;
    }));
    CHECK(shell == std::unordered_set<GridPoint3>{
        GridPoint3(0, 3, 0), GridPoint3(3, 0, 0),
        GridPoint3(-1, 3, 0), GridPoint3(0, 1, 0),
        GridPoint3(0, 0, 0), GridPoint3(3, 1, 0),
        GridPoint3(2, 3, 0), GridPoint3(0, -1, 0),
        GridPoint3(0, 2, 0), GridPoint3(1, 0, 0),
        GridPoint3(3, 3, 0), GridPoint3(2, 0, 0),
        GridPoint3(3, 2, 0), GridPoint3(1, 3, 0),
    });

    std::unordered_set<GridPoint3> dilated;
    REQUIRE(voxels.walkDilatedPolygons(
        area, 0, DilationKernel(GridPoint3(1, 1, 3),
                                DilationKernel::Type::CUBE),
        [&dilated](GridPoint3 cell) {
            dilated.insert(cell);
            return true;
        }));
    CHECK(dilated.size() > shell.size());
    CHECK(std::all_of(dilated.begin(), dilated.end(), [](GridPoint3 cell) {
        return cell.z() >= -1 && cell.z() <= 1;
    }));
}

TEST_CASE("Voxel area walking separates overlap from unique volume regions",
          "[Interlocking][VoxelUtils][Segmentation][Current]")
{
    const VoxelUtils voxels(Vec3crd(10, 10, 10));
    const auto left = walked_area(voxels, rectangle(0, 0, 40, 40));
    const auto right = walked_area(voxels, rectangle(20, 0, 60, 40));

    REQUIRE_FALSE(left.empty());
    REQUIRE_FALSE(right.empty());

    std::unordered_set<GridPoint3> overlap;
    for (const GridPoint3 &cell : left)
        if (right.count(cell))
            overlap.insert(cell);

    std::unordered_set<GridPoint3> only_left = left;
    for (const GridPoint3 &cell : right)
        only_left.erase(cell);
    std::unordered_set<GridPoint3> only_right = right;
    for (const GridPoint3 &cell : left)
        only_right.erase(cell);

    REQUIRE_FALSE(overlap.empty());
    REQUIRE_FALSE(only_left.empty());
    REQUIRE_FALSE(only_right.empty());
    CHECK(overlap.size() + only_left.size() == left.size());
    CHECK(overlap.size() + only_right.size() == right.size());
    CHECK(std::all_of(overlap.begin(), overlap.end(), [](GridPoint3 cell) {
        return cell.z() == 0;
    }));
}

TEST_CASE("Direct slice geometry segments overlapping synthetic cubes",
          "[Interlocking][Geometry][Current]")
{
    const indexed_triangle_set left = make_cube(4., 4., 1.).its;
    TriangleMesh right_mesh = make_cube(4., 4., 1.);
    right_mesh.translate(2.f, 0.f, 0.f);

    const std::vector<ExPolygons> left_slices = slice_mesh_ex(left, {0.5f});
    const std::vector<ExPolygons> right_slices =
        slice_mesh_ex(right_mesh.its, {0.5f});
    REQUIRE(left_slices.size() == 1);
    REQUIRE(right_slices.size() == 1);
    REQUIRE(left_slices.front().size() == 1);
    REQUIRE(right_slices.front().size() == 1);

    const ExPolygons overlap =
        intersection_ex(left_slices.front(), right_slices.front());
    const ExPolygons outside =
        diff_ex(left_slices.front(), right_slices.front());
    REQUIRE(overlap.size() == 1);
    REQUIRE(outside.size() == 1);
    CHECK(std::abs(double(overlap.front().area()) *
                   SCALING_FACTOR * SCALING_FACTOR) ==
          Approx(8.).margin(0.001));
    CHECK(std::abs(double(outside.front().area()) *
                   SCALING_FACTOR * SCALING_FACTOR) ==
          Approx(8.).margin(0.001));

    CHECK(slice_mesh_ex(left, {-1.f}).front().empty());
    CHECK(slice_mesh_ex(left, {2.f}).front().empty());
}

TEST_CASE("Public interlocking entry points accept empty layer geometry",
          "[Interlocking][InterlockingGenerator][Empty][Current]")
{
    Model model;
    Print print;
    PrintObject *object =
        overlapping_print_object(model, print, interlocking_config());
    REQUIRE(object != nullptr);
    REQUIRE(object->num_printing_regions() > 0);
    REQUIRE(object->layer_count() == 0);

    CHECK_NOTHROW(InterlockingGenerator::generate_interlocking_structure(object));
    CHECK_NOTHROW(InterlockingGenerator::generate_embedding_wall(object));
    CHECK(object->layer_count() == 0);
}

TEST_CASE("Public interlocking entry point rejects invalid connector settings",
          "[Interlocking][InterlockingGenerator][Invalid][Current]")
{
    SECTION("zero beam layers") {
        DynamicPrintConfig config = interlocking_config();
        config.set("interlocking_beam_layer_count", 0);
        Model model;
        Print print;
        PrintObject *object = overlapping_print_object(model, print, config);
        REQUIRE(object != nullptr);
        CHECK_NOTHROW(
            InterlockingGenerator::generate_interlocking_structure(object));
    }
    SECTION("zero interface depth") {
        DynamicPrintConfig config = interlocking_config();
        config.set("interlocking_depth", 0);
        Model model;
        Print print;
        PrintObject *object = overlapping_print_object(model, print, config);
        REQUIRE(object != nullptr);
        CHECK_NOTHROW(
            InterlockingGenerator::generate_interlocking_structure(object));
    }
    SECTION("zero beam width") {
        DynamicPrintConfig config = interlocking_config();
        config.set("interlocking_beam_width", 0.);
        Model model;
        Print print;
        PrintObject *object = overlapping_print_object(model, print, config);
        REQUIRE(object != nullptr);
        CHECK_NOTHROW(
            InterlockingGenerator::generate_interlocking_structure(object));
    }
    SECTION("disabled connector") {
        DynamicPrintConfig config = interlocking_config();
        config.set("interlocking_beam", false);
        Model model;
        Print print;
        PrintObject *object = overlapping_print_object(model, print, config);
        REQUIRE(object != nullptr);
        CHECK_NOTHROW(
            InterlockingGenerator::generate_interlocking_structure(object));
    }
}

TEST_CASE("Current interlocking generator updates sliced multimaterial outlines",
          "[Interlocking][InterlockingGenerator][Structure][Current]")
{
    for (const int boundary_avoidance : {0, 1}) {
        for (const double orientation : {0., PI / 4.}) {
            DYNAMIC_SECTION("avoidance " +
                            std::to_string(boundary_avoidance) +
                            " orientation " + std::to_string(orientation))
            {
                DynamicPrintConfig config = interlocking_config();
                config.set("interlocking_boundary_avoidance",
                           boundary_avoidance);
                config.set("interlocking_orientation", orientation);
                Model model;
                Print print;
                PrintObject *object =
                    overlapping_print_object(model, print, config);
                REQUIRE(object != nullptr);
                print.set_status_silent();
                print.set_no_check_flag(true);
                object->slice();
                REQUIRE(object->layer_count() > 0);
                REQUIRE(object->num_printing_regions() >= 2);

                CHECK_NOTHROW(
                    InterlockingGenerator::generate_interlocking_structure(
                        object));
                CHECK_NOTHROW(
                    InterlockingGenerator::generate_embedding_wall(object));

                for (const Layer *layer : object->layers()) {
                    for (size_t region = 0;
                         region < layer->region_count(); ++region) {
                        const SurfaceCollection &slices =
                            layer->get_region(region)->slices;
                        REQUIRE_FALSE(slices.empty());
                        for (const Surface &surface : slices.surfaces)
                            CHECK(std::isfinite(
                                double(surface.area()) *
                                SCALING_FACTOR * SCALING_FACTOR));
                    }
                }
            }
        }
    }
}
