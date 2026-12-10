#include <catch2/catch.hpp>

#include "libslic3r/GCode/WipeTower.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig wipe_config(unsigned filament_count)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(filament_count);
    config.set("enable_prime_tower", true);
    config.set("single_extruder_multi_material", true);
    config.set("enable_support", true);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("skirt_loops", 0);
    config.option<ConfigOptionFloats>("filament_diameter")->values =
        std::vector<double>(filament_count, 1.75);
    config.option<ConfigOptionStrings>("filament_type")->values =
        std::vector<std::string>(filament_count, "PLA");
    config.option<ConfigOptionStrings>("filament_colour")->values =
        std::vector<std::string>(filament_count, "#00AA00");
    config.set_deserialize_strict("timelapse_type", "1");
    return config;
}

class WipeFixture {
public:
    WipeFixture(const std::vector<unsigned> &tools,
                const DynamicPrintConfig &config)
    {
        for (size_t i = 0; i < tools.size(); ++i) {
            ModelObject *object = model.add_object();
            TriangleMesh pillar = make_cube(4., 4., 10.);
            pillar.translate(Vec3f(8., 0., 0.));
            TriangleMesh beam = make_cube(20., 4., 2.);
            beam.translate(Vec3f(0., 0., 10.));
            object->add_volume(pillar);
            object->add_volume(beam);
            object->add_instance();
            object->instances.front()->set_offset(Vec3d(30. * double(i), 0., 0.));
            object->config.set("extruder", int(tools[i] + 1));
            object->ensure_on_bed();
            print.auto_assign_extruders(object);
        }
        print.apply(model, config);
        print.set_status_silent();
        print.set_no_check_flag(true);
        print.process();
    }

    Model model;
    Print print;
};

std::vector<const WipeTower::ToolChangeResult *> transitions(const WipeTowerData &data)
{
    std::vector<const WipeTower::ToolChangeResult *> result;
    for (const auto &layer : data.tool_changes)
        for (const auto &tcr : layer)
            if (tcr.is_tool_change && tcr.initial_tool >= 0 && tcr.new_tool >= 0)
                result.push_back(&tcr);
    return result;
}

bool has_motion_gcode(const std::string &gcode)
{
    return gcode.find("G1") != std::string::npos ||
           gcode.find("G2") != std::string::npos ||
           gcode.find("G3") != std::string::npos;
}

float first_purge_volume(const WipeTowerData &data, int initial_tool, int new_tool)
{
    for (const auto *tcr : transitions(data))
        if (tcr->initial_tool == initial_tool && tcr->new_tool == new_tool)
            return tcr->purge_volume;
    return -1.f;
}

} // namespace

TEST_CASE("Current wipe tower emits geometry for one transition",
          "[WipeTower][Current]")
{
    const WipeFixture fixture({0, 1}, wipe_config(2));
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    const auto changes = transitions(data);

    REQUIRE(fixture.print.has_wipe_tower());
    REQUIRE(data.number_of_toolchanges > 0);
    REQUIRE_FALSE(changes.empty());
    REQUIRE(std::any_of(data.tool_changes.begin(), data.tool_changes.end(),
                        [](const auto &layer) {
                            return std::count_if(layer.begin(), layer.end(),
                                                 [](const auto &tcr) {
                                                     return tcr.is_tool_change;
                                                 }) == 1;
                        }));

    const auto *change = changes.front();
    REQUIRE(change->initial_tool != change->new_tool);
    REQUIRE(change->extrusions.size() >= 2);
    REQUIRE(std::any_of(change->extrusions.begin() + 1,
                        change->extrusions.end(),
                        [&](const WipeTower::Extrusion &extrusion) {
                            return extrusion.width > 0.f &&
                                   (extrusion.pos - (&extrusion - 1)->pos).norm() > 0.f;
                        }));
    REQUIRE_FALSE(change->gcode.empty());
    REQUIRE(has_motion_gcode(change->gcode));
    REQUIRE(data.depth > 0.f);
}

TEST_CASE("Current wipe tower preserves multiple transition structure",
          "[WipeTower][Current]")
{
    const WipeFixture fixture({0, 1, 2}, wipe_config(3));
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    const auto changes = transitions(data);
    std::set<std::pair<int, int>> pairs;
    size_t max_layer_changes = 0;

    for (const auto &layer : data.tool_changes)
        max_layer_changes = std::max(max_layer_changes, size_t(std::count_if(
            layer.begin(), layer.end(), [](const auto &tcr) {
                return tcr.is_tool_change;
            })));
    for (const auto *change : changes)
        pairs.emplace(change->initial_tool, change->new_tool);

    REQUIRE(fixture.print.has_wipe_tower());
    REQUIRE(max_layer_changes >= 2);
    REQUIRE(pairs.size() >= 2);
    REQUIRE(changes.size() <= size_t(data.number_of_toolchanges));
    REQUIRE(std::all_of(changes.begin(), changes.end(), [](const auto *change) {
        return change->initial_tool != change->new_tool &&
               !change->extrusions.empty() && !change->gcode.empty();
    }));
}

TEST_CASE("Current wipe tower reports changed purge volumes",
          "[WipeTower][Purge][Current]")
{
    DynamicPrintConfig low_config = wipe_config(2);
    low_config.option<ConfigOptionFloats>("flush_volumes_matrix")->values =
        {0., 600., 600., 0.};
    low_config.option<ConfigOptionFloats>("flush_multiplier")->values = {1.};
    low_config.option<ConfigOptionFloats>("grab_length")->values = {0.};

    DynamicPrintConfig high_config = low_config;
    high_config.option<ConfigOptionFloats>("flush_volumes_matrix")->values[1] = 1200.;

    const WipeFixture low_fixture({0, 1}, low_config);
    const float low =
        first_purge_volume(low_fixture.print.wipe_tower_data(), 0, 1);
    const WipeFixture high_fixture({0, 1}, high_config);
    const float high =
        first_purge_volume(high_fixture.print.wipe_tower_data(), 0, 1);

    REQUIRE(low > 0.f);
    REQUIRE(high > 0.f);
    REQUIRE(high > low);
    REQUIRE(high - low >= 590.f);
}

TEST_CASE("Current wipe tower priming and single-tool generation are no-ops",
          "[WipeTower][Priming][Current]")
{
    DynamicPrintConfig config = wipe_config(1);
    config.set("enable_support", false);
    config.set_deserialize_strict("timelapse_type", "0");
    const WipeFixture fixture({0}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    REQUIRE_FALSE(fixture.print.has_wipe_tower());
    REQUIRE(data.number_of_toolchanges <= 0);
    REQUIRE(data.tool_changes.empty());
    REQUIRE_FALSE(data.priming);
}

TEST_CASE("Current wipe tower caches finite front-edge priming geometry",
          "[WipeTower][Priming][Current]")
{
    const WipeFixture fixture({0, 1, 2}, wipe_config(3));
    const WipeTowerData &data = fixture.print.wipe_tower_data();

    REQUIRE(data.priming);
    REQUIRE_FALSE(data.priming->empty());
    std::set<int> primed_tools;
    for (const auto &result : *data.priming) {
        CHECK(result.priming);
        CHECK(result.initial_tool >= 0);
        CHECK(result.new_tool >= 0);
        CHECK_FALSE(result.gcode.empty());
        CHECK_FALSE(result.extrusions.empty());
        primed_tools.insert(result.new_tool);
        for (const auto &extrusion : result.extrusions) {
            CHECK(std::isfinite(extrusion.pos.x()));
            CHECK(std::isfinite(extrusion.pos.y()));
            CHECK(std::isfinite(extrusion.width));
            CHECK(extrusion.width >= 0.f);
        }
    }
    CHECK(primed_tools.size() >= 2);
}

TEST_CASE("Current multi-tool print omits wipe data when tower is disabled",
          "[WipeTower][NoTower][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    config.set("enable_prime_tower", false);
    const WipeFixture fixture({0, 1, 2}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();

    REQUIRE_FALSE(fixture.print.has_wipe_tower());
    CHECK(data.number_of_toolchanges <= 0);
    CHECK(data.tool_changes.empty());
    CHECK_FALSE(data.final_purge);
    CHECK_FALSE(data.priming);
    CHECK(data.used_filament.empty());
    CHECK(data.depth == 0.f);
}
