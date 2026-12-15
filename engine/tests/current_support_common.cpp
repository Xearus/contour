#include <catch2/catch.hpp>

#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Support/SupportCommon.hpp"
#include "libslic3r/Support/SupportMaterial.hpp"

#include <algorithm>
#include <deque>
#include <vector>

using namespace Slic3r;

namespace Slic3r {

Polygons collect_region_slices_by_type(const Layer &layer, SurfaceType surface_type);
Polygons collect_slices_outer(const Layer &layer);

} // namespace Slic3r

namespace {

ExPolygon rectangle(double min_x, double min_y, double max_x, double max_y)
{
    return ExPolygon(Polygon({
        Point(scale_(min_x), scale_(min_y)),
        Point(scale_(max_x), scale_(min_y)),
        Point(scale_(max_x), scale_(max_y)),
        Point(scale_(min_x), scale_(max_y)),
    }));
}

void apply_cube(Print &print, Model &model, DynamicPrintConfig config)
{
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(10., 10., 10.));
    object->add_instance();
    print.apply(model, config);
}

DynamicPrintConfig support_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set("enable_support", true);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    return config;
}

double polygon_area(const Polygons &polygons)
{
    return area(to_expolygons(polygons));
}

} // namespace

TEST_CASE("Support layer planes preserve type-specific Z and deterministic order",
          "[SupportCommon][Current]")
{
    SupportGeneratorLayer low;
    low.print_z = 0.4;
    low.height = 0.2;
    low.bottom_z = 0.2;
    low.layer_type = sltBase;

    SupportGeneratorLayer lower_thick;
    lower_thick.print_z = 0.6;
    lower_thick.height = 0.3;
    lower_thick.bottom_z = 0.3;

    SupportGeneratorLayer lower_thin;
    lower_thin.print_z = lower_thick.print_z;
    lower_thin.bottom_z = lower_thick.bottom_z;
    lower_thin.height = 0.2;

    SupportGeneratorLayer bridging;
    bridging.print_z = lower_thick.print_z;
    bridging.bottom_z = lower_thick.bottom_z;
    bridging.height = lower_thick.height;
    bridging.bridging = true;

    CHECK(low.bottom_print_z() == Approx(0.2));
    CHECK(low.extreme_z() == Approx(0.4));
    low.layer_type = sltTopContact;
    CHECK(low.extreme_z() == Approx(0.2));

    CHECK(low < lower_thick);
    CHECK(bridging < lower_thick);
    CHECK(lower_thick < lower_thin);

    std::deque<SupportGeneratorLayer> storage;
    SupportGeneratorLayer &initialized = layer_allocate(
        storage, sltBottomInterface, [] {
            SlicingParameters params;
            params.object_print_z_min = 0.1;
            params.first_object_layer_height = 0.3;
            params.layer_height = 0.2;
            return params;
        }(), 2);
    CHECK(initialized.layer_type == sltBottomInterface);
    CHECK(initialized.bottom_z == Approx(0.6));
    CHECK(initialized.print_z == Approx(0.8));
    CHECK(initialized.height == Approx(0.2));
}

TEST_CASE("Support layer search helpers cover binary linear and edge lookups",
          "[SupportCommon][Current]")
{
    const std::vector<int> values { 1, 3, 5, 8, 8, 13 };
    const auto at_least = [](int threshold) {
        return [threshold](int value) { return value >= threshold; };
    };
    const auto at_most = [](int threshold) {
        return [threshold](int value) { return value <= threshold; };
    };

    CHECK(idx_higher_or_equal(values, int(-1), at_least(5)) == 2);
    CHECK(idx_higher_or_equal(values, int(3), at_least(8)) == 3);
    CHECK(idx_higher_or_equal(values, int(-1), at_least(14)) == 6);
    const std::vector<int> empty;
    CHECK(idx_higher_or_equal(empty, int(0), at_least(0)) == 0);

    CHECK(idx_lower_or_equal(values.begin(), values.end(), -2, at_most(8)) == 4);
    CHECK(idx_lower_or_equal(values.begin(), values.end(), 2, at_most(5)) == 2);
    CHECK(idx_lower_or_equal(values.begin(), values.end(), -2, at_most(0)) == -1);
    CHECK(idx_lower_or_equal(empty.begin(), empty.end(), -2, at_most(8)) == -1);
}

TEST_CASE("Support generator storage keeps independently owned layer state",
          "[SupportCommon][SupportState][Current]")
{
    SupportGeneratorLayerStorage storage;
    SupportGeneratorLayer &base =
        storage.allocate_unguarded(sltBase);
    SupportGeneratorLayer &top =
        storage.allocate(sltTopContact);
    SupportGeneratorLayer &bottom =
        storage.allocate(sltBottomInterface);

    CHECK(base.layer_type == sltBase);
    CHECK(top.layer_type == sltTopContact);
    CHECK(bottom.layer_type == sltBottomInterface);
    CHECK(&base != &top);
    CHECK(&top != &bottom);
    CHECK(base.polygons.empty());
    CHECK(base.print_z == 0.);

    base.print_z = 0.6;
    base.height = 0.2;
    top.print_z = 0.8;
    CHECK(base.bottom_print_z() == Approx(0.4));
    CHECK(top.layer_type == sltTopContact);

    std::vector<SupportGeneratorLayer*> retained;
    for (size_t i = 0; i < 64; ++i)
        retained.push_back(&storage.allocate(sltIntermediate));
    CHECK(retained.front()->layer_type == sltIntermediate);
    CHECK(base.print_z == Approx(0.6));
    CHECK(top.print_z == Approx(0.8));
}

TEST_CASE("Support generator layer merge preserves contact and enforcer geometry",
          "[SupportCommon][SupportGeometry][Current]")
{
    SupportGeneratorLayer left;
    left.print_z = 0.4;
    left.height = 0.2;
    left.polygons = { rectangle(0., 0., 1., 1.).contour };
    left.contact_polygons = std::make_unique<Polygons>(
        Polygons{rectangle(2., 0., 3., 1.).contour});
    left.enforcer_polygons = std::make_unique<Polygons>(
        Polygons{rectangle(4., 0., 5., 1.).contour});

    SupportGeneratorLayer right;
    right.polygons = { rectangle(6., 0., 7., 1.).contour };
    right.overhang_polygons = std::make_unique<Polygons>(
        Polygons{rectangle(8., 0., 9., 1.).contour});
    right.enforcer_polygons = std::make_unique<Polygons>(
        Polygons{rectangle(10., 0., 11., 1.).contour});

    left.merge(std::move(right));

    CHECK(polygon_area(left.polygons) ==
          Approx(scale_(1.) * scale_(1.) * 2.));
    REQUIRE(left.contact_polygons);
    REQUIRE(left.overhang_polygons);
    REQUIRE(left.enforcer_polygons);
    CHECK(polygon_area(*left.contact_polygons) ==
          Approx(scale_(1.) * scale_(1.)));
    CHECK(polygon_area(*left.overhang_polygons) ==
          Approx(scale_(1.) * scale_(1.)));
    CHECK(polygon_area(*left.enforcer_polygons) ==
          Approx(scale_(1.) * scale_(1.) * 2.));
    CHECK(right.layer_type == sltUnknown);
    CHECK(right.print_z == 0.);
    CHECK(right.polygons.empty());
    CHECK_FALSE(right.enforcer_polygons);
}

TEST_CASE("Support safe geometry keeps occupied bands outside collisions",
          "[SupportCommon][Current]")
{
    const Polygons source { rectangle(0., 0., 2., 2.).contour };
    const ExPolygons source_ex { rectangle(0., 0., 2., 2.) };
    const ExPolygon overlapping = rectangle(1., 0., 3., 2.);
    const Polygons collision { overlapping.contour };

    const Polygons empty_union = safe_union(Polygons{}, Polygons{});
    CHECK(empty_union.empty());
    const Polygons joined = safe_union(source, collision);
    REQUIRE(joined.size() == 1);
    CHECK(polygon_area(joined) == Approx(scale_(1.) * scale_(1.) * 6.));

    const ExPolygons joined_ex = safe_union(source_ex, { overlapping });
    REQUIRE(joined_ex.size() == 1);
    CHECK(joined_ex.front().area() == Approx(joined.front().area()));

    const Polygons grown = safe_offset_inc(
        source, scale_(1.), collision, scale_(0.25), 0, 1);
    CHECK_FALSE(grown.empty());
    CHECK(intersection(grown, collision).empty());
    CHECK(polygon_area(grown) > 0.);

    const ExPolygons grown_ex = safe_offset_inc(
        source_ex, scale_(1.), ExPolygons{overlapping}, scale_(0.25), 0, 1);
    CHECK(intersection(grown_ex, ExPolygons{overlapping}).empty());
    CHECK(polygon_area(to_polygons(grown_ex)) > 0.);

    const Polygons invalid_step = safe_offset_inc(
        source, scale_(0.5), collision, scale_(-0.1), 0, 1);
    CHECK_FALSE(invalid_step.empty());
    CHECK(intersection(invalid_step, collision).empty());
}

TEST_CASE("Support zero-distance offsets retain geometry minus collisions",
          "[SupportCommon][SupportGeometry][Current]")
{
    const Polygons source { rectangle(0., 0., 4., 2.).contour };
    const Polygons collision { rectangle(1., 0., 3., 2.).contour };

    const Polygons trimmed =
        safe_offset_inc(source, 0, collision, scale_(0.25), 0, 1);
    REQUIRE(polygon_area(trimmed) == Approx(scale_(1.) * scale_(2.) * 2.));
    CHECK(intersection(trimmed, collision).empty());

    const ExPolygons trimmed_ex = safe_offset_inc(
        ExPolygons{rectangle(0., 0., 4., 2.)}, 0,
        ExPolygons{rectangle(1., 0., 3., 2.)}, scale_(0.25), 0, 1);
    CHECK(polygon_area(to_polygons(trimmed_ex)) ==
          Approx(polygon_area(trimmed)));
}

TEST_CASE("Support plane collectors classify synthetic top and bottom regions",
          "[SupportCommon][Current]")
{
    Print print;
    Model model;
    apply_cube(print, model, support_config());
    PrintObject &object = *print.get_object(0);
    object.clear_layers();
    Layer *layer = object.add_layer(0, 0.2, 0.2, 0.1);
    LayerRegion *region = layer->add_region(&object.printing_region(0));

    const ExPolygon top = rectangle(0., 0., 2., 2.);
    const ExPolygon bottom = rectangle(4., 0., 6., 2.);
    const ExPolygon internal = rectangle(8., 0., 10., 2.);
    region->slices.append({top}, stTop);
    region->slices.append({bottom}, stBottomBridge);
    region->slices.append({internal}, stInternal);
    layer->lslices = {top, bottom};

    const Polygons selected_top = collect_region_slices_by_type(*layer, stTop);
    const Polygons selected_bridge = collect_region_slices_by_type(
        *layer, stBottomBridge);
    const Polygons outer = collect_slices_outer(*layer);

    REQUIRE(selected_top.size() == 1);
    REQUIRE(selected_bridge.size() == 1);
    REQUIRE(outer.size() == 2);
    CHECK(selected_top.front().contains(Point(scale_(1.), scale_(1.))));
    CHECK(selected_bridge.front().contains(Point(scale_(5.), scale_(1.))));
    CHECK_FALSE(selected_top.front().contains(Point(scale_(9.), scale_(1.))));
    CHECK(outer[0] == top.contour);
    CHECK(outer[1] == bottom.contour);
}

TEST_CASE("Merged support footprint selects only active adaptive planes",
          "[SupportCommon][Current]")
{
    Print print;
    Model model;
    apply_cube(print, model, support_config());
    PrintObject &object = *print.get_object(0);
    object.clear_layers();
    Layer *layer = object.add_layer(0, 0.2, 0.2, 0.1);
    LayerRegion *region_a = layer->add_region(&object.printing_region(0));
    LayerRegion *region_b = layer->add_region(&object.printing_region(0));

    AdaptiveMergePatch span;
    span.bottom_idx = 1;
    span.top_idx = 3;
    span.group_top = true;
    span.set_area({rectangle(0., 0., 2., 2.)});
    region_a->adaptive_merge_patches.push_back(span);

    AdaptiveMergePatch outside;
    outside.bottom_idx = 4;
    outside.top_idx = 5;
    outside.set_area({rectangle(5., 0., 8., 2.)});
    region_b->adaptive_merge_patches.push_back(outside);

    CHECK(merged_band_footprint(*layer, 0).empty());
    const Polygons active = merged_band_footprint(*layer, 2);
    REQUIRE(active.size() == 1);
    CHECK(active.front().contains(Point(scale_(1.), scale_(1.))));
    CHECK_FALSE(active.front().contains(Point(scale_(6.), scale_(1.))));
    CHECK(merged_band_footprint(*layer, 5).size() == 1);
}

TEST_CASE("Support layer installation coalesces spots by Z and sorts planes",
          "[SupportCommon][Current]")
{
    Print print;
    Model model;
    apply_cube(print, model, support_config());
    PrintObject &object = *print.get_object(0);

    SupportGeneratorLayerStorage storage;
    SupportGeneratorLayer &base = storage.allocate(sltBase);
    base.print_z = 0.4;
    base.bottom_z = 0.2;
    base.height = 0.2;
    base.polygons.push_back(rectangle(0., 0., 2., 2.).contour);

    SupportGeneratorLayer &top_contact = storage.allocate(sltTopContact);
    top_contact.print_z = 0.5;
    top_contact.bottom_z = 0.4;
    top_contact.height = 0.1;
    top_contact.polygons.push_back(rectangle(3., 0., 5., 2.).contour);

    SupportGeneratorLayer &thick_interface = storage.allocate(sltTopInterface);
    thick_interface.print_z = 0.8 - 5e-8;
    thick_interface.height = 0.3;
    thick_interface.polygons.push_back(rectangle(6., 0., 8., 2.).contour);
    SupportGeneratorLayer &thin_base = storage.allocate(sltBase);
    thin_base.print_z = 0.8 + 5e-8;
    thin_base.height = 0.1;
    thin_base.polygons.push_back(rectangle(9., 0., 11., 2.).contour);

    const SupportGeneratorLayersPtr sorted = generate_support_layers(
        object, {}, {}, {&top_contact}, {&base},
        {&thin_base, &thick_interface}, {});
    CHECK(sorted.size() == 4);

    auto layers = object.support_layers();
    REQUIRE(layers.size() == 3);
    CHECK(layers[0]->print_z == Approx(0.4));
    CHECK(layers[1]->print_z == Approx(0.5));
    CHECK(layers[2]->print_z == Approx(0.8));
    CHECK(layers[2]->height == Approx(0.1));
    CHECK(layers[1]->interface_id() == 1);
}

TEST_CASE("Support parameters derive angles spacing planes and merge eligibility",
          "[SupportCommon][Current]")
{
    Print print;
    Model model;
    DynamicPrintConfig config = support_config();
    config.set("support_angle", 30.);
    config.set("support_base_pattern_spacing", 2.5);
    config.set("support_interface_spacing", 0.25);
    config.set("support_interface_top_layers", 2);
    config.set("support_interface_bottom_layers", -1);
    config.set_deserialize_strict("support_style", "snug");
    config.set("support_on_build_plate_only", true);
    config.set("support_interface_loop_pattern", true);
    apply_cube(print, model, config);

    const PrintObject &object = *print.objects().front();
    const SupportParameters params(object);
    CHECK(params.base_angle == Approx(PI / 6.));
    CHECK(params.interface_angle == Approx(2. * PI / 3.));
    CHECK(params.support_spacing ==
          Approx(params.support_material_flow.spacing() + 2.5));
    CHECK(params.interface_spacing ==
          Approx(params.support_material_interface_flow.spacing() + 0.25));
    CHECK(params.support_density ==
          Approx(params.support_material_flow.spacing() / params.support_spacing));
    CHECK(params.has_contacts());
    CHECK(params.has_interfaces());
    CHECK(params.num_top_interface_layers == 2);
    CHECK(params.num_bottom_interface_layers == 2);
    CHECK(params.raft_interface_angle(0) ==
          Approx(params.raft_angle_interface + PI / 4.));
    CHECK(params.raft_interface_angle(1) ==
          Approx(params.raft_angle_interface - PI / 4.));
    CHECK(params.support_interface_angle(0, smipConcentric) ==
          Approx(params.interface_angle + PI / 4.));
    CHECK(params.support_interface_angle(1, smipConcentric) ==
          Approx(params.interface_angle - PI / 4.));

    const PrintObjectSupportMaterial material(
        &object, object.slicing_parameters());
    CHECK(material.has_support());
    CHECK(material.build_plate_only());
    CHECK(material.has_contact_loops());
    CHECK(material.synchronize_layers() ==
          !object.print()->config().independent_support_layer_height.value);
}

TEST_CASE("Public support material state distinguishes disabled enforced and raft modes",
          "[SupportMaterial][SupportState][Current]")
{
    DynamicPrintConfig disabled = support_config();
    disabled.set("enable_support", false);
    disabled.set("raft_layers", 0);
    Print disabled_print;
    Model disabled_model;
    apply_cube(disabled_print, disabled_model, disabled);
    const PrintObject &disabled_object = *disabled_print.objects().front();
    const PrintObjectSupportMaterial disabled_material(
        &disabled_object, disabled_object.slicing_parameters());
    CHECK_FALSE(disabled_material.has_support());
    CHECK_FALSE(disabled_material.build_plate_only());
    CHECK_FALSE(disabled_material.has_raft());
    CHECK_FALSE(disabled_material.has_contact_loops());

    DynamicPrintConfig enforced = disabled;
    enforced.set("enforce_support_layers", 2);
    Print enforced_print;
    Model enforced_model;
    apply_cube(enforced_print, enforced_model, enforced);
    const PrintObject &enforced_object = *enforced_print.objects().front();
    const PrintObjectSupportMaterial enforced_material(
        &enforced_object, enforced_object.slicing_parameters());
    CHECK(enforced_material.has_support());
    CHECK_FALSE(enforced_material.build_plate_only());

    DynamicPrintConfig raft = disabled;
    raft.set("raft_layers", 3);
    {
        Print print;
        Model model;
        apply_cube(print, model, raft);
        const PrintObject &object = *print.objects().front();
        const PrintObjectSupportMaterial raft_material(
            &object, object.slicing_parameters());
        CHECK(raft_material.has_raft());
    }

    DynamicPrintConfig enabled = support_config();
    enabled.set("support_on_build_plate_only", true);
    enabled.set("support_interface_loop_pattern", true);
    enabled.set("independent_support_layer_height", true);
    Print enabled_print;
    Model enabled_model;
    apply_cube(enabled_print, enabled_model, enabled);
    const PrintObject &enabled_object = *enabled_print.objects().front();
    const PrintObjectSupportMaterial enabled_material(
        &enabled_object, enabled_object.slicing_parameters());
    CHECK(enabled_material.has_support());
    CHECK(enabled_material.build_plate_only());
    CHECK(enabled_material.has_contact_loops());
    CHECK_FALSE(enabled_material.synchronize_layers());
}

TEST_CASE("Support contact parameters resolve interface layers spacing and materials",
          "[SupportMaterial][SupportState][Current]")
{
    Print print;
    Model model;
    DynamicPrintConfig config = support_config();
    config.set_num_filaments(2);
    config.set("support_interface_top_layers", 4);
    config.set("support_interface_bottom_layers", 3);
    config.set("support_interface_spacing", 0.);
    config.set("support_base_pattern_spacing", 1.5);
    ModelObject *source = model.add_object();
    source->add_volume(make_cube(10., 10., 10.));
    source->add_instance();
    source->config.set("extruder", 1);
    source->config.set("enable_support", true);
    source->config.set("support_filament", 1);
    source->config.set("support_interface_filament", 2);
    print.apply(model, config);

    const SupportParameters params(*print.objects().front());
    CHECK(params.num_top_interface_layers == 4);
    CHECK(params.num_bottom_interface_layers == 3);
    CHECK(params.has_contacts());
    CHECK(params.has_interfaces());
    CHECK(params.has_base_interfaces());
    CHECK(params.num_top_base_interface_layers == 1);
    CHECK(params.num_bottom_base_interface_layers == 0);
    CHECK(params.num_top_interface_layers_only() == 3);
    CHECK(params.num_bottom_interface_layers_only() == 3);
    CHECK(params.can_merge_support_regions);
    CHECK(params.interface_spacing ==
          Approx(params.support_material_interface_flow.spacing()));
    CHECK(params.support_spacing ==
          Approx(params.support_material_flow.spacing() + 1.5));

    DynamicPrintConfig no_contacts = support_config();
    no_contacts.set("support_interface_top_layers", 0);
    no_contacts.set("support_interface_bottom_layers", 0);
    Print no_contacts_print;
    Model no_contacts_model;
    apply_cube(no_contacts_print, no_contacts_model, no_contacts);
    const SupportParameters no_contact_params(
        *no_contacts_print.objects().front());
    CHECK_FALSE(no_contact_params.has_contacts());
    CHECK_FALSE(no_contact_params.has_interfaces());
    CHECK_FALSE(no_contact_params.has_base_interfaces());
    CHECK(no_contact_params.interface_spacing ==
          Approx(no_contact_params.support_spacing));
    CHECK(no_contact_params.interface_density ==
          Approx(no_contact_params.support_density));
}

TEST_CASE("Support style and XY distance helpers expose direct classifications",
          "[SupportCommon][Current]")
{
    CHECK(resolve_support_style(smsDefault, stNormal, false, false, false, false, false) ==
          smsGrid);
    CHECK(resolve_support_style(smsDefault, stTree, false, false, false, false, false) ==
          smsTreeOrganic);
    CHECK(resolve_support_style(smsDefault, stTree, true, false, false, false, false) ==
          smsTreeHybrid);
    CHECK(resolve_support_style(smsGrid, stTree, false, false, false, false, false) ==
          smsTreeOrganic);

    PrintConfig print_config;
    print_config.top_z_overrides_xy_distance.value = true;
    PrintObjectConfig object_config;
    object_config.support_object_xy_distance.value = 0.8;
    object_config.support_top_z_distance.value = 0.1;

    CHECK(resolved_support_object_xy_distance(print_config, object_config) ==
          Approx(0.2));
    print_config.top_z_overrides_xy_distance.value = false;
    CHECK(resolved_support_object_xy_distance(print_config, object_config) ==
          Approx(0.8));
}

TEST_CASE("Tree support path generation accepts one synthetic support spot",
          "[SupportCommon][Current]")
{
    Print print;
    Model model;
    apply_cube(print, model, support_config());
    SupportParameters params(*print.objects().front());
    params.tree_branch_diameter_double_wall_area_scaled = 0.;

    ExtrusionEntitiesPtr paths;
    const Flow flow(0.4f, 0.2f, 0.4f);
    tree_supports_generate_paths(
        paths, {rectangle(0., 0., 8., 8.).contour}, flow, params);

    REQUIRE_FALSE(paths.empty());
    Polylines polylines;
    for (const ExtrusionEntity *entity : paths) {
        CHECK(entity->role() == erSupportMaterial);
        entity->collect_polylines(polylines);
    }
    CHECK_FALSE(polylines.empty());
    CHECK(std::all_of(polylines.begin(), polylines.end(),
                      [](const Polyline &line) { return line.size() >= 2; }));
}
