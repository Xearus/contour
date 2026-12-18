#include <catch2/catch.hpp>

#include "libslic3r/AdaptiveLayerMerge.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/SupportMergePlan.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Slic3r;

namespace {

SupportMergePlan::Candidate candidate(int filament_id, double nozzle_diameter,
                                      size_t band_size)
{
    SupportMergePlan::Candidate value;
    value.filament_id = filament_id;
    value.nozzle_diameter = nozzle_diameter;
    value.window = adaptive_layer_height_range(nozzle_diameter);
    value.band_size = band_size;
    return value;
}

std::vector<double> heights(size_t count, double height = 0.1)
{
    return std::vector<double>(count, height);
}

DynamicPrintConfig support_merge_config()
{
    const std::string file(__FILE__);
    const std::string suffix = "/engine/tests/current_support_merge.cpp";
    const size_t absolute_pos = file.rfind(suffix);
    set_resources_dir(absolute_pos != std::string::npos ?
        file.substr(0, absolute_pos) + "/resources" : "resources");
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(2);
    config.set_key_value("multi_nozzle_diameter_mode", new ConfigOptionBool(true));
    config.set("layer_height", 0.1);
    config.set("initial_layer_print_height", 0.1);
    config.set("enable_support", true);
    config.set("printer_model", "Bambu Lab H2D");
    config.option<ConfigOptionString>("printer_variant", true)->value = "0.4";
    config.set("support_filament", 2);
    config.set("support_interface_filament", 1);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.option<ConfigOptionFloatsNullable>("nozzle_diameter")->values = {
        0.4, 0.8
    };
    config.option<ConfigOptionStrings>("filament_diameter_map", true)->values = {
        "0.4", "0.8"
    };
    return config;
}

} // namespace

TEST_CASE("Support merge nozzle eligibility is deterministic",
          "[SupportMerge][AdaptiveLayerMerge][Current]")
{
    const AdaptiveLayerHeightRange fine = adaptive_layer_height_range(0.2);
    CHECK(fine.min_height == Approx(0.04));
    CHECK(fine.max_height == Approx(0.14));
    CHECK(fine.contains(0.04));
    CHECK(fine.contains(0.14));
    CHECK_FALSE(fine.contains(0.039));
    CHECK_FALSE(fine.contains(0.141));

    CHECK(adaptive_layer_height_range(0.8).min_height == Approx(0.16));
    CHECK(adaptive_layer_height_range(0.8).max_height == Approx(0.56));
    CHECK(support_top_z_for_nozzle(0.19) == Approx(0.1f));
    CHECK(support_top_z_for_nozzle(0.31) == Approx(0.2f));
    CHECK(support_top_z_for_nozzle(0.79) == Approx(0.4f));

    CHECK(adaptive_layer_band_size(0., 0.2, 0.1) == 1);
    CHECK(adaptive_layer_band_size(0.4, 0., 0.1) == 1);
    CHECK(adaptive_layer_band_size(0.4, 0.2, 0.) == 1);
    CHECK(adaptive_layer_band_size(0.8, 0.2, 0.1) == 4);
    CHECK(adaptive_layer_band_size(0.8, 0.2, 0.2) == 2);
    CHECK(adaptive_layer_band_size(0.4, 0.2, 0.01) == 8);
    CHECK(adaptive_layer_band_size(0.4, 0.2, 0.3) == 1);

    PrintConfig print_config;
    print_config.nozzle_diameter.values = { 0.2, 0.4, 0.8 };
    CHECK_FALSE(has_multiple_used_nozzle_diameters(print_config, {}));
    CHECK_FALSE(has_multiple_used_nozzle_diameters(print_config, { 0 }));
    CHECK_FALSE(has_multiple_used_nozzle_diameters(print_config, { 1, 1 }));
    CHECK(has_multiple_used_nozzle_diameters(print_config, { 0, 1 }));
    CHECK(has_multiple_used_nozzle_diameters(print_config, { 2, 0 }));
}

TEST_CASE("Adaptive bands plan complete printable ordered ladders",
          "[SupportMerge][AdaptiveLayerMerge][Current]")
{
    const AdaptiveLayerHeightRange range { 0.15, 0.35 };
    const std::vector<AdaptiveLayerBand> bands =
        build_adaptive_layer_bands(heights(8), 3, range);
    REQUIRE(bands.size() == 3);
    CHECK(bands[0].bottom_idx == 0);
    CHECK(bands[0].top_idx == 2);
    CHECK(bands[0].merged_height == Approx(0.3));
    CHECK(bands[1].bottom_idx == 3);
    CHECK(bands[1].top_idx == 5);
    CHECK(bands[1].merged_height == Approx(0.3));
    CHECK(bands[2].bottom_idx == 6);
    CHECK(bands[2].top_idx == 7);
    CHECK(bands[2].merged_height == Approx(0.2));

    std::vector<uint8_t> marked(5, 0);
    marked[2] = 1;
    const std::vector<AdaptiveLayerBand> segmented =
        build_adaptive_layer_bands(heights(6), 2, { 0.15, 0.35 }, marked);
    REQUIRE(segmented.size() == 2);
    CHECK(segmented[0].bottom_idx == 0);
    CHECK(segmented[0].top_idx == 2);
    CHECK(segmented[1].bottom_idx == 3);
    CHECK(segmented[1].top_idx == 5);

    CHECK(build_adaptive_layer_bands(heights(8), 1, range).empty());
    CHECK(build_adaptive_layer_bands(heights(1), 3, range).empty());
    const std::vector<AdaptiveLayerBand> thin =
        build_adaptive_layer_bands(heights(8, 0.05), 3, range);
    REQUIRE(thin.size() == 2);
    CHECK(thin.front().bottom_idx == 0);
    CHECK(thin.front().top_idx == 2);
    CHECK(thin.front().merged_height == Approx(0.15));
    CHECK(thin.back().bottom_idx == 3);
    CHECK(thin.back().top_idx == 7);
    CHECK(thin.back().merged_height == Approx(0.25));
    CHECK(build_adaptive_layer_bands({}, 3, range).empty());

    AdaptiveLayerBand original { 2, 5, 0.4 };
    AdaptiveLayerBand shortened = original;
    std::vector<unsigned char> material(8, 1);
    material[4] = 0;
    material[5] = 0;
    material[6] = 0;
    REQUIRE(pull_adaptive_band_top_to_material(
        shortened, heights(8), { 0.15, 0.35 }, material));
    CHECK(shortened.bottom_idx == 2);
    CHECK(shortened.top_idx == 3);
    CHECK(shortened.merged_height == Approx(0.2));

    AdaptiveLayerBand unchanged = original;
    REQUIRE(pull_adaptive_band_top_to_material(
        unchanged, heights(8), { 0.15, 0.35 }, std::vector<unsigned char>(8, 1)));
    CHECK(unchanged.bottom_idx == original.bottom_idx);
    CHECK(unchanged.top_idx == original.top_idx);
    CHECK(unchanged.merged_height == original.merged_height);
    CHECK_FALSE(pull_adaptive_band_top_to_material(
        shortened, heights(8), { 0.15, 0.35 }, std::vector<unsigned char>(2, 0)));
    CHECK_FALSE(pull_adaptive_band_top_to_material(
        shortened, heights(8), { 0.15, 0.35 },
        std::vector<unsigned char>{ 0, 0, 1, 0, 0, 0 }));
}

TEST_CASE("Adaptive span splits cover valid groups and reject invalid spans",
          "[SupportMerge][AdaptiveLayerMerge][Current]")
{
    std::vector<std::pair<size_t, size_t>> groups { { 9, 9 } };
    REQUIRE(split_adaptive_layer_span(
        heights(8), 0, 7, 3, { 0.15, 0.35 }, groups));
    REQUIRE(groups.size() == 3);
    CHECK(groups[0] == std::make_pair(size_t(0), size_t(1)));
    CHECK(groups[1] == std::make_pair(size_t(2), size_t(4)));
    CHECK(groups[2] == std::make_pair(size_t(5), size_t(7)));
    CHECK(groups[0].first == 0);
    CHECK(groups[0].second + 1 == groups[1].first);
    CHECK(groups[1].second + 1 == groups[2].first);
    CHECK(groups.back().second == 7);

    CHECK_FALSE(split_adaptive_layer_span(
        heights(8), 3, 2, 2, { 0.15, 0.35 }, groups));
    CHECK(groups.empty());
    CHECK_FALSE(split_adaptive_layer_span(
        heights(8), 0, 8, 2, { 0.15, 0.35 }, groups));
    CHECK(groups.empty());
    CHECK_FALSE(split_adaptive_layer_span(
        heights(8), 0, 7, 0, { 0.15, 0.35 }, groups));
    CHECK(groups.empty());
    CHECK_FALSE(split_adaptive_layer_span(
        heights(8, 0.01), 0, 7, 3, { 0.15, 0.35 }, groups));
    CHECK(groups.empty());
    CHECK_FALSE(split_adaptive_layer_span(
        {}, 0, 0, 2, { 0.15, 0.35 }, groups));
    CHECK(groups.empty());
}

TEST_CASE("Support merge plan selects eligible candidates and preserves order",
          "[SupportMerge][SupportMergePlan][Current]")
{
    SupportMergePlan plan;
    plan.enabled = true;
    plan.layer_print_z = { 0.1, 0.2, 0.3, 0.4, 0.5, 0.6 };
    plan.layer_heights = heights(6);
    plan.candidates_per_layer = {
        { candidate(1, 0.4, 2) },
        { candidate(2, 0.8, 2), candidate(1, 0.4, 2) },
        { candidate(3, 0.6, 2) },
        { candidate(2, 0.8, 2) },
        { candidate(3, 0.6, 2) },
        { candidate(1, 0.4, 2) }
    };
    plan.interface_candidates_per_layer = {
        { candidate(1, 0.4, 2) },
        { candidate(2, 0.8, 2), candidate(1, 0.4, 2) },
        { candidate(3, 0.6, 2) },
        { candidate(2, 0.8, 2) },
        {},
        {}
    };
    plan.fixed_bands_per_filament = {
        { 1, { { 0, 1, 0.2 }, { 2, 3, 0.2 }, { 4, 5, 0.2 } } },
        { 2, { { 0, 1, 0.2 }, { 2, 3, 0.2 }, { 4, 5, 0.2 } } },
        { 3, { { 0, 1, 0.2 }, { 2, 3, 0.2 }, { 4, 5, 0.2 } } }
    };

    const auto span = plan.candidates_in_span(0.1, 0.3);
    REQUIRE(span.size() == 3);
    CHECK(span[0].filament_id == 2);
    CHECK(span[1].filament_id == 1);
    CHECK(span[2].filament_id == 3);
    CHECK(plan.candidates_for_slab(0.2, 0.2).size() == 2);
    CHECK(plan.coarsest_for_slab(0.2, 0.2).filament_id == 2);
    CHECK(plan.finest_interface_for_slab(0.2, 0.2).filament_id == 1);
    CHECK(plan.max_interface_height(0.2, 0.2) == Approx(0.2));
    CHECK(plan.max_height_for_slab(0.2, 0.2) == Approx(0.2));
    CHECK(plan.fixed_band_height_at(span[0], 0.2) == Approx(0.2));
    CHECK(plan.fixed_band_height_at(span[0], 0.3) == 0.);
    CHECK(plan.fixed_band_height_at(candidate(1, 0.4, 1), 0.2) == Approx(0.1));

    CHECK(plan.base_height_at(0.01) == Approx(0.1));
    CHECK(plan.base_height_at(0.25) == Approx(0.1));
    double band_height = -1.;
    const SupportMergePlan::Candidate band =
        plan.coarsest_band_containing(0.25, band_height);
    CHECK(band.filament_id == 3);
    CHECK(band_height == Approx(0.2));
    CHECK(plan.coarsest_band_containing(0.65, band_height).valid() == false);
    CHECK(band_height == 0.);

    plan.slabs = {
        { 0, 1, 0.2, 0.2, 2, 0.8, true },
        { 2, 3, 0.4, 0.2, 2, 0.8, false },
        { 4, 5, 0.6, 0.2, 1, 0.4, false }
    };
    plan.slab_index_per_layer = { 0, 0, 1, 1, 2, 2 };
    REQUIRE(plan.slab_for_layer(0) != nullptr);
    CHECK(plan.slab_for_layer(0) == plan.slab_for_layer(1));
    CHECK(plan.slab_for_layer(2) == &plan.slabs[1]);
    CHECK(plan.slab_for_layer(4)->filament_id == 1);
    CHECK(plan.slab_for_layer(6) == nullptr);

    SupportMergePlan empty;
    CHECK(empty.candidates_in_span(0., 1.).empty());
    CHECK(empty.candidates_for_slab(1., 1.).empty());
    CHECK_FALSE(empty.coarsest_for_slab(1., 1.).valid());
    CHECK_FALSE(empty.finest_interface_for_slab(1., 1.).valid());
    CHECK(empty.max_interface_height(1., 1.) == 0.);
    CHECK(empty.max_height_for_slab(1., 1.) == 0.);
    CHECK(empty.base_height_at(1.) == 0.);
    CHECK(empty.fixed_band_height_at(candidate(2, 0.8, 2), 1.) == 0.);
    CHECK_FALSE(empty.coarsest_band_containing(1., band_height).valid());
    CHECK(band_height == 0.);
    CHECK(empty.slab_for_layer(0) == nullptr);
}

TEST_CASE("Support merge plan stays disabled without a complete nozzle inventory",
          "[SupportMerge][SupportMergePlan][Current]")
{
    Model model;
    ModelObject *source = model.add_object();
    source->add_volume(make_cube(4., 4., 1.));
    source->add_instance();
    source->ensure_on_bed();
    source->config.set("enable_support", true);
    source->config.set("support_filament", 2);
    source->config.set("support_interface_filament", 1);

    Print print;
    print.apply(model, support_merge_config());
    print.set_status_silent();
    print.set_no_check_flag(true);
    PrintObject &object = *print.get_object(0);
    object.clear_layers();
    for (int idx = 0; idx < 6; ++idx) {
        const double print_z = 0.1 * double(idx + 1);
        object.add_layer(idx, 0.1, print_z, print_z - 0.05);
    }

    const SupportMergePlan plan = make_support_merge_plan(object);
    CHECK_FALSE(plan.enabled);
    CHECK(plan.layer_print_z.empty());
    CHECK(plan.candidates_per_layer.empty());
    CHECK(plan.interface_candidates_per_layer.empty());
    CHECK(plan.fixed_bands_per_filament.empty());
    CHECK(plan.slabs.empty());
    CHECK(plan.slab_index_per_layer.empty());
}

TEST_CASE("Support merge plan builds multi-nozzle slabs from sliced regions",
          "[SupportMerge][SupportMergePlan][MultiNozzle][Current]")
{
    DynamicPrintConfig config = support_merge_config();
    Model model;
    ModelObject *source = model.add_object();
    ModelMaterial *first = model.add_material("fine");
    first->config.set("extruder", 1);
    ModelMaterial *second = model.add_material("coarse");
    second->config.set("extruder", 2);
    ModelVolume *first_volume = source->add_volume(make_cube(4., 4., 1.));
    first_volume->set_material_id("fine");
    first_volume->config.set("wall_filament", 1);
    first_volume->config.set("sparse_infill_filament", 1);
    first_volume->config.set("solid_infill_filament", 1);
    ModelVolume *second_volume = source->add_volume(make_cube(2., 4., 1.));
    second_volume->set_material_id("coarse");
    second_volume->config.set("wall_filament", 2);
    second_volume->config.set("sparse_infill_filament", 2);
    second_volume->config.set("solid_infill_filament", 2);
    second_volume->translate(Vec3d(1., 0., 0.));
    source->add_instance();
    source->ensure_on_bed();
    source->config.set("enable_support", true);
    source->config.set("support_filament", 2);
    source->config.set("support_interface_filament", 1);

    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    PrintObject &object = *print.get_object(0);
    REQUIRE(object.num_printing_regions() >= 1);
    object.clear_layers();
    const ExPolygon area(Points{
        Point::new_scale(0., 0.), Point::new_scale(4., 0.),
        Point::new_scale(4., 4.), Point::new_scale(0., 4.)
    });
    for (int idx = 0; idx < 8; ++idx) {
        const double print_z = 0.1 * double(idx + 1);
        Layer *layer = object.add_layer(
            idx, 0.1, print_z, print_z - 0.05);
        for (size_t region_idx = 0;
             region_idx < object.num_printing_regions(); ++region_idx) {
            LayerRegion *region = layer->add_region(
                &object.printing_region(int(region_idx)));
            region->slices.append(ExPolygons{area}, stInternal);
        }
    }

    const SupportMergePlan plan = make_support_merge_plan(object);
    REQUIRE(plan.enabled);
    REQUIRE(plan.layer_print_z.size() == 8);
    REQUIRE_FALSE(plan.candidates_per_layer.empty());
    REQUIRE_FALSE(plan.interface_candidates_per_layer.empty());
    REQUIRE_FALSE(plan.fixed_bands_per_filament.empty());
    REQUIRE_FALSE(plan.slabs.empty());
    REQUIRE_FALSE(plan.slab_index_per_layer.empty());
    CHECK(plan.interface_fold_enabled);
    CHECK(std::all_of(plan.slabs.begin(), plan.slabs.end(),
                      [](const SupportMergePlan::Slab &slab) {
                          return slab.top_idx >= slab.bottom_idx &&
                                 slab.height > 0. &&
                                 slab.filament_id > 0;
                      }));
    CHECK(plan.slab_for_layer(0) != nullptr);
}
