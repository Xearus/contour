#include <catch2/catch.hpp>

#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig print_config(unsigned int filaments = 2)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(filaments);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.set("enable_support", false);
    config.set("machine_start_gcode", std::string());
    config.set("machine_end_gcode", std::string());
    config.set("change_filament_gcode", std::string());
    config.set("printing_by_object_gcode", std::string());
    config.option<ConfigOptionFloats>("filament_diameter")->values =
        std::vector<double>(filaments, 1.75);
    config.option<ConfigOptionStrings>("filament_type")->values =
        std::vector<std::string>(filaments, "PLA");
    config.option<ConfigOptionStrings>("filament_colour")->values =
        std::vector<std::string>(filaments, "#00AA00");
    config.option<ConfigOptionStrings>("filament_start_gcode")->values =
        std::vector<std::string>(filaments);
    config.option<ConfigOptionStrings>("filament_end_gcode")->values =
        std::vector<std::string>(filaments);
    std::vector<double> flush(filaments * filaments, 500.);
    for (unsigned int i = 0; i < filaments; ++i)
        flush[i * filaments + i] = 0.;
    config.option<ConfigOptionFloats>("flush_volumes_matrix")->values = flush;
    config.option<ConfigOptionFloats>("flush_multiplier")->values = { 1. };
    config.option<ConfigOptionFloats>("grab_length")->values = { 0. };
    return config;
}

DynamicPrintConfig three_tool_print_config()
{
    DynamicPrintConfig config = print_config(3);
    config.option<ConfigOptionEnumsGeneric>("extruder_type", true)->values =
        { int(etDirectDrive), int(etDirectDrive), int(etDirectDrive) };
    config.option<ConfigOptionEnumsGeneric>("nozzle_volume_type", true)->values =
        { int(nvtStandard), int(nvtStandard), int(nvtStandard) };
    config.option<ConfigOptionStrings>("extruder_variant_list", true)->values =
        { "Direct Drive Standard", "Direct Drive Standard",
          "Direct Drive Standard" };
    config.option<ConfigOptionStrings>("printer_extruder_variant", true)->values =
        { "Direct Drive Standard", "Direct Drive Standard",
          "Direct Drive Standard" };
    config.option<ConfigOptionStrings>("print_extruder_variant", true)->values =
        { "Direct Drive Standard", "Direct Drive Standard",
          "Direct Drive Standard" };
    config.option<ConfigOptionInts>("printer_extruder_id", true)->values = { 1, 2, 3 };
    config.option<ConfigOptionInts>("print_extruder_id", true)->values = { 1, 2, 3 };
    return config;
}

void add_object(Model &model, unsigned int tool, double x, double z = 1.)
{
    ModelObject *object = model.add_object();
    object->name = "current-print-" + std::to_string(tool);
    object->add_volume(make_cube(8., 8., z));
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(x, 0., 0.));
    object->instances.front()->arrange_order = int(tool);
    object->config.set("extruder", int(tool + 1));
    object->ensure_on_bed();
}

void add_bridge(Model &model, unsigned int model_tool, double offset_x = 0.)
{
    ModelObject *object = model.add_object();
    TriangleMesh pillar = make_cube(4., 4., 5.);
    pillar.translate(Vec3f(8., 0., 0.));
    TriangleMesh beam = make_cube(20., 4., 2.);
    beam.translate(Vec3f(0., 0., 5.));
    object->add_volume(pillar);
    object->add_volume(beam);
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(offset_x, 0., 0.));
    object->config.set("extruder", int(model_tool + 1));
    object->config.set("enable_support", true);
    object->config.set("enforce_support_layers", 20);
    object->config.set("support_filament", 2);
    object->config.set("support_interface_filament", 2);
    object->ensure_on_bed();
}

class PrintFixture {
public:
    PrintFixture(const DynamicPrintConfig &config, Model &&source,
                 const char *output_path)
        : model(std::move(source)), output(output_path)
    {
        for (ModelObject *object : model.objects)
            print.auto_assign_extruders(object);
        print.apply(model, config);
        print.set_plate_origin(Vec3d::Zero());
        print.set_status_silent();
        print.set_no_check_flag(true);
        print.process();
        REQUIRE(print.export_gcode(output, &result) == output);
        std::ifstream stream(output);
        REQUIRE(stream.good());
        gcode.assign(std::istreambuf_iterator<char>(stream),
                     std::istreambuf_iterator<char>());
    }

    ~PrintFixture()
    {
        std::remove(output.c_str());
    }

    Model model;
    Print print;
    GCodeProcessorResult result;
    std::string output;
    std::string gcode;
};

bool is_extrusion(const GCodeProcessorResult::MoveVertex &move)
{
    return move.type == EMoveType::Extrude && move.delta_extruder > 0.f;
}

std::vector<unsigned char> tool_changes(const GCodeProcessorResult &result)
{
    std::vector<unsigned char> tools;
    for (const auto &move : result.moves)
        if (move.type == EMoveType::Tool_change)
            tools.push_back(move.extruder_id);
    return tools;
}

std::vector<int> labeled_object_order(const GCodeProcessorResult &result)
{
    std::vector<int> labels;
    for (const auto &move : result.moves) {
        if (!is_extrusion(move) || move.object_label_id < 0)
            continue;
        if (std::find(labels.begin(), labels.end(), move.object_label_id) == labels.end())
            labels.push_back(move.object_label_id);
    }
    return labels;
}

std::pair<float, float> labeled_x_range(const GCodeProcessorResult &result, int label)
{
    float minimum = INFINITY;
    float maximum = -INFINITY;
    for (const auto &move : result.moves)
        if (is_extrusion(move) && move.object_label_id == label) {
            minimum = std::min(minimum, move.position.x());
            maximum = std::max(maximum, move.position.x());
        }
    return { minimum, maximum };
}

void require_finite_print_geometry(const Print &print)
{
    for (const PrintObject *object : print.objects()) {
        REQUIRE_FALSE(object->layers().empty());
        for (const Layer *layer : object->layers()) {
            CHECK(std::isfinite(layer->print_z));
            CHECK(layer->print_z > 0.);
            double volume = 0.;
            for (const LayerRegion *region : layer->regions()) {
                CHECK(std::isfinite(region->perimeters.total_volume()));
                CHECK(std::isfinite(region->fills.total_volume()));
                volume += region->perimeters.total_volume();
                volume += region->fills.total_volume();
            }
            CHECK(volume >= 0.);
        }
    }
}

void require_finite_moves(const GCodeProcessorResult &result)
{
    REQUIRE_FALSE(result.moves.empty());
    for (const auto &move : result.moves) {
        CHECK(std::isfinite(move.delta_extruder));
        CHECK(std::isfinite(move.feedrate));
        CHECK(std::isfinite(move.width));
        CHECK(std::isfinite(move.height));
        CHECK(std::isfinite(move.mm3_per_mm));
        CHECK(std::isfinite(move.fan_speed));
        CHECK(std::isfinite(move.position.x()));
        CHECK(std::isfinite(move.position.y()));
        CHECK(std::isfinite(move.position.z()));
    }
}

float ordinary_retraction_length(const GCodeProcessorResult &result)
{
    float shortest = INFINITY;
    for (const auto &move : result.moves)
        if (move.type == EMoveType::Retract && move.delta_extruder < 0.f)
            shortest = std::min(shortest, -move.delta_extruder);
    return shortest;
}

bool contains_tool_sequence(const std::vector<unsigned char> &changes,
                            const std::vector<unsigned char> &sequence)
{
    for (size_t start = 0; start + sequence.size() <= changes.size(); ++start)
        if (std::equal(sequence.begin(), sequence.end(), changes.begin() + start))
            return true;
    return false;
}

} // namespace

TEST_CASE("Current print by-layer obeys tool order while retaining global layers",
          "[Print][ToolOrdering][ByLayer][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.option<ConfigOptionInts>("first_layer_print_sequence")->values = { 0, 1 };

    Model model;
    add_object(model, 0, 0.);
    add_object(model, 1, 55.);
    const PrintFixture fixture(config, std::move(model), "./current_print_by_layer.gcode");

    const auto &ordering = fixture.print.tool_ordering();
    REQUIRE_FALSE(ordering.empty());
    REQUIRE(ordering.front().extruders == std::vector<unsigned int>({ 0, 1 }));
    const auto changes = tool_changes(fixture.result);
    REQUIRE(changes.size() >= 1);
    CHECK((changes.front() == 1 || changes.front() == 0));
    CHECK(std::find(changes.begin(), changes.end(), 1) != changes.end());

    const auto labels = labeled_object_order(fixture.result);
    REQUIRE(labels.size() == 2);
    const auto left = labeled_x_range(fixture.result, labels[0]);
    const auto right = labeled_x_range(fixture.result, labels[1]);
    REQUIRE(left.first < left.second);
    REQUIRE(right.first < right.second);
    CHECK(left.second < right.first);

    float previous_z = 0.f;
    size_t resets = 0;
    for (const auto &move : fixture.result.moves) {
        if (!is_extrusion(move))
            continue;
        if (move.position.z() + 1.e-3f < previous_z)
            ++resets;
        previous_z = std::max(previous_z, move.position.z());
    }
    CHECK(resets == 0);
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current print by-object completes one region before the next",
          "[Print][ToolOrdering][ByObject][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.option<ConfigOptionEnum<PrintSequence>>("print_sequence")->value =
        PrintSequence::ByObject;

    Model model;
    add_object(model, 0, 0.);
    add_object(model, 1, 70.);
    const PrintFixture fixture(config, std::move(model), "./current_print_by_object.gcode");

    REQUIRE(fixture.print.is_sequential_print());
    REQUIRE(fixture.print.sequential_print_data().has_value());
    const auto &sequential = *fixture.print.sequential_print_data();
    REQUIRE(sequential.print_object_order.size() == 2);
    REQUIRE(sequential.object_tool_ordering_map.size() == 2);
    CHECK(sequential.object_tool_ordering_map.at(sequential.print_object_order[0])
              .all_extruders() == std::vector<unsigned int>({ 0 }));
    CHECK(sequential.object_tool_ordering_map.at(sequential.print_object_order[1])
              .all_extruders() == std::vector<unsigned int>({ 1 }));

    const auto labels = labeled_object_order(fixture.result);
    REQUIRE(labels.size() == 2);
    const int second_label_start =
        int(std::find_if(fixture.result.moves.begin(), fixture.result.moves.end(),
                         [&](const auto &move) {
                             return is_extrusion(move) &&
                                    move.object_label_id == labels[1];
                         }) - fixture.result.moves.begin());
    float completed_z = 0.f;
    bool saw_second = false;
    float restarted_z = 0.f;
    for (size_t i = 0; i < fixture.result.moves.size(); ++i) {
        const auto &move = fixture.result.moves[i];
        if (!is_extrusion(move))
            continue;
        if (move.object_label_id == labels[0] && !saw_second)
            completed_z = std::max(completed_z, move.position.z());
        else if (move.object_label_id == labels[1]) {
            if (!saw_second)
                restarted_z = move.position.z();
            saw_second = true;
        }
    }
    CHECK(second_label_start > 0);
    CHECK(saw_second);
    CHECK(restarted_z + 0.5f < completed_z);

    const auto first_tools = std::count_if(
        fixture.result.moves.begin(), fixture.result.moves.end(),
        [&](const auto &move) {
            return is_extrusion(move) && move.object_label_id == labels[0] &&
                   move.extruder_id == 0;
        });
    const auto second_tools = std::count_if(
        fixture.result.moves.begin(), fixture.result.moves.end(),
        [&](const auto &move) {
            return is_extrusion(move) && move.object_label_id == labels[1] &&
                   move.extruder_id == 1;
        });
    CHECK(first_tools > 0);
    CHECK(second_tools > 0);
    REQUIRE(std::all_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                        [&](const auto &move) {
                            return !is_extrusion(move) ||
                                   move.object_label_id != labels[0] ||
                                   move.extruder_id == 0;
                        }));
    REQUIRE(std::all_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                        [&](const auto &move) {
                            return !is_extrusion(move) ||
                                   move.object_label_id != labels[1] ||
                                   move.extruder_id == 1;
                        }));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current print plans support and wipe transitions with their assigned tool",
          "[Print][Support][WipeTower][ToolOrdering][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.set("enable_prime_tower", true);
    config.set("enable_support", true);
    config.set("single_extruder_multi_material", true);
    config.set_deserialize_strict("timelapse_type", "1");
    config.option<ConfigOptionBools>("filament_is_support", true)->values =
        { false, true };

    Model model;
    add_bridge(model, 0);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_support_wipe.gcode");

    REQUIRE(fixture.print.has_wipe_tower());
    REQUIRE(fixture.print.support_material_on_wipe_tower());
    const auto &tower = fixture.print.wipe_tower_data();
    REQUIRE(tower.number_of_toolchanges > 0);
    size_t transitions = 0;
    for (const auto &layer : tower.tool_changes)
        for (const auto &change : layer)
            if (change.is_tool_change) {
                ++transitions;
                CHECK(change.initial_tool >= 0);
                CHECK(change.new_tool >= 0);
                CHECK(change.initial_tool != change.new_tool);
                CHECK(change.purge_volume > 0.f);
                CHECK_FALSE(change.gcode.empty());
                CHECK_FALSE(change.extrusions.empty());
                for (const auto &extrusion : change.extrusions) {
                    CHECK(std::isfinite(extrusion.pos.x()));
                    CHECK(std::isfinite(extrusion.pos.y()));
                    CHECK(std::isfinite(extrusion.width));
                    CHECK(extrusion.width >= 0.f);
                }
                CHECK(std::any_of(change.extrusions.begin(), change.extrusions.end(),
                                  [](const WipeTower::Extrusion &extrusion) {
                                      return extrusion.width > 0.f;
                                  }));
            }
    CHECK(transitions == size_t(tower.number_of_toolchanges));

    const PrintObject &object = *fixture.print.objects().front();
    REQUIRE_FALSE(object.support_layers().empty());
    REQUIRE(std::any_of(object.support_layers().begin(), object.support_layers().end(),
                        [](const SupportLayer *layer) {
                            return !layer->support_fills.empty() &&
                                   std::isfinite(layer->support_fills.total_volume()) &&
                                   layer->support_fills.total_volume() > 0.;
                        }));
    CHECK(object.config().support_filament.value == 2);
    CHECK(object.config().support_interface_filament.value == 2);
    CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                      [](const auto &move) {
                          return is_extrusion(move) && move.extruder_id == 0;
                      }));
    CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                      [](const auto &move) {
                          return is_extrusion(move) && move.extruder_id == 1;
                      }));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current print emits configured cooling and retraction settings",
          "[Print][GCode][Cooling][Retraction][Current]")
{
    DynamicPrintConfig short_config = print_config(1);
    short_config.option<ConfigOptionFloats>("retraction_length")->values = { 0.35 };
    short_config.option<ConfigOptionFloats>("retraction_speed")->values = { 35. };
    short_config.option<ConfigOptionInts>("fan_min_speed")->values = { 30 };
    short_config.option<ConfigOptionInts>("fan_max_speed")->values = { 30 };
    short_config.option<ConfigOptionInts>("fan_cooling_layer_time")->values = { 1000 };
    short_config.option<ConfigOptionBools>("reduce_fan_stop_start_freq")->values =
        { true };
    short_config.option<ConfigOptionFloats>("retraction_minimum_travel")->values =
        { 0.5 };
    short_config.set("use_relative_e_distances", true);

    Model short_model;
    add_object(short_model, 0, 0., 0.8);
    const PrintFixture short_fixture(
        short_config, std::move(short_model), "./current_print_short_retract.gcode");

    DynamicPrintConfig long_config = short_config;
    long_config.option<ConfigOptionFloats>("retraction_length")->values = { 1.2 };
    long_config.option<ConfigOptionInts>("fan_min_speed")->values = { 80 };
    long_config.option<ConfigOptionInts>("fan_max_speed")->values = { 80 };
    Model long_model;
    add_object(long_model, 0, 0., 0.8);
    const PrintFixture long_fixture(
        long_config, std::move(long_model), "./current_print_long_retract.gcode");

    const float short_retraction = ordinary_retraction_length(short_fixture.result);
    const float long_retraction = ordinary_retraction_length(long_fixture.result);
    REQUIRE(short_retraction != INFINITY);
    REQUIRE(long_retraction != INFINITY);
    CHECK(short_retraction == Approx(0.35f));
    CHECK(long_retraction == Approx(1.2f));
    CHECK(long_retraction > short_retraction + 0.7f);

    float short_fan = 0.f;
    float long_fan = 0.f;
    for (const auto &move : short_fixture.result.moves)
        short_fan = std::max(short_fan, move.fan_speed);
    for (const auto &move : long_fixture.result.moves)
        long_fan = std::max(long_fan, move.fan_speed);
    CHECK(short_fan == Approx(30.f).epsilon(0.03));
    CHECK(long_fan == Approx(80.f).epsilon(0.03));
    CHECK(long_fan > short_fan + 45.f);
    require_finite_moves(short_fixture.result);
    require_finite_moves(long_fixture.result);
}

TEST_CASE("Current print exports sequential support and raft before model geometry",
          "[Print][Support][Raft][ToolOrdering][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.option<ConfigOptionEnum<PrintSequence>>("print_sequence")->value =
        PrintSequence::ByObject;
    config.set("enable_support", true);
    config.set("raft_layers", 2);

    Model model;
    add_bridge(model, 0, 0.);
    add_bridge(model, 0, 70.);
    Print print;
    for (ModelObject *object : model.objects)
        print.auto_assign_extruders(object);
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();

    REQUIRE(print.is_sequential_print());
    REQUIRE(print.objects().size() == 2);
    REQUIRE(print.sequential_print_data().has_value());
    for (const PrintObject *object : print.objects()) {
        REQUIRE_FALSE(object->support_layers().empty());
        REQUIRE(object->support_layers().size() >= 2);
        CHECK(std::any_of(object->support_layers().begin(),
                          object->support_layers().end(),
                          [](const SupportLayer *layer) {
                              return !layer->support_fills.empty() &&
                                     layer->support_fills.total_volume() > 0.;
                          }));
    }
    CHECK_FALSE(print.sequential_print_data()->print_object_order.empty());
    CHECK(std::all_of(print.objects().begin(), print.objects().end(),
                      [](const PrintObject *object) {
                          return !object->layers().empty();
                      }));
    require_finite_print_geometry(print);
}

TEST_CASE("Current print orders different-diameter nozzles across the layer",
          "[Print][ToolOrdering][MultiNozzle][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.option<ConfigOptionInts>("first_layer_print_sequence")->values =
        { 1, 0 };
    config.option<ConfigOptionFloats>("nozzle_diameter")->values =
        { 0.35, 0.6 };

    Model model;
    add_object(model, 0, 0.);
    add_object(model, 1, 25.);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_three_tools.gcode");

    REQUIRE_FALSE(fixture.print.tool_ordering().empty());
    CHECK(fixture.print.tool_ordering().front().extruders ==
          std::vector<unsigned int>({ 0, 1 }));
    for (unsigned char tool = 0; tool < 2; ++tool)
        CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                          [tool](const auto &move) {
                              return is_extrusion(move) &&
                                     move.extruder_id == tool;
                          }));
    const auto changes = tool_changes(fixture.result);
    REQUIRE_FALSE(changes.empty());
    CHECK((changes.front() == 1 || changes.front() == 0));
    CHECK(std::find(changes.begin(), changes.end(), 1) != changes.end());
    const auto first_extrusion = std::find_if(
        fixture.result.moves.begin(), fixture.result.moves.end(), is_extrusion);
    REQUIRE(first_extrusion != fixture.result.moves.end());
    CHECK(first_extrusion->extruder_id == 0);
    CHECK(fixture.print.config().nozzle_diameter.get_at(0) == Approx(0.35));
    CHECK(fixture.print.config().nozzle_diameter.get_at(1) == Approx(0.6));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current print keeps custom GCode around a fixed-height layer grid",
          "[Print][GCode][LayerHeight][Current]")
{
    DynamicPrintConfig config = print_config(1);
    config.set("layer_height", 0.25);
    config.set("initial_layer_print_height", 0.35);
    config.set("machine_start_gcode", std::string("; CURRENT-START\n"));
    config.set("machine_end_gcode", std::string("; CURRENT-END\n"));

    Model model;
    add_object(model, 0, 0., 2.);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_gcode_markers.gcode");

    const std::string::size_type start = fixture.gcode.find("; CURRENT-START");
    REQUIRE(start != std::string::npos);
    REQUIRE(fixture.gcode.find("; CURRENT-END") != std::string::npos);
    const PrintObject &object = *fixture.print.objects().front();
    REQUIRE(object.layers().size() >= 7);
    CHECK(object.layers().front()->print_z == Approx(0.35));
    for (size_t i = 1; i < object.layers().size(); ++i)
        CHECK(object.layers()[i]->print_z - object.layers()[i - 1]->print_z ==
              Approx(0.25).epsilon(0.01));
    CHECK(object.layers().back()->print_z == Approx(2.1));

    for (const auto &move : fixture.result.moves)
        if (is_extrusion(move))
            CHECK(move.print_z >= 0.35f - 1.e-3f);
    require_finite_print_geometry(fixture.print);
}

TEST_CASE("Current print rejects a model below the complete printable layer height",
          "[Print][LayerHeight][Invalid][Current]")
{
    DynamicPrintConfig config = print_config(1);
    config.set("layer_height", 0.5);
    config.set("initial_layer_print_height", 0.5);
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(8., 8., 0.05));
    object->add_instance();

    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    REQUIRE_THROWS_AS(print.process(), Slic3r::SlicingError);
}

TEST_CASE("Current full print coordinates support priming and three model tools",
          "[Print][Support][WipeTower][ThreeTools][Current]")
{
    DynamicPrintConfig config = three_tool_print_config();
    config.set("enable_prime_tower", true);
    config.set("enable_support", true);
    config.set("single_extruder_multi_material", true);
    config.set_deserialize_strict("timelapse_type", "1");

    Model model;
    add_bridge(model, 0, 0.);
    add_object(model, 1, 70., 1.2);
    add_object(model, 2, 125., 1.2);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_three_tool_support.gcode");

    REQUIRE(fixture.print.has_wipe_tower());
    REQUIRE(fixture.print.wipe_tower_data().number_of_toolchanges >= 2);
    const PrintObject &supported = *fixture.print.objects().front();
    REQUIRE(std::any_of(supported.support_layers().begin(),
                        supported.support_layers().end(),
                        [](const SupportLayer *layer) {
                            return !layer->support_fills.empty() &&
                                   layer->support_fills.total_volume() > 0.;
                        }));
    for (unsigned char tool = 0; tool < 3; ++tool)
        CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                          [tool](const auto &move) {
                              return is_extrusion(move) &&
                                     move.extruder_id == tool;
                          }));
    CHECK(std::all_of(fixture.print.wipe_tower_data().tool_changes.begin(),
                      fixture.print.wipe_tower_data().tool_changes.end(),
                      [](const auto &layer) {
                          return std::all_of(layer.begin(), layer.end(),
                                             [](const auto &change) {
                                                 return !change.is_tool_change ||
                                                        (change.initial_tool >= 0 &&
                                                         change.new_tool >= 0 &&
                                                         change.initial_tool !=
                                                             change.new_tool);
                                             });
                      }));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current full print directly changes three tools without a tower",
          "[Print][ToolOrdering][ThreeTools][NoTower][Current]")
{
    DynamicPrintConfig config = three_tool_print_config();
    config.set("enable_prime_tower", false);
    config.option<ConfigOptionInts>("first_layer_print_sequence")->values =
        { 2, 0, 1 };

    Model model;
    add_object(model, 0, 0., 0.8);
    add_object(model, 1, 55., 0.8);
    add_object(model, 2, 110., 0.8);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_three_tools_no_tower.gcode");

    REQUIRE_FALSE(fixture.print.has_wipe_tower());
    const auto &first = fixture.print.tool_ordering().front();
    const std::set<unsigned int> first_tools(first.extruders.begin(),
                                             first.extruders.end());
    CHECK(first_tools == std::set<unsigned int>({ 0, 1, 2 }));
    const auto changes = tool_changes(fixture.result);
    REQUIRE(changes.size() >= 2);
    std::set<unsigned char> changed_tools(changes.begin(), changes.end());
    CHECK(changed_tools.size() >= 3);
    for (unsigned char tool = 0; tool < 3; ++tool)
        CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                          [tool](const auto &move) {
                              return is_extrusion(move) &&
                                     move.extruder_id == tool;
                          }));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current full print emits ordered custom tool events as a sequence",
          "[Print][CustomGCode][ToolOrdering][Current]")
{
    DynamicPrintConfig config = three_tool_print_config();
    config.set("enable_prime_tower", false);

    Model model;
    add_object(model, 0, 0., 1.);
    CustomGCode::Info &custom = model.plates_custom_gcodes[0];
    custom.mode = CustomGCode::MultiAsSingle;
    custom.gcodes = {
        { 0.2, CustomGCode::ToolChange, 2, "", "" },
        { 0.4, CustomGCode::ToolChange, 3, "", "" },
        { 0.6, CustomGCode::ToolChange, 1, "", "" },
    };
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_custom_tools.gcode");

    const auto changes = tool_changes(fixture.result);
    std::set<unsigned char> parsed_tools;
    for (const auto &move : fixture.result.moves)
        if (is_extrusion(move))
            parsed_tools.insert(move.extruder_id);
    REQUIRE(changes.size() >= 2);
    CHECK(contains_tool_sequence(changes, { 2, 0 }));
    CHECK(parsed_tools == std::set<unsigned char>({ 0, 2 }));
    for (unsigned char tool : parsed_tools)
        CHECK(std::any_of(fixture.result.moves.begin(), fixture.result.moves.end(),
                          [tool](const auto &move) {
                              return is_extrusion(move) &&
                                     move.extruder_id == tool;
                          }));
    REQUIRE(fixture.print.tool_ordering().layer_tools().size() >= 3);
    const std::vector<std::pair<double, unsigned int>> events =
        { { 0.2, 2 }, { 0.4, 3 }, { 0.6, 1 } };
    for (const auto &[z, tool] : events)
        CHECK(std::any_of(
            fixture.print.tool_ordering().layer_tools().begin(),
            fixture.print.tool_ordering().layer_tools().end(),
            [z, tool](const LayerTools &layer) {
                return std::abs(layer.print_z - z) < 1.e-4 &&
                       layer.extruder_override == tool;
            }));
    require_finite_print_geometry(fixture.print);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current print reports status and invalidates completed gcode state",
          "[Print][Lifecycle][Status][Invalidation][Current]")
{
    DynamicPrintConfig config = print_config(1);
    config.set("filename_format", std::string("current_{num_filaments}_"
                                             "{plate_name}"));

    Model model;
    add_object(model, 0, 0., 0.6);
    Print print;
    print.apply(model, config);
    print.set_no_check_flag(true);

    std::vector<std::pair<int, std::string>> statuses;
    print.set_status_callback([&statuses](const PrintBase::SlicingStatus &status) {
        statuses.emplace_back(status.percent, status.text);
    });
    print.process();

    REQUIRE_FALSE(statuses.empty());
    CHECK(std::any_of(statuses.begin(), statuses.end(),
                      [](const auto &status) {
                          return status.first >= 0 && !status.second.empty();
                      }));
    REQUIRE(print.is_step_done(posSlice));
    CHECK_FALSE(print.is_step_done(psGCodeExport));
    CHECK(print.output_filename("plate").find(".gcode") != std::string::npos);

    print.set_gcode_file_ready();
    REQUIRE(print.finished());
    print.set_gcode_file_invalidated();
    CHECK_FALSE(print.finished());
    CHECK(print.step_state_with_timestamp(psGCodeExport).state ==
          PrintStateBase::INVALID);

    config.set("machine_end_gcode", std::string("; CURRENT-LATE-END\n"));
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_INVALIDATED);
    CHECK(print.step_state_with_timestamp(psGCodeExport).state ==
          PrintStateBase::INVALID);
}

TEST_CASE("Current print reloads valid previous gcode",
          "[Print][GCode][Reload][Current]")
{
    DynamicPrintConfig config = print_config(1);
    Model model;
    add_object(model, 0, 0., 0.6);
    Print print;
    print.apply(model, config);
    print.set_plate_origin(Vec3d(7., -3., 0.));
    print.set_status_silent();

    const std::string path = "./current_print_previous.gcode";
    {
        std::ofstream output(path);
        REQUIRE(output.good());
        output << "G90\nM82\nG1 X1 Y2 Z0.2 F600\nG1 X2 E0.1 F300\n";
    }

    GCodeProcessorResult result;
    result.filament_change_sequence = { 2, 0 };
    result.nozzle_change_sequence = { 1, 0 };
    print.export_gcode_from_previous_file(path, &result);
    REQUIRE_FALSE(result.moves.empty());
    CHECK(result.filament_change_sequence ==
          std::vector<unsigned int>({ 2, 0 }));
    CHECK(result.nozzle_change_sequence ==
          std::vector<unsigned int>({ 1, 0 }));
    CHECK(std::any_of(result.moves.begin(), result.moves.end(),
                      [](const auto &move) {
                          return is_extrusion(move) &&
                                 move.position.x() == Approx(9.f);
                      }));
    std::remove(path.c_str());
}

TEST_CASE("Current print inserts i3 traditional timelapse across multiple objects",
          "[Print][GCode][Timelapse][MultiObject][Current]")
{
    DynamicPrintConfig config = print_config(2);
    config.set_deserialize_strict("printer_structure", "i3");
    config.set_deserialize_strict("timelapse_type", "0");
    config.set("time_lapse_gcode", std::string("; CURRENT-I3-TIMELAPSE\n"));
    config.set("enable_prime_tower", false);

    Model model;
    add_object(model, 0, 0., 0.8);
    add_object(model, 1, 45., 0.8);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_i3_timelapse.gcode");

    CHECK(fixture.gcode.find("; CURRENT-I3-TIMELAPSE") != std::string::npos);
    CHECK_FALSE(fixture.print.has_wipe_tower());
    CHECK_FALSE(fixture.result.support_traditional_timelapse);
    const auto labels = labeled_object_order(fixture.result);
    REQUIRE(labels.size() == 2);
    require_finite_moves(fixture.result);

    config.option<ConfigOptionEnum<PrintSequence>>("print_sequence")->value =
        PrintSequence::ByObject;
    Model sequential_model;
    add_object(sequential_model, 0, 0., 0.6);
    add_object(sequential_model, 1, 45., 0.6);
    const PrintFixture sequential(
        config, std::move(sequential_model),
        "./current_print_i3_timelapse_sequence.gcode");
    REQUIRE(sequential.print.is_sequential_print());
    CHECK((sequential.result.timelapse_warning_code & (1 << 1)) != 0);
    CHECK(sequential.gcode.find("; CURRENT-I3-TIMELAPSE") != std::string::npos);
    require_finite_moves(sequential.result);
}

TEST_CASE("Current spiral export uses continuous layers without support or tower",
          "[PrintObject][GCode][Spiral][Current]")
{
    DynamicPrintConfig config = print_config(1);
    config.set("spiral_mode", true);
    config.set("enable_support", false);
    config.set("enable_prime_tower", false);
    config.set("raft_layers", 0);
    config.set_deserialize_strict("wall_sequence", "outer wall/inner wall");

    Model model;
    add_object(model, 0, 0., 3.);
    const PrintFixture fixture(config, std::move(model),
                               "./current_print_spiral.gcode");

    REQUIRE(fixture.print.objects().size() == 1);
    REQUIRE_FALSE(fixture.result.spiral_vase_layers.empty());
    CHECK(std::all_of(fixture.result.spiral_vase_layers.begin(),
                      fixture.result.spiral_vase_layers.end(),
                      [](const auto &layer) { return layer.first > 0.f; }));
    CHECK_FALSE(fixture.print.has_wipe_tower());
    CHECK(fixture.print.objects().front()->support_layers().empty());
    CHECK(fixture.gcode.find("G2 ") == std::string::npos);
    CHECK(fixture.gcode.find("G3 ") == std::string::npos);
    require_finite_moves(fixture.result);
}

TEST_CASE("Current gcode export reports an unwritable output parent",
          "[Print][GCode][Export][Failure][Current]")
{
    DynamicPrintConfig config = print_config(1);
    Model model;
    add_object(model, 0, 0., 0.6);
    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();

    const std::string blocker = "./current_print_export_blocker";
    {
        std::ofstream stream(blocker);
        REQUIRE(stream.good());
        stream << "not a directory";
    }
    GCodeProcessorResult result;
    CHECK_THROWS_AS(
        print.export_gcode(blocker + "/out.gcode", &result),
        Slic3r::RuntimeError);
    CHECK_FALSE(print.is_step_done(psGCodeExport));
    CHECK(result.moves.empty());
    std::remove(blocker.c_str());
}
