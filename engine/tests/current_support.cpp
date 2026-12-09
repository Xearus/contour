#include <catch2/catch.hpp>

#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>

using namespace Slic3r;

namespace {

DynamicPrintConfig support_defaults()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    return config;
}

void add_bridge(Model &model, double offset_x = 0.)
{
    ModelObject *object = model.add_object();
    TriangleMesh pillar = make_cube(4., 4., 10.);
    pillar.translate(Vec3f(8., 0., 0.));
    TriangleMesh beam = make_cube(20., 4., 2.);
    beam.translate(Vec3f(0., 0., 10.));
    object->add_volume(pillar);
    object->add_volume(beam);
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(offset_x, 0., 0.));
}

void set_support_filaments(
    ModelObject &object, int model_filament, int support_filament,
    int support_interface_filament)
{
    object.config.set("extruder", model_filament);
    object.config.set("enable_support", true);
    object.config.set("enforce_support_layers", 20);
    object.config.set("support_filament", support_filament);
    object.config.set("support_interface_filament", support_interface_filament);
}

void process_bridge(Print &print, double initial_layer_height)
{
    Model model;
    add_bridge(model);

    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set("initial_layer_print_height", initial_layer_height);

    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();
}

DynamicPrintConfig wipe_tower_config()
{
    DynamicPrintConfig config = support_defaults();
    config.set_num_filaments(2);
    config.set("enable_prime_tower", true);
    config.set("enable_support", true);
    config.set("single_extruder_multi_material", true);
    config.set_deserialize_strict("timelapse_type", "1");
    config.option<ConfigOptionFloats>("filament_diameter")->values = { 1.75, 1.75 };
    config.option<ConfigOptionStrings>("filament_colour")->values =
        { "#FF0000", "#00FF00" };
    config.option<ConfigOptionStrings>("filament_type")->values = { "PLA", "PLA" };
    return config;
}

void prepare_wipe_tower_model(Model &model, unsigned object_count)
{
    for (unsigned i = 0; i < object_count; ++i)
        add_bridge(model, 30. * i);
}

void apply_model(Print &print, Model &model, const DynamicPrintConfig &config)
{
    for (ModelObject *object : model.objects) {
        object->ensure_on_bed();
        print.auto_assign_extruders(object);
    }
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
}

void require_generated_support(const PrintObject &object)
{
    ConstSupportLayerPtrsAdaptor layers = object.support_layers();
    REQUIRE_FALSE(layers.empty());
    REQUIRE(std::all_of(layers.begin(), layers.end(), [](const SupportLayer *layer) {
        return !layer->support_fills.empty()
            && layer->support_fills.total_volume() > 0.;
    }));
}

} // namespace

TEST_CASE("Current support creates deterministic three-layer raft extrusion geometry",
          "[Support][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(20., 20., 20.));
    object->add_instance();

    DynamicPrintConfig config = support_defaults();
    config.set("raft_layers", 3);

    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();

    ConstSupportLayerPtrsAdaptor layers = print.objects().front()->support_layers();
    REQUIRE(layers.size() == 3);
    REQUIRE(layers[0]->print_z == Approx(0.2));
    REQUIRE(layers[1]->print_z == Approx(0.5));
    REQUIRE(layers[2]->print_z == Approx(0.8));
    for (const SupportLayer *layer : layers) {
        REQUIRE_FALSE(layer->support_fills.empty());
        REQUIRE(layer->support_fills.total_volume() > 0.);
    }
}

TEST_CASE("Current support honors bridge first layer and layer-height bounds",
          "[Support][Current]")
{
    Print print;
    process_bridge(print, 0.4);

    ConstSupportLayerPtrsAdaptor layers = print.objects().front()->support_layers();
    REQUIRE_FALSE(layers.empty());
    REQUIRE(layers.front()->print_z == Approx(0.4));
    for (size_t i = 1; i < layers.size(); ++i) {
        const double delta = layers[i]->print_z - layers[i - 1]->print_z;
        REQUIRE(delta >= 0.1 - EPSILON);
        REQUIRE(delta <= 0.4 + EPSILON);
    }
    require_generated_support(*print.objects().front());
}

TEST_CASE("Current support interface uses the wipe tower and generates support",
          "[Support][WipeTower][Current]")
{
    DynamicPrintConfig config = wipe_tower_config();
    auto *is_support = config.option<ConfigOptionBools>("filament_is_support", true);
    is_support->get_at(1) = true;

    Print print;
    Model model;
    prepare_wipe_tower_model(model, 1);
    set_support_filaments(*model.objects.front(), 1, 0, 2);
    apply_model(print, model, config);

    REQUIRE(print.has_wipe_tower());
    REQUIRE(print.support_material_on_wipe_tower());
    print.process();

    require_generated_support(*print.objects().front());
    REQUIRE(print.wipe_tower_data().number_of_toolchanges > 0);
}

TEST_CASE("Current cross-filament support generates tower and all object supports",
          "[Support][WipeTower][Current]")
{
    DynamicPrintConfig config = wipe_tower_config();
    Print print;
    Model model;
    prepare_wipe_tower_model(model, 2);
    set_support_filaments(*model.objects[0], 1, 0, 2);
    set_support_filaments(*model.objects[1], 2, 0, 1);
    apply_model(print, model, config);

    REQUIRE(print.support_material_on_wipe_tower());
    print.process();

    REQUIRE(print.objects().size() == 2);
    for (const PrintObject *object : print.objects())
        require_generated_support(*object);
    REQUIRE(print.wipe_tower_data().number_of_toolchanges > 0);
}
