#include <catch2/catch.hpp>

#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/PrintConfig.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

using namespace Slic3r;

namespace {

class ProcessorHarness
{
public:
    explicit ProcessorHarness(unsigned int filaments = 1)
    {
        FullPrintConfig config = FullPrintConfig::defaults();
        config.filament_diameter.values.assign(filaments, 1.75);
        config.gcode_flavor.value = gcfMarlinFirmware;
        processor.apply_config(config);
    }

    const GCodeProcessorResult &process(const std::string &gcode)
    {
        processor.initialize("current_gcode_processor.gcode");
        processor.process_buffer(gcode);
        processor.finalize(false);
        return processor.get_result();
    }

    GCodeProcessor processor;
};

const GCodeProcessorResult::MoveVertex &last_move(const GCodeProcessorResult &result)
{
    REQUIRE_FALSE(result.moves.empty());
    return result.moves.back();
}

void require_finite(const GCodeProcessorResult &result)
{
    for (const auto &move : result.moves) {
        CHECK(std::isfinite(move.delta_extruder));
        CHECK(std::isfinite(move.feedrate));
        CHECK(std::isfinite(move.width));
        CHECK(std::isfinite(move.height));
        CHECK(std::isfinite(move.mm3_per_mm));
        CHECK(std::isfinite(move.layer_duration));
        CHECK(std::isfinite(move.position.x()));
        CHECK(std::isfinite(move.position.y()));
        CHECK(std::isfinite(move.position.z()));
        CHECK(std::isfinite(move.time[0]));
        CHECK(std::isfinite(move.time[1]));
        CHECK(move.time[0] >= 0.0f);
        CHECK(move.time[1] >= 0.0f);
    }

    const auto &normal = result.print_statistics.modes[
        static_cast<size_t>(PrintEstimatedStatistics::ETimeMode::Normal)];
    CHECK(std::isfinite(normal.time));
    CHECK(std::isfinite(normal.prepare_time));
    CHECK(normal.time >= 0.0f);
    CHECK(normal.prepare_time >= 0.0f);
    for (float layer_time : normal.layers_times)
        CHECK(std::isfinite(layer_time));
    for (const auto &[unused_extruder, volume] :
         result.print_statistics.total_volumes_per_extruder) {
        (void) unused_extruder;
        CHECK(std::isfinite(volume));
        CHECK(volume >= 0.0);
    }
}

} // namespace

TEST_CASE("Processor retains absolute XYZ and extrusion coordinates",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G90\n"
        "M82\n"
        "G1 X10 Y20 Z0.2 F1200\n"
        "G1 X20 E2 F600\n"
        "G1 E3 F300\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].type == EMoveType::Travel);
    CHECK(result.moves[1].position.isApprox(Vec3f(10.0f, 20.0f, 0.2f)));
    CHECK(result.moves[2].type == EMoveType::Extrude);
    CHECK(result.moves[2].position.isApprox(Vec3f(20.0f, 20.0f, 0.2f)));
    CHECK(result.moves[2].delta_extruder == Approx(2.0f));
    CHECK(result.moves[3].type == EMoveType::Unretract);
    CHECK(result.moves[3].delta_extruder == Approx(1.0f));
    CHECK(last_move(result).feedrate == Approx(5.0f));
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor independently applies relative XYZ and E",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G91\n"
        "M83\n"
        "G1 X1 Y2 Z0.3 F600\n"
        "G1 X2 E0.5 F300\n"
        "G1 X-1 Z0.1 E-0.2 F300\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].position.isApprox(Vec3f(1.0f, 2.0f, 0.3f)));
    CHECK(result.moves[2].position.isApprox(Vec3f(3.0f, 2.0f, 0.3f)));
    CHECK(result.moves[2].type == EMoveType::Extrude);
    CHECK(result.moves[2].delta_extruder == Approx(0.5f));
    CHECK(result.moves[3].position.isApprox(Vec3f(2.0f, 2.0f, 0.4f)));
    CHECK(result.moves[3].type == EMoveType::Travel);
    CHECK(result.moves[3].delta_extruder == Approx(-0.2f));
    require_finite(result);
}

TEST_CASE("Processor G92 changes subsequent absolute coordinate origins",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G90\n"
        "M82\n"
        "G1 X10 Y5 Z1 E4 F1200\n"
        "G92 X0 Y0 Z0 E0\n"
        "G1 X2 Y3 Z0.5 E1 F600\n"
        "G92 E10\n"
        "G1 E11 F300\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].position.isApprox(Vec3f(10.0f, 5.0f, 1.0f)));
    CHECK(result.moves[2].position.isApprox(Vec3f(12.0f, 8.0f, 1.5f)));
    CHECK(result.moves[2].delta_extruder == Approx(1.0f));
    CHECK(result.moves[3].type == EMoveType::Unretract);
    CHECK(result.moves[3].delta_extruder == Approx(1.0f));
    require_finite(result);
}

TEST_CASE("Processor converts inch coordinates and extrusion to millimeters",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G20\n"
        "G90\n"
        "M82\n"
        "G1 X1 Y0.5 E1 F60\n"
        "G21\n"
        "G1 X30 E26 F60\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].position.isApprox(Vec3f(25.4f, 12.7f, 0.2f)));
    CHECK(result.moves[1].delta_extruder == Approx(25.4f));
    CHECK(result.moves[2].position.isApprox(Vec3f(30.0f, 12.7f, 0.2f)));
    CHECK(result.moves[2].delta_extruder == Approx(0.6f));
    CHECK(result.moves[2].feedrate == Approx(1.0f));
    require_finite(result);
}

TEST_CASE("Processor records clockwise and counterclockwise arcs",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G90\n"
        "M83\n"
        "G1 Z0.2 F1200\n"
        "G3 X10 Y10 I0 J10 E1 F600\n"
        "G2 X0 Y0 I0 J-10 F600\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].type == EMoveType::Travel);
    const auto &ccw = result.moves[2];
    CHECK(ccw.type == EMoveType::Extrude);
    CHECK(ccw.move_path_type == EMovePathType::Arc_move_ccw);
    CHECK(ccw.arc_center_position.isApprox(Vec3f(0.0f, 10.0f, 0.2f)));
    CHECK(ccw.position.isApprox(Vec3f(10.0f, 10.0f, 0.2f)));
    CHECK(ccw.delta_extruder == Approx(1.0f));
    CHECK_FALSE(ccw.interpolation_points.empty());
    const auto &cw = result.moves[3];
    CHECK(cw.type == EMoveType::Travel);
    CHECK(cw.move_path_type == EMovePathType::Arc_move_cw);
    CHECK(cw.position.isApprox(Vec3f(0.0f, 0.0f, 0.2f)));
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor associates motion with a selected filament",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness(2);
    const auto &result = harness.process(
        "T0\n"
        "M83\n"
        "G1 X5 E1 F600\n"
        "T1\n"
        "G1 X10 E0.5 F600\n");

    REQUIRE(result.moves.size() == 5);
    CHECK(result.moves[1].type == EMoveType::Tool_change);
    CHECK(result.moves[1].extruder_id == 0);
    CHECK(result.moves[2].type == EMoveType::Extrude);
    CHECK(result.moves[2].extruder_id == 0);
    CHECK(result.moves[3].type == EMoveType::Tool_change);
    CHECK(result.moves[3].extruder_id == 1);
    CHECK(result.moves[4].extruder_id == 1);
    CHECK(result.moves[4].delta_extruder == Approx(0.5f));
    CHECK(result.print_statistics.total_filament_changes == 1);
    require_finite(result);
}

TEST_CASE("Processor layer markers produce ordered layer and extrusion aggregates",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    harness.processor.detect_layer_based_on_tag(true);
    const auto &result = harness.process(
        "M83\n"
        "; CHANGE_LAYER\n"
        "G1 X10 Z0.2 E1 F600\n"
        "; CHANGE_LAYER\n"
        "G1 X20 Z0.4 E2 F600\n");

    REQUIRE(result.moves.size() == 3);
    REQUIRE(result.spiral_vase_layers.size() == 2);
    CHECK(result.spiral_vase_layers[0].first == Approx(0.2f));
    CHECK(result.spiral_vase_layers[1].first == Approx(0.4f));
    CHECK(result.moves[1].layer_duration > 0.0f);
    CHECK(result.moves[2].layer_duration > 0.0f);
    const auto &normal = result.print_statistics.modes[0];
    REQUIRE(normal.layers_times.size() == 2);
    CHECK(std::all_of(normal.layers_times.begin(), normal.layers_times.end(),
                      [](float time) { return time > 0.0f; }));
    CHECK(result.print_statistics.model_volumes_per_extruder.count(0) == 1);
    const double expected_volume =
        M_PI * std::pow(1.75 / 2.0, 2.0) * 3.0;
    CHECK(result.print_statistics.model_volumes_per_extruder.at(0) ==
          Approx(expected_volume));
    CHECK(normal.moves_times.size() > 0);
    require_finite(result);
}

TEST_CASE("Processor ignores malformed axes arcs and unknown commands",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G90\n"
        "M83\n"
        "G999 X500 F600\n"
        "G1 Xoops Y E NaN Fbad\n"
        "G2 X40 Y40 F600\n"
        "T9\n"
        "G1 X8 Y9 F600\n");

    REQUIRE(result.moves.size() == 2);
    CHECK(result.moves[1].type == EMoveType::Travel);
    CHECK(result.moves[1].position.isApprox(Vec3f(8.0f, 9.0f, 0.0f)));
    CHECK(result.moves[1].delta_extruder == Approx(0.0f));
    CHECK(result.print_statistics.total_filament_changes == 0);
    CHECK(result.print_statistics.total_volumes_per_extruder.empty());
    require_finite(result);
}
