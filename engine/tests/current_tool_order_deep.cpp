#include <catch2/catch.hpp>

#include "libslic3r/GCode/ToolOrderUtils.hpp"
#include "libslic3r/GCode/ToolOrdering.hpp"
#include "libslic3r/GCode/WipeTower.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <vector>

using namespace Slic3r;

namespace {

int transition_cost(const std::vector<std::vector<float>> &matrix,
                    int initial, const std::vector<unsigned int> &order)
{
    int cost = 0;
    int previous = initial;
    for (unsigned int filament : order) {
        cost += int(matrix.at(size_t(previous)).at(filament));
        previous = int(filament);
    }
    return cost;
}

WipeTower::ToolChangeResult result_at(float height, float z, bool change,
                                      int old_tool, int new_tool)
{
    WipeTower::ToolChangeResult result;
    result.layer_height = height;
    result.print_z = z;
    result.is_tool_change = change;
    result.initial_tool = old_tool;
    result.new_tool = new_tool;
    return result;
}

} // namespace

TEST_CASE("Deep tool order minimization carries nozzle state across layers",
          "[ToolOrdering][Minimization][Deep]")
{
    const FlushMatrix flush = {
        { 0.f, 90.f, 10.f },
        { 10.f,  0.f, 20.f },
        { 30.f, 80.f,  0.f }
    };
    std::vector<std::vector<unsigned int>> layers = {
        { 0, 1, 2 },
        { 0, 2 },
        { 1, 2 }
    };
    std::vector<std::vector<unsigned int>> sequences;

    const int cost = reorder_filaments_for_minimum_flush_volume(
        {0, 1, 2}, {0, 0, 0}, layers, {flush}, std::nullopt, &sequences,
        {{0, 1}});

    REQUIRE(sequences.size() == layers.size());
    int recalculated = 0;
    int previous = 1;
    for (size_t layer = 0; layer < layers.size(); ++layer) {
        REQUIRE(std::is_permutation(sequences[layer].begin(),
                                     sequences[layer].end(),
                                     layers[layer].begin()));
        recalculated += transition_cost(flush, previous, sequences[layer]);
        if (!sequences[layer].empty())
            previous = int(sequences[layer].back());
    }
    CHECK(cost == recalculated);
    CHECK(sequences.front() == std::vector<unsigned int>({1, 0, 2}));
    CHECK(cost <= 150);
}

TEST_CASE("Deep flow limits keep unmatched and invalid extruder mappings inert",
          "[ToolOrdering][Flow][InvalidExtruder][Deep]")
{
    const FlushMatrix matrix = {
        {0.f, 100.f, 1.f},
        {5.f, 0.f, 2.f},
        {3.f, 4.f, 0.f}
    };

    GeneralMinCostSolver assignment(matrix, {0, 1, 2}, {0, 1});
    const std::vector<int> matching = assignment.solve();
    REQUIRE(matching.size() == 3);
    CHECK(std::count(matching.begin(), matching.end(), -1) == 1);
    CHECK(std::count(matching.begin(), matching.end(), 0) <= 1);
    CHECK(std::count(matching.begin(), matching.end(), 1) <= 1);

    std::vector<std::vector<unsigned int>> sequences;
    const int ignored = reorder_filaments_for_minimum_flush_volume(
        {0, 1, 2}, {-1, 7, 4}, {{0, 1, 2}}, {matrix}, std::nullopt,
        &sequences);
    CHECK(ignored == 0);
    REQUIRE(sequences.size() == 1);
    CHECK(sequences.front().empty());

    MaxFlowSolver constrained(
        {10, 11}, {20, 21},
        {{0, {1}}, {1, {0}}});
    CHECK(constrained.solve() == std::vector<int>({21, 20}));
}

TEST_CASE("Deep layer tools retain stable transitions around sparse layers",
          "[ToolOrdering][LayerTransitions][Deep]")
{
    ToolOrdering ordering;
    ordering.layer_tools().emplace_back(0.2);
    ordering.layer_tools().emplace_back(0.4);
    ordering.layer_tools().emplace_back(0.8);
    ordering.layer_tools()[0].extruders = {2, 0, 1};
    ordering.layer_tools()[1].extruders = {};
    ordering.layer_tools()[2].extruders = {0, 1};

    CHECK(ordering.tools_for_layer(0.39).print_z == Approx(0.4));
    CHECK(ordering.tools_for_layer(0.59).print_z == Approx(0.8));
    CHECK(ordering.tools_for_layer(0.61).print_z == Approx(0.8));
    CHECK(ordering.layer_tools()[0].is_extruder_order(2, 1));
    CHECK_FALSE(ordering.layer_tools()[0].is_extruder_order(1, 2));
    CHECK_FALSE(ordering.layer_tools()[1].is_extruder_order(0, 1));
    CHECK(ordering.layer_tools()[2].has_extruder(0));
    CHECK_FALSE(ordering.layer_tools()[2].has_extruder(2));
    CHECK(ordering.front().print_z == Approx(0.2));
    CHECK(ordering.back().print_z == Approx(0.8));
}

TEST_CASE("Deep wipe sparse and dense plans compact only no-op layers",
          "[WipeTower][Sparse][Dense][NoOp][Deep]")
{
    PrintConfig config;
    config.wipe_tower_no_sparse_layers.value = true;
    config.timelapse_type.value = TimelapseType::tlTraditional;
    config.enable_wrapping_detection.value = false;
    CHECK(wipe_tower_sparse_layers_skipped(config));

    PrintConfig disabled;
    disabled.wipe_tower_no_sparse_layers.value = false;
    disabled.timelapse_type.value = TimelapseType::tlTraditional;
    disabled.enable_wrapping_detection.value = false;
    CHECK_FALSE(wipe_tower_sparse_layers_skipped(disabled));

    const auto sparse = result_at(0.2f, 0.2f, false, 0, 0);
    const auto dense_one = result_at(0.2f, 0.4f, true, 0, 1);
    const auto dense_two = result_at(0.2f, 0.6f, true, 1, 0);
    REQUIRE(wipe_tower_layer_is_sparse({sparse}));
    REQUIRE_FALSE(wipe_tower_layer_is_sparse({dense_one}));
    REQUIRE_FALSE(wipe_tower_layer_is_sparse({sparse, dense_one}));

    const std::vector<std::vector<WipeTower::ToolChangeResult>> layers = {
        {sparse}, {}, {dense_one}, {sparse}, {dense_two}
    };
    const std::vector<float> compacted = compute_compacted_wipe_tower_z(layers);
    REQUIRE(compacted.size() == layers.size());
    CHECK(compacted == std::vector<float>({0.f, 0.f, 0.2f, 0.2f, 0.4f}));
}

