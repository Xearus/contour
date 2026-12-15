#include <catch2/catch.hpp>

#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig layer_print_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(1);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.set("enable_support", false);
    config.option<ConfigOptionFloats>("nozzle_diameter")->values = { 0.4 };
    return config;
}

std::unique_ptr<Print> sliced_print()
{
    Model model;
    ModelObject *source = model.add_object();
    source->add_volume(make_cube(8., 6., 1.));
    source->add_instance();
    source->ensure_on_bed();

    std::unique_ptr<Print> print = std::make_unique<Print>();
    print->apply(model, layer_print_config());
    print->set_status_silent();
    print->set_no_check_flag(true);
    PrintObject *object = print->get_object(0);
    if (object != nullptr)
        object->slice();
    return print;
}

ExPolygon square(double min_x, double min_y, double size)
{
    const coord_t x = scale_(min_x);
    const coord_t y = scale_(min_y);
    const coord_t s = scale_(size);
    return ExPolygon({ Point(x, y), Point(x + s, y), Point(x + s, y + s),
                       Point(x, y + s) });
}

double area_mm2(const ExPolygons &polygons)
{
    double area = 0.;
    for (const ExPolygon &polygon : polygons)
        area += std::abs(double(polygon.area())) *
                SCALING_FACTOR * SCALING_FACTOR;
    return area;
}

ExtrusionPath redundant_path(ExtrusionRole role)
{
    ExtrusionPath path(role, 0.05, 0.4f, 0.2f);
    path.polyline.points = { Point(scale_(0.), scale_(0.)),
                             Point(scale_(1.), scale_(0.)),
                             Point(scale_(2.), scale_(0.)),
                             Point(scale_(3.), scale_(0.)) };
    return path;
}

} // namespace

TEST_CASE("Current Layer public geometry and backup APIs are deterministic",
          "[Layer][LayerRegion][Current]")
{
    std::unique_ptr<Print> print = sliced_print();
    REQUIRE(print->objects().size() == 1);
    PrintObject &object = *print->get_object(0);
    REQUIRE(object.layer_count() == 5);
    Layer &layer = *object.get_layer(0);
    REQUIRE(layer.region_count() == 1);
    LayerRegion &region = *layer.get_region(0);

    CHECK(layer.id() == 0);
    CHECK(layer.object() == &object);
    CHECK(region.layer() == &layer);
    CHECK(&region.region() == &object.all_regions().front().get());
    CHECK(layer.upper_layer == object.get_layer(1));
    CHECK(layer.lower_layer == nullptr);
    CHECK(layer.bottom_z() == Approx(0.));
    CHECK(layer.empty() == false);
    CHECK(layer.has_extrusions() == false);

    const ExPolygon first = square(-4., -3., 8.);
    region.slices.set(ExPolygons{ first }, stInternal);
    region.slices.surfaces.front().counter_circle_compensation = true;
    region.slices.surfaces.front().holes_circle_compensation = { 0, 2 };
    layer.backup_untyped_slices();
    REQUIRE(region.raw_slices.size() == 1);
    CHECK(region.raw_slices.front().contour == first.contour);
    CHECK(region.raw_counter_circle_compensation ==
          std::vector<bool>({ true }));
    CHECK(region.raw_holes_circle_compensation ==
          std::vector<std::vector<int>>({ { 0, 2 } }));

    region.slices.clear();
    CHECK(layer.empty());
    layer.restore_untyped_slices();
    CHECK_FALSE(layer.empty());
    REQUIRE(region.slices.size() == 1);
    CHECK(region.slices.surfaces.front().surface_type == stInternal);
    CHECK(region.slices.surfaces.front().counter_circle_compensation);
    CHECK(region.slices.surfaces.front().holes_circle_compensation ==
          std::vector<int>({ 0, 2 }));

    region.slices.clear();
    layer.restore_untyped_slices_no_extra_perimeters();
    CHECK(region.slices.surfaces.front().surface_type == stInternal);
    CHECK(region.slices.surfaces.front().expolygon.contour == first.contour);

    region.slices.set(ExPolygons{ first, square(2., -3., 8.) }, stInternal);
    layer.make_slices();
    REQUIRE(layer.lslices.size() >= 1);
    CHECK(area_mm2(layer.merged(0.)) > 0.);
    CHECK(area_mm2(layer.merged(scale_(0.5))) >
          area_mm2(layer.merged(0.)));

    region.slices.clear();
    CHECK(layer.empty());
    CHECK(layer.merged(0.).empty());
}

TEST_CASE("Current Layer and LayerRegion expose flows containment and indices",
          "[Layer][LayerRegion][Flow][Current]")
{
    std::unique_ptr<Print> print = sliced_print();
    PrintObject &object = *print->get_object(0);
    Layer &layer = *object.get_layer(1);
    LayerRegion &region = *layer.get_region(0);

    const Flow default_perimeter = region.flow(frPerimeter);
    CHECK(default_perimeter.height() == Approx(layer.height));
    CHECK(region.flow(frPerimeter, 0.35).height() == Approx(0.35));
    CHECK(region.flow(frExternalPerimeter).width() > 0.f);
    CHECK(region.flow(frPerimeter, layer.height) == default_perimeter);
    const Flow bridge = region.bridging_flow(frPerimeter);
    CHECK(bridge.bridge() == false);
    const Flow thick_bridge = region.bridging_flow(frPerimeter, true);
    CHECK(thick_bridge.bridge());
    CHECK(thick_bridge.height() > 0.f);

    const ExPolygon region_shape = square(-2., -2., 4.);
    const Point inside(scale_(0.), scale_(0.));
    const Point outside(scale_(5.), scale_(5.));
    region.slices.set(ExPolygons{ region_shape }, stInternal);
    CHECK(layer.any_internal_region_slice_contains(inside));
    CHECK_FALSE(layer.any_internal_region_slice_contains(outside));
    CHECK_FALSE(layer.any_bottom_region_slice_contains(inside));
    region.slices.set_type(stBottom);
    CHECK(layer.any_bottom_region_slice_contains(inside));
    CHECK_FALSE(layer.any_internal_region_slice_contains(inside));
    CHECK_FALSE(layer.any_bottom_region_slice_contains(outside));

    CHECK(layer.get_filament_config_idx(0) ==
          print->get_filament_config_idx(0));
    CHECK(layer.get_process_config_idx(0) ==
          print->get_process_config_idx(0));
}

TEST_CASE("Current Layer adaptive and extrusion state APIs remain coherent",
          "[Layer][Adaptive][Extrusion][Current]")
{
    std::unique_ptr<Print> print = sliced_print();
    PrintObject &object = *print->get_object(0);
    Layer &layer = *object.get_layer(0);
    LayerRegion &region = *layer.get_region(0);
    region.perimeters.clear();
    region.fills.clear();

    CHECK_FALSE(layer.has_extrusions());
    CHECK(layer.effective_print_height() == Approx(layer.height));
    CHECK_FALSE(layer.is_adaptive_merged_out());

    AdaptiveMergePatch local_patch;
    local_patch.bottom_idx = 0;
    local_patch.top_idx = 0;
    local_patch.group_top = false;
    local_patch.merged_height = 0.6;
    local_patch.set_area({ square(-2., -2., 4.) });
    region.adaptive_merge_patches.push_back(local_patch);
    CHECK(layer.effective_print_height() == Approx(layer.height));
    CHECK(layer.is_adaptive_merged_out());

    AdaptiveMergePatch top_patch = local_patch;
    top_patch.group_top = true;
    top_patch.merged_height = 0.65;
    region.adaptive_merge_patches.push_back(top_patch);
    CHECK(layer.effective_print_height() == Approx(0.65));
    CHECK(layer.is_adaptive_merged_out());

    region.perimeters.append(redundant_path(erPerimeter));
    CHECK(region.has_extrusions());
    CHECK(layer.has_extrusions());
    CHECK_FALSE(layer.is_adaptive_merged_out());
    region.perimeters.clear();
    CHECK_FALSE(layer.has_extrusions());
    region.fills.append(redundant_path(erInternalInfill));
    CHECK(region.has_extrusions());
    CHECK(layer.has_extrusions());
}

TEST_CASE("Current LayerRegion simplification reaches paths collections and loops",
          "[Layer][LayerRegion][Simplification][Current]")
{
    std::unique_ptr<Print> print = sliced_print();
    Layer &layer = *print->get_object(0)->get_layer(0);
    LayerRegion &region = *layer.get_region(0);

    region.perimeters.clear();
    region.fills.clear();
    region.perimeters.append(redundant_path(erPerimeter));
    region.perimeters.append(
        ExtrusionMultiPath(redundant_path(erPerimeter)));
    region.perimeters.append(ExtrusionLoop(
        redundant_path(erPerimeter)));
    region.fills.append(redundant_path(erInternalInfill));

    layer.simplify_wall_extrusion_path();
    layer.simplify_infill_extrusion_path();
    REQUIRE(region.perimeters.entities.size() == 3);
    REQUIRE(region.fills.entities.size() == 1);

    ExtrusionPath *path =
        dynamic_cast<ExtrusionPath *>(region.perimeters.entities[0]);
    ExtrusionMultiPath *multi_path =
        dynamic_cast<ExtrusionMultiPath *>(region.perimeters.entities[1]);
    ExtrusionLoop *loop =
        dynamic_cast<ExtrusionLoop *>(region.perimeters.entities[2]);
    ExtrusionPath *fill =
        dynamic_cast<ExtrusionPath *>(region.fills.entities[0]);
    REQUIRE(path != nullptr);
    REQUIRE(multi_path != nullptr);
    REQUIRE(loop != nullptr);
    REQUIRE(fill != nullptr);
    CHECK(path->polyline.size() == 2);
    REQUIRE(multi_path->paths.size() == 1);
    CHECK(multi_path->paths.front().polyline.size() == 2);
    REQUIRE(loop->paths.size() == 1);
    CHECK(loop->paths.front().polyline.size() == 2);
    CHECK(fill->polyline.size() == 2);
}
