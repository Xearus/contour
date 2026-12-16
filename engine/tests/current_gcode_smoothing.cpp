#include <catch2/catch.hpp>

#include <cmath>
#include <vector>

#include "libslic3r/GCode/Smoothing.hpp"

using namespace Slic3r;

namespace {

CoolingLine cooling_line(float feedrate, float length, bool marked,
                         bool external)
{
    unsigned int type = CoolingLine::TYPE_G1 | CoolingLine::TYPE_ADJUSTABLE;
    if (external)
        type |= CoolingLine::TYPE_EXTERNAL_PERIMETER;
    CoolingLine line(type, 0, 1);
    line.feedrate = feedrate;
    line.length = length;
    line.time = feedrate == 0.f ? 0.f : length / feedrate;
    line.outwall_smooth_mark = marked;
    line.object_id = 0;
    line.cooling_node_id = 42;
    return line;
}

} // namespace

TEST_CASE("Current G-code smoother handles sparse nodes and zero duration lines",
          "[GCode][Smoothing][Current]")
{
    SmoothCalculator smoother(1);
    std::vector<std::vector<PerExtruderAdjustments>> layers(4);
    const std::vector<float> feedrates{80.f, 100.f, 20.f, 90.f};

    for (size_t layer = 0; layer < feedrates.size(); ++layer) {
        std::vector<OutwallCollection> wall_collection;
        auto &extruder = layers[layer].emplace_back();
        extruder.lines.push_back(
            cooling_line(feedrates[layer], 20.f, true, true));
        extruder.lines.push_back(
            cooling_line(30.f, 0.f, true, false));
        extruder.lines.push_back(
            cooling_line(0.f, 20.f, true, true));
        extruder.lines.push_back(
            cooling_line(25.f, 25.f, false, true));
        smoother.build_node(wall_collection, {0}, layers[layer]);
        smoother.append_data(wall_collection);
    }

    smoother.smooth_layer_speed();
    const auto &collections = smoother.layers_wall_collection;
    REQUIRE(collections.size() == 4);
    REQUIRE(collections[1][0].cooling_nodes.count(42) == 1);
    REQUIRE(collections[1][0].cooling_nodes.count(0) == 0);
    REQUIRE(collections[1][0].cooling_nodes.at(42).filter_feedrate <= 100.f);
    REQUIRE(collections[2][0].cooling_nodes.at(42).filter_feedrate == 20.f);
    REQUIRE(collections[3][0].cooling_nodes.at(42).filter_feedrate < 90.f);

    const float elapsed =
        smoother.recaculate_layer_time(2, layers[2]);
    CoolingLine &smoothed = layers[2][0].lines[0];
    CoolingLine &zero_length = layers[2][0].lines[1];
    CoolingLine &zero_feedrate = layers[2][0].lines[2];
    CoolingLine &unmarked = layers[2][0].lines[3];
    REQUIRE(smoothed.feedrate == Approx(20.f));
    REQUIRE(smoothed.time == Approx(1.f));
    REQUIRE_FALSE(smoothed.slowdown);
    REQUIRE_FALSE(smoothed.type & CoolingLine::TYPE_ADJUSTABLE);
    REQUIRE(zero_length.time == 0.f);
    REQUIRE(zero_feedrate.time == 0.f);
    REQUIRE(unmarked.time == Approx(1.f));
    REQUIRE(elapsed == Approx(2.f));
    REQUIRE(std::isfinite(elapsed));

    const float slowed_elapsed =
        smoother.recaculate_layer_time(3, layers[3]);
    CoolingLine &slowed = layers[3][0].lines[0];
    REQUIRE(slowed.feedrate > 20.f);
    REQUIRE(slowed.feedrate < 90.f);
    REQUIRE(slowed.slowdown);
    REQUIRE(slowed.time == Approx(20.f / slowed.feedrate));
    REQUIRE(slowed_elapsed > 1.f);
}
