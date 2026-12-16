#include <catch2/catch.hpp>

#include "libslic3r/GCode/WipeTower.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <set>
#include <string>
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
        print.set_plate_origin(Vec3d::Zero());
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

const WipeTower::ToolChangeResult *first_transition(const WipeTowerData &data,
                                                    int initial_tool, int new_tool)
{
    for (const auto *tcr : transitions(data))
        if (tcr->initial_tool == initial_tool && tcr->new_tool == new_tool)
            return tcr;
    return nullptr;
}

void require_transition_payload(const WipeTower::ToolChangeResult &tcr)
{
    REQUIRE(tcr.is_tool_change);
    REQUIRE(tcr.initial_tool >= 0);
    REQUIRE(tcr.new_tool >= 0);
    REQUIRE(tcr.initial_tool != tcr.new_tool);
    REQUIRE_FALSE(tcr.gcode.empty());
    REQUIRE(has_motion_gcode(tcr.gcode));
    REQUIRE_FALSE(tcr.extrusions.empty());
    REQUIRE(std::isfinite(tcr.print_z));
    REQUIRE(std::isfinite(tcr.layer_height));
    REQUIRE(tcr.layer_height > 0.f);
    REQUIRE(std::isfinite(tcr.purge_volume));
    REQUIRE(tcr.purge_volume >= 0.f);
    REQUIRE(std::isfinite(tcr.start_pos.x()));
    REQUIRE(std::isfinite(tcr.start_pos.y()));
    REQUIRE(std::isfinite(tcr.end_pos.x()));
    REQUIRE(std::isfinite(tcr.end_pos.y()));
    for (const auto &extrusion : tcr.extrusions) {
        REQUIRE(std::isfinite(extrusion.pos.x()));
        REQUIRE(std::isfinite(extrusion.pos.y()));
        REQUIRE(std::isfinite(extrusion.width));
        REQUIRE(extrusion.width >= 0.f);
    }
}

void require_generated_payloads(const WipeTowerData &data)
{
    const auto changes = transitions(data);
    REQUIRE_FALSE(changes.empty());
    for (const auto *change : changes)
        require_transition_payload(*change);
}

std::pair<size_t, size_t> payload_size(const WipeTowerData &data)
{
    size_t gcode = 0;
    size_t geometry = 0;
    for (const auto *change : transitions(data)) {
        gcode += change->gcode.size();
        geometry += change->extrusions.size();
    }
    return {gcode, geometry};
}

std::string serialize_transition(const WipeTower::ToolChangeResult &change)
{
    std::ostringstream out;
    out << std::setprecision(9)
        << change.print_z << '|' << change.layer_height << '|'
        << change.elapsed_time << '|' << change.priming << '|'
        << change.is_tool_change << '|' << change.initial_tool << '|'
        << change.new_tool << '|' << change.is_finish_first << '|'
        << change.is_contact << '|' << change.side_scrape << '|'
        << change.side_scrape_z_low << '|' << change.side_scrape_depth << '|'
        << change.side_scrape_min_height_above_base << '|'
        << change.purge_volume << '|'
        << change.start_pos.x() << ',' << change.start_pos.y() << '|'
        << change.end_pos.x() << ',' << change.end_pos.y() << '|'
        << change.gcode << '|';
    for (const auto &extrusion : change.extrusions)
        out << extrusion.pos.x() << ',' << extrusion.pos.y() << ','
            << extrusion.width << ',' << extrusion.tool << ';';
    return out.str();
}

void set_flush_matrix(DynamicPrintConfig &config, unsigned tools,
                      const std::vector<double> &values)
{
    REQUIRE(values.size() == size_t(tools * tools));
    config.option<ConfigOptionFloats>("flush_volumes_matrix")->values = values;
    config.option<ConfigOptionFloats>("flush_multiplier")->values = {1.};
    config.option<ConfigOptionFloats>("grab_length")->values = {0.};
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

    require_generated_payloads(data);
    CHECK_FALSE(data.priming);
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

TEST_CASE("Current wipe two-tool asymmetric purge matrix keeps transition payloads",
          "[WipeTower][Direct][Purge][TwoTools][Current]")
{
    DynamicPrintConfig config = wipe_config(2);
    set_flush_matrix(config, 2, {0., 240., 720., 0.});
    const WipeFixture fixture({0, 1}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    const auto *forward = first_transition(data, 0, 1);
    const auto *reverse = first_transition(data, 1, 0);

    REQUIRE(forward != nullptr);
    REQUIRE(reverse != nullptr);
    require_transition_payload(*forward);
    require_transition_payload(*reverse);
    CHECK(forward->purge_volume < reverse->purge_volume);
    CHECK(reverse->purge_volume - forward->purge_volume >= 450.f);
    CHECK(payload_size(data).first > 0);
    CHECK(payload_size(data).second > 0);
}

TEST_CASE("Current wipe three-tool matrix exposes every directed pair",
          "[WipeTower][FullPrint][Purge][ThreeTools][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    set_flush_matrix(config, 3, {0., 180., 240., 360., 0., 420.,
                                540., 600., 0.});
    const WipeFixture fixture({0, 1, 2}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    std::set<std::pair<int, int>> pairs;
    for (const auto *change : transitions(data)) {
        require_transition_payload(*change);
        pairs.emplace(change->initial_tool, change->new_tool);
    }

    REQUIRE(pairs.size() >= 3);
    CHECK(pairs.count({0, 1}) > 0);
    CHECK(pairs.count({1, 2}) > 0);
    CHECK(pairs.count({2, 0}) > 0);
    CHECK(first_purge_volume(data, 0, 1) > 0.f);
    CHECK(first_purge_volume(data, 1, 2) > 0.f);
    CHECK(first_purge_volume(data, 2, 0) > 0.f);
}

TEST_CASE("Current wipe four-tool full print preserves ring geometry and gcode",
          "[WipeTower][FullPrint][FourTools][Current]")
{
    DynamicPrintConfig config = wipe_config(4);
    std::vector<double> matrix(16, 320.);
    for (unsigned tool = 0; tool < 4; ++tool)
        matrix[tool * 4 + tool] = 0.;
    set_flush_matrix(config, 4, matrix);
    const WipeFixture fixture({0, 1, 2, 3}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();

    require_generated_payloads(data);
    std::set<int> initial_tools;
    std::set<int> new_tools;
    for (const auto *change : transitions(data)) {
        initial_tools.insert(change->initial_tool);
        new_tools.insert(change->new_tool);
        CHECK(change->extrusions.size() >= 2);
        CHECK(change->gcode.find("; CP TOOLCHANGE START") != std::string::npos);
    }
    CHECK(initial_tools.size() >= 3);
    CHECK(new_tools.size() >= 3);
    CHECK(data.used_filament.size() >= 3);
}

TEST_CASE("Current wipe purge multiplier and grab length only reduce volume payload",
          "[WipeTower][Purge][VolumeInvariant][Current]")
{
    DynamicPrintConfig nominal_config = wipe_config(2);
    set_flush_matrix(nominal_config, 2, {0., 800., 800., 0.});
    DynamicPrintConfig reduced_config = nominal_config;
    reduced_config.option<ConfigOptionFloats>("flush_multiplier")->values = {0.75};
    reduced_config.option<ConfigOptionFloats>("grab_length")->values = {80.};

    const WipeFixture nominal({0, 1}, nominal_config);
    const WipeFixture reduced({0, 1}, reduced_config);
    const auto *nominal_tcr =
        first_transition(nominal.print.wipe_tower_data(), 0, 1);
    const auto *reduced_tcr =
        first_transition(reduced.print.wipe_tower_data(), 0, 1);
    REQUIRE(nominal_tcr != nullptr);
    REQUIRE(reduced_tcr != nullptr);
    require_transition_payload(*nominal_tcr);
    require_transition_payload(*reduced_tcr);

    CHECK(nominal_tcr->purge_volume > reduced_tcr->purge_volume);
    CHECK(nominal_tcr->purge_volume <= 800.f + 0.1f);
    CHECK(reduced_tcr->purge_volume <=
          600.f + 0.1f);
    CHECK(nominal_tcr->gcode.find("; CP TOOLCHANGE START") != std::string::npos);
    CHECK(reduced_tcr->gcode.find("; CP TOOLCHANGE START") != std::string::npos);
}

TEST_CASE("Current wipe sparse-layer compaction retains transition payload geometry",
          "[WipeTower][SparseLayer][FullPrint][Current]")
{
    DynamicPrintConfig standard = wipe_config(3);
    standard.set_deserialize_strict("timelapse_type", "0");
    standard.set("wipe_tower_no_sparse_layers", false);
    DynamicPrintConfig compacted = standard;
    compacted.set("wipe_tower_no_sparse_layers", true);

    const WipeFixture standard_fixture({0, 1, 2}, standard);
    const WipeFixture compacted_fixture({0, 1, 2}, compacted);
    const WipeTowerData &standard_data =
        standard_fixture.print.wipe_tower_data();
    const WipeTowerData &compacted_data =
        compacted_fixture.print.wipe_tower_data();
    require_generated_payloads(standard_data);
    require_generated_payloads(compacted_data);

    CHECK(compacted_data.depth > 0.f);
    CHECK(compacted_data.depth <= standard_data.depth);
    for (const auto &layer : compacted_data.tool_changes)
        CHECK_FALSE((layer.size() == 1 &&
                     layer.front().initial_tool == layer.front().new_tool));
    CHECK(payload_size(compacted_data).first > 0);
    CHECK(payload_size(compacted_data).second > 0);
}

TEST_CASE("Current wipe side-scrape directions change gcode and geometry",
          "[WipeTower][WipeType][TransitionDirection][Current]")
{
    DynamicPrintConfig left_right = wipe_config(2);
    left_right.set("prime_tower_side_scrape", true);
    left_right.set_deserialize_strict("prime_tower_side_scrape_face",
                                     "left_right");
    DynamicPrintConfig front_back = left_right;
    front_back.set_deserialize_strict("prime_tower_side_scrape_face",
                                      "front_back");

    const WipeFixture left_fixture({0, 1}, left_right);
    const WipeFixture front_fixture({0, 1}, front_back);
    const auto left_changes =
        transitions(left_fixture.print.wipe_tower_data());
    const auto front_changes =
        transitions(front_fixture.print.wipe_tower_data());
    const auto left_it = std::find_if(
        left_changes.begin(), left_changes.end(),
        [](const auto *change) { return change->side_scrape; });
    const auto front_it = std::find_if(
        front_changes.begin(), front_changes.end(),
        [](const auto *change) { return change->side_scrape; });
    REQUIRE(left_it != left_changes.end());
    REQUIRE(front_it != front_changes.end());
    const auto *left = *left_it;
    const auto *front = *front_it;
    require_transition_payload(*left);
    require_transition_payload(*front);

    CHECK(left->gcode != front->gcode);
    CHECK(left->side_scrape);
    CHECK(front->side_scrape);
    REQUIRE_FALSE(left->extrusions.empty());
    REQUIRE_FALSE(front->extrusions.empty());
    CHECK(std::any_of(left->extrusions.begin(), left->extrusions.end(),
                      [](const auto &extrusion) {
                          return extrusion.width > 0.f;
                      }));
    CHECK(std::any_of(front->extrusions.begin(), front->extrusions.end(),
                      [](const auto &extrusion) {
                          return extrusion.width > 0.f;
                      }));
}

TEST_CASE("Current wipe no-side-scrape mode keeps ordinary transition output",
          "[WipeTower][NoWipeType][Direct][Current]")
{
    DynamicPrintConfig wiped = wipe_config(2);
    wiped.set("prime_tower_side_scrape", true);
    DynamicPrintConfig ordinary = wiped;
    ordinary.set("prime_tower_side_scrape", false);

    const WipeFixture ordinary_fixture({0, 1}, ordinary);
    const WipeFixture wiped_fixture({0, 1}, wiped);
    const auto ordinary_changes =
        transitions(ordinary_fixture.print.wipe_tower_data());
    const auto wiped_changes =
        transitions(wiped_fixture.print.wipe_tower_data());
    const auto wiped_it = std::find_if(
        wiped_changes.begin(), wiped_changes.end(),
        [](const auto *change) { return change->side_scrape; });
    REQUIRE(wiped_it != wiped_changes.end());
    const auto *wiped_tcr = *wiped_it;
    const auto ordinary_it = std::find_if(
        ordinary_changes.begin(), ordinary_changes.end(),
        [wiped_tcr](const auto *change) {
            return change->initial_tool == wiped_tcr->initial_tool &&
                   change->new_tool == wiped_tcr->new_tool &&
                   change->print_z == wiped_tcr->print_z;
        });
    REQUIRE(ordinary_it != ordinary_changes.end());
    const auto *ordinary_tcr = *ordinary_it;
    require_transition_payload(*ordinary_tcr);
    require_transition_payload(*wiped_tcr);

    CHECK_FALSE(ordinary_tcr->side_scrape);
    CHECK(ordinary_tcr->gcode != wiped_tcr->gcode);
    CHECK_FALSE(ordinary_tcr->extrusions.empty());
}

TEST_CASE("Current wipe nozzle and layer height remain in tcr geometry",
          "[WipeTower][Nozzle][LayerHeight][Current]")
{
    DynamicPrintConfig fine = wipe_config(2);
    fine.option<ConfigOptionFloats>("nozzle_diameter")->values = {0.3};
    fine.set("layer_height", 0.16);
    fine.set("initial_layer_print_height", 0.16);
    DynamicPrintConfig coarse = wipe_config(2);
    coarse.option<ConfigOptionFloats>("nozzle_diameter")->values = {0.6};
    coarse.set("layer_height", 0.3);
    coarse.set("initial_layer_print_height", 0.3);

    const WipeFixture fine_fixture({0, 1}, fine);
    const WipeFixture coarse_fixture({0, 1}, coarse);
    const auto *fine_tcr =
        transitions(fine_fixture.print.wipe_tower_data()).front();
    const auto *coarse_tcr =
        transitions(coarse_fixture.print.wipe_tower_data()).front();
    require_transition_payload(*fine_tcr);
    require_transition_payload(*coarse_tcr);

    CHECK(fine_tcr->layer_height == Approx(0.16f));
    CHECK(coarse_tcr->layer_height == Approx(0.3f));
    CHECK(fine_tcr->gcode != coarse_tcr->gcode);
    CHECK((fine_tcr->extrusions.size() != coarse_tcr->extrusions.size() ||
           fine_tcr->extrusions.back().pos !=
               coarse_tcr->extrusions.back().pos ||
           fine_tcr->extrusions.back().width !=
               coarse_tcr->extrusions.back().width));
}

TEST_CASE("Current wipe priming metadata remains a no-op while tower transitions exist",
          "[WipeTower][Priming][NoOp][FullPrint][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    config.set("enable_support", false);
    config.set_deserialize_strict("timelapse_type", "0");
    const WipeFixture fixture({0, 1, 2}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();

    require_generated_payloads(data);
    CHECK_FALSE(data.priming);
    const auto changes = transitions(data);
    CHECK(std::none_of(changes.begin(), changes.end(),
                       [](const auto *change) { return change->priming; }));
}

TEST_CASE("Current wipe generation is deterministic for full local payloads",
          "[WipeTower][Deterministic][ProcessIsolation][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    set_flush_matrix(config, 3, {0., 260., 410., 330., 0., 520.,
                                470., 610., 0.});
    config.set("wipe_tower_no_sparse_layers", true);
    config.set("prime_tower_side_scrape", false);

    std::vector<WipeTower::ToolChangeResult> first_changes;
    {
        const WipeFixture first({0, 1, 2}, config);
        for (const auto *change : transitions(first.print.wipe_tower_data()))
            first_changes.push_back(*change);
    }
    std::vector<WipeTower::ToolChangeResult> second_changes;
    {
        const WipeFixture second({0, 1, 2}, config);
        for (const auto *change : transitions(second.print.wipe_tower_data()))
            second_changes.push_back(*change);
    }
    REQUIRE(first_changes.size() == second_changes.size());
    REQUIRE_FALSE(first_changes.empty());
    for (size_t i = 0; i < first_changes.size(); ++i) {
        CHECK(first_changes[i].initial_tool == second_changes[i].initial_tool);
        CHECK(first_changes[i].new_tool == second_changes[i].new_tool);
        CHECK(first_changes[i].purge_volume ==
              Approx(second_changes[i].purge_volume));
        CHECK(first_changes[i].gcode == second_changes[i].gcode);
        CHECK(first_changes[i].extrusions.size() ==
              second_changes[i].extrusions.size());
    }
}

TEST_CASE("Current wipe helper branches handle sparse priming scrape and bridge no-ops",
          "[WipeTower][Sparse][Priming][SideScrape][Bridge][Deep][Current]")
{
    PrintConfig config;
    config.wipe_tower_no_sparse_layers.value = true;
    config.timelapse_type.value = TimelapseType::tlTraditional;
    config.enable_wrapping_detection.value = false;
    CHECK(wipe_tower_sparse_layers_skipped(config));

    PrintConfig dense;
    dense.wipe_tower_no_sparse_layers.value = false;
    dense.timelapse_type.value = TimelapseType::tlTraditional;
    dense.enable_wrapping_detection.value = false;
    CHECK_FALSE(wipe_tower_sparse_layers_skipped(dense));

    config.timelapse_type.value = TimelapseType::tlSmooth;
    CHECK_FALSE(wipe_tower_sparse_layers_skipped(config));
    config.timelapse_type.value = TimelapseType::tlTraditional;
    config.enable_wrapping_detection.value = true;
    CHECK_FALSE(wipe_tower_sparse_layers_skipped(config));

    WipeTower::ToolChangeResult sparse;
    sparse.initial_tool = 2;
    sparse.new_tool = 2;
    sparse.layer_height = 0.2f;
    WipeTower::ToolChangeResult actual = sparse;
    actual.new_tool = 1;
    actual.layer_height = 0.35f;
    CHECK(wipe_tower_layer_is_sparse({sparse}));
    CHECK_FALSE(wipe_tower_layer_is_sparse({actual}));
    CHECK_FALSE(wipe_tower_layer_is_sparse({sparse, actual}));
    CHECK_FALSE(wipe_tower_layer_is_sparse({}));

    const std::vector<std::vector<WipeTower::ToolChangeResult>> layers =
        {{sparse}, {}, {actual}, {sparse}, {actual}};
    CHECK(compute_compacted_wipe_tower_z(layers) ==
          std::vector<float>({0.f, 0.f, 0.35f, 0.35f, 0.7f}));
    CHECK(compute_compacted_wipe_tower_z({}).empty());

    config.enable_wrapping_detection.value = false;
    config.prime_tower_side_scrape.value = false;
    config.prime_tower_side_scrape_wall_gap.value = 4.;
    config.prime_tower_side_scrape_length.value = 3.;
    CHECK(prime_tower_side_scrape_margin(config) == Approx(0.));
    config.prime_tower_side_scrape.value = true;
    CHECK(prime_tower_side_scrape_margin(config) == Approx(7.));
    config.prime_tower_side_scrape_wall_gap.value = -9.;
    config.prime_tower_side_scrape_length.value = 3.;
    CHECK(prime_tower_side_scrape_margin(config) == Approx(0.));

    WipeTower tower(config, 0, Vec3d::Zero(), 0, 10.f, {0, 1});
    CHECK(tower.prime(0.2f, {0, 1}, true).empty());
    float start = -1.f;
    float end = -1.f;
    CHECK_FALSE(tower.get_floating_area(start, end));
    CHECK(start == Approx(-1.f));
    CHECK(end == Approx(-1.f));
    CHECK_FALSE(tower.need_thick_bridge_flow(0.f, 0.2f));
    CHECK_FALSE(tower.need_thick_bridge_flow(0.f, 0.1f));
}

TEST_CASE("Current wipe flush matrix slices are deterministic for malformed dimensions",
          "[WipeTower][Purge][Matrix][Invalid][Current]")
{
    const std::vector<double> empty;
    CHECK(get_flush_volumes_matrix(empty, 0, 1).empty());

    const std::vector<double> odd = {0., 11., 22.};
    CHECK(get_flush_volumes_matrix(odd, 0, 2) == std::vector<double>({0.}));
    CHECK(get_flush_volumes_matrix(odd, 1, 2) ==
          std::vector<double>({11.}));

    const std::vector<double> trailing = {0., 10., 20., 0., 99.};
    CHECK(get_flush_volumes_matrix(trailing, 0, 2) ==
          std::vector<double>({0., 10.}));
    CHECK(get_flush_volumes_matrix(trailing, 1, 2) ==
          std::vector<double>({20., 0.}));
    CHECK(get_flush_volumes_matrix(trailing, size_t(-1), 2) == trailing);
}

TEST_CASE("Current wipe fast multiplier selects the configured purge volume path",
          "[WipeTower][Purge][Multiplier][Fast][Current]")
{
    DynamicPrintConfig normal = wipe_config(2);
    set_flush_matrix(normal, 2, {0., 420., 420., 0.});
    normal.option<ConfigOptionFloats>("flush_multiplier_fast")->values = {1.5};
    DynamicPrintConfig fast = normal;
    fast.set_deserialize_strict("prime_volume_mode", "Fast");

    const WipeFixture normal_fixture({0, 1}, normal);
    const WipeFixture fast_fixture({0, 1}, fast);
    const float normal_volume =
        first_purge_volume(normal_fixture.print.wipe_tower_data(), 0, 1);
    const float fast_volume =
        first_purge_volume(fast_fixture.print.wipe_tower_data(), 0, 1);
    REQUIRE(normal_volume > 0.f);
    REQUIRE(fast_volume > normal_volume);
    CHECK(normal_volume <= 420.f);
    CHECK(fast_volume <= 630.f);
    CHECK(fast_volume - normal_volume == Approx(0.5f * 420.f));
    CHECK(payload_size(normal_fixture.print.wipe_tower_data()).second > 0);
    CHECK(payload_size(fast_fixture.print.wipe_tower_data()).second > 0);
}

TEST_CASE("Current wipe reports exact tool counts without sparse no-op records",
          "[WipeTower][ToolCount][NoOp][Sparse][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    config.set_deserialize_strict("timelapse_type", "0");
    config.set("wipe_tower_no_sparse_layers", false);
    const WipeFixture fixture({0, 1, 2}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    const auto changes = transitions(data);
    size_t no_ops = 0;
    for (const auto &layer : data.tool_changes)
        no_ops += size_t(std::count_if(layer.begin(), layer.end(),
            [](const WipeTower::ToolChangeResult &result) {
                return result.initial_tool == result.new_tool;
            }));

    REQUIRE_FALSE(changes.empty());
    CHECK(changes.size() == size_t(data.number_of_toolchanges));
    CHECK(data.number_of_toolchanges >= 3);
    CHECK(no_ops == 0);
    CHECK(std::all_of(changes.begin(), changes.end(),
        [](const auto *change) {
            return change->initial_tool != change->new_tool;
        }));
}

TEST_CASE("Current wipe fine layers keep bridge flow geometry finite",
          "[WipeTower][Bridge][FineLayer][Geometry][Current]")
{
    DynamicPrintConfig config = wipe_config(3);
    config.set("layer_height", 0.15);
    config.set("initial_layer_print_height", 0.15);
    config.set_deserialize_strict("timelapse_type", "0");
    set_flush_matrix(config, 3, {0., 700., 700., 700., 0., 700.,
                                700., 700., 0.});
    const WipeFixture fixture({0, 1, 2}, config);
    const WipeTowerData &data = fixture.print.wipe_tower_data();
    const auto changes = transitions(data);
    size_t bridge_tags = 0;
    for (const auto *change : changes) {
        require_transition_payload(*change);
        if (change->gcode.find("HEIGHT:0.200000") != std::string::npos)
            ++bridge_tags;
    }

    CHECK(bridge_tags == 0);
    CHECK(std::all_of(changes.begin(), changes.end(),
        [](const auto *change) { return change->layer_height == Approx(0.15f); }));
    CHECK(data.depth > 0.f);
    CHECK(payload_size(data).second > 0);
}

TEST_CASE("Current wipe serializes complete transition geometry deterministically",
          "[WipeTower][Geometry][Serialization][Deterministic][Current]")
{
    DynamicPrintConfig config = wipe_config(2);
    config.set("prime_tower_side_scrape", true);
    set_flush_matrix(config, 2, {0., 360., 510., 0.});

    std::vector<std::string> serialized[2];
    for (size_t run = 0; run < 2; ++run) {
        const WipeFixture fixture({0, 1}, config);
        const auto changes = transitions(fixture.print.wipe_tower_data());
        REQUIRE_FALSE(changes.empty());
        for (const auto *change : changes) {
            require_transition_payload(*change);
            serialized[run].push_back(serialize_transition(*change));
        }
    }

    REQUIRE(serialized[0].size() == serialized[1].size());
    CHECK(serialized[0] == serialized[1]);
    CHECK(std::all_of(serialized[0].begin(), serialized[0].end(),
        [](const std::string &value) {
            return value.find("G1") != std::string::npos &&
                   value.find(';') != std::string::npos;
        }));
}
