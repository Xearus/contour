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
    explicit ProcessorHarness(unsigned int filaments = 1,
                              GCodeFlavor flavor = gcfMarlinFirmware)
    {
        FullPrintConfig config = FullPrintConfig::defaults();
        config.filament_diameter.values.assign(filaments, 1.75);
        config.gcode_flavor.value = flavor;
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

TEST_CASE("Processor switches global and extrusion positioning independently",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G91\n"
        "M82\n"
        "G1 X2 Y3 E1 F600\n"
        "G90\n"
        "M83\n"
        "G1 X10 Y4 E0.5 F300\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].position.isApprox(Vec3f(2.0f, 3.0f, 0.2f)));
    CHECK(result.moves[1].delta_extruder == Approx(1.0f));
    CHECK(result.moves[2].position.isApprox(Vec3f(10.0f, 4.0f, 0.2f)));
    CHECK(result.moves[2].delta_extruder == Approx(0.5f));
    CHECK(result.moves[2].type == EMoveType::Extrude);
    CHECK(result.moves[2].feedrate == Approx(5.0f));
    CHECK(result.print_statistics.model_volumes_per_extruder.count(0) == 1);
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor converts relative inch motion extrusion and feedrate",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G20\n"
        "G91\n"
        "M83\n"
        "G1 X1 Y0.5 E0.1 F60\n"
        "G21\n"
        "G1 X1 Y-2 E1 F120\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].position.isApprox(Vec3f(25.4f, 12.7f, 0.2f)));
    CHECK(result.moves[1].delta_extruder == Approx(2.54f));
    CHECK(result.moves[1].feedrate == Approx(1.0f));
    CHECK(result.moves[2].position.isApprox(Vec3f(26.4f, 10.7f, 0.2f)));
    CHECK(result.moves[2].delta_extruder == Approx(1.0f));
    CHECK(result.moves[2].feedrate == Approx(2.0f));
    CHECK(result.print_statistics.total_volumes_per_extruder.at(0) ==
          Approx(result.print_statistics.model_volumes_per_extruder.at(0)));
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor handles relative full circle and helical arcs",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "M83\n"
        "G1 X5 Z0.2 F600\n"
        "G3 X5 Y0 I-5 J0 P1 F600\n"
        "G91\n"
        "G2 X10 Z1 I5 J0 E0.75 F300\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].position.isApprox(Vec3f(5.0f, 0.0f, 0.2f)));
    CHECK(result.moves[2].type == EMoveType::Travel);
    CHECK(result.moves[2].move_path_type == EMovePathType::Arc_move_ccw);
    CHECK(result.moves[2].position.isApprox(Vec3f(5.0f, 0.0f, 0.2f)));
    CHECK_FALSE(result.moves[2].interpolation_points.empty());
    CHECK(result.moves[3].type == EMoveType::Extrude);
    CHECK(result.moves[3].move_path_type == EMovePathType::Arc_move_cw);
    CHECK(result.moves[3].position.isApprox(Vec3f(15.0f, 0.0f, 1.2f)));
    CHECK(result.moves[3].delta_extruder == Approx(0.75f));
    CHECK(result.print_statistics.modes[0].time > result.moves[2].time[0]);
    require_finite(result);
}

TEST_CASE("Processor homes selected axes and preserves unspecified axes",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "M83\n"
        "G1 X10 Y20 Z5 F600\n"
        "G28 X Z\n"
        "G0 Y15 F1200\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].position.isApprox(Vec3f(10.0f, 20.0f, 5.0f)));
    CHECK(result.moves[2].type == EMoveType::Travel);
    CHECK(result.moves[2].position.isApprox(Vec3f(0.0f, 20.0f, 0.0f)));
    CHECK(result.moves[3].position.isApprox(Vec3f(0.0f, 15.0f, 0.0f)));
    CHECK(result.moves[3].feedrate == Approx(20.0f));
    CHECK(result.moves[3].delta_extruder == Approx(0.0f));
    CHECK(result.print_statistics.model_volumes_per_extruder.empty());
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor records firmware and explicit retract markers",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G1 X5 Z0.2 F600\n"
        "G10\n"
        "G11\n"
        "G22\n"
        "G23\n");

    REQUIRE(result.moves.size() == 6);
    CHECK(result.moves[2].type == EMoveType::Retract);
    CHECK(result.moves[3].type == EMoveType::Unretract);
    CHECK(result.moves[4].type == EMoveType::Retract);
    CHECK(result.moves[5].type == EMoveType::Unretract);
    for (size_t index = 2; index < result.moves.size(); ++index) {
        CHECK(result.moves[index].position.isApprox(Vec3f(5.0f, 0.0f, 0.2f)));
        CHECK(result.moves[index].delta_extruder == Approx(0.0f));
    }
    CHECK(result.moves[5].time[0] >= result.moves[1].time[0]);
    CHECK(result.print_statistics.total_volumes_per_extruder.empty());
    require_finite(result);
}

TEST_CASE("Processor ignores duplicate and reserved tools but accepts M1020",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness(2);
    const auto &result = harness.process(
        "T1\n"
        "T1\n"
        "Tx\n"
        "T255\n"
        "T9\n"
        "M1020 S0\n"
        "G1 X4 E1 F600\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].type == EMoveType::Tool_change);
    CHECK(result.moves[1].extruder_id == 1);
    CHECK(result.moves[2].type == EMoveType::Tool_change);
    CHECK(result.moves[2].extruder_id == 0);
    CHECK(result.moves[3].extruder_id == 0);
    CHECK(result.moves[3].delta_extruder == Approx(1.0f));
    require_finite(result);
}

TEST_CASE("Processor snapshots part auxiliary fan and filament temperatures",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness(2);
    const auto &result = harness.process(
        "M104 S210\n"
        "M106 S128\n"
        "M106 P2 S64\n"
        "G1 X5 F600\n"
        "M107\n"
        "M107 P2\n"
        "M104 I1 S225\n"
        "T1\n"
        "M109 S225\n"
        "M106 P10\n"
        "G1 X10 F600\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].type == EMoveType::Travel);
    CHECK(result.moves[1].fan_speed == Approx(100.0f * 128.0f / 255.0f));
    CHECK(result.moves[1].additional_fan_speed == Approx(100.0f * 64.0f / 255.0f));
    CHECK(result.moves[1].temperature == Approx(210.0f));
    CHECK(result.moves[2].type == EMoveType::Tool_change);
    CHECK(result.moves[2].extruder_id == 1);
    CHECK(result.moves[2].fan_speed == Approx(0.0f));
    CHECK(result.moves[2].additional_fan_speed == Approx(0.0f));
    CHECK(result.moves[2].temperature == Approx(225.0f));
    CHECK(result.moves[3].extruder_id == 1);
    CHECK(result.moves[3].fan_speed == Approx(0.0f));
    CHECK(result.moves[3].additional_fan_speed == Approx(100.0f));
    CHECK(result.moves[3].temperature == Approx(225.0f));
    require_finite(result);
}

TEST_CASE("Processor applies reserved role width and height layer tags",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    harness.processor.detect_layer_based_on_tag(true);
    const auto &result = harness.process(
        "M83\n"
        "; CHANGE_LAYER\n"
        "; FEATURE: Inner wall\n"
        "; LAYER_HEIGHT: 0.3\n"
        "; LINE_WIDTH: 0.55\n"
        "G1 X10 Z0.3 E1 F600\n"
        "G1 X20 Z0.3 E1 F600\n");

    REQUIRE(result.moves.size() == 3);
    REQUIRE(result.spiral_vase_layers.size() == 1);
    CHECK(result.spiral_vase_layers[0].first == Approx(0.3f));
    CHECK(result.moves[1].type == EMoveType::Extrude);
    CHECK(result.moves[1].extrusion_role == erPerimeter);
    CHECK(result.moves[1].height == Approx(0.3f));
    CHECK(result.moves[1].width == Approx(0.55f));
    CHECK(result.moves[1].layer_duration > 0.0f);
    CHECK(result.moves[2].layer_duration > 0.0f);
    REQUIRE(result.print_statistics.modes[0].layers_times.size() == 1);
    CHECK(result.print_statistics.modes[0].layers_times[0] > 0.0f);
    CHECK(result.print_statistics.model_volumes_per_extruder.at(0) > 0.0);
    require_finite(result);
}

TEST_CASE("Processor tracks wipe ranges separately from extrusion volume",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "M83\n"
        "; WIPE_START\n"
        "G1 X5 E1 F600\n"
        "; WIPE_END\n"
        "G1 X10 E0 F600\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].type == EMoveType::Wipe);
    CHECK(result.moves[1].delta_extruder == Approx(1.0f));
    CHECK(result.moves[1].width == Approx(0.05f));
    CHECK(result.moves[1].height == Approx(0.05f));
    CHECK(result.moves[2].type == EMoveType::Travel);
    CHECK(result.moves[2].delta_extruder == Approx(0.0f));
    CHECK(result.print_statistics.model_volumes_per_extruder.empty());
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor records color pause and custom marker moves",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G1 X5 Z0.2 F600\n"
        "; COLOR_CHANGE,T0,#123456\n"
        "; PAUSE_PRINTING\n"
        "; CUSTOM_GCODE\n"
        "G1 X10 F600\n");

    REQUIRE(result.moves.size() == 6);
    CHECK(result.moves[1].type == EMoveType::Travel);
    CHECK(result.moves[2].type == EMoveType::Color_change);
    CHECK(result.moves[2].cp_color_id != 0);
    CHECK(result.moves[3].type == EMoveType::Pause_Print);
    CHECK(result.moves[4].type == EMoveType::Custom_GCode);
    CHECK(result.moves[4].position.isApprox(result.moves[3].position));
    CHECK(result.moves[5].type == EMoveType::Travel);
    CHECK(result.moves[5].position.isApprox(Vec3f(10.0f, 0.0f, 0.2f)));
    REQUIRE(result.custom_gcode_per_print_z.size() == 3);
    CHECK(result.custom_gcode_per_print_z[0].type == CustomGCode::ColorChange);
    CHECK(result.custom_gcode_per_print_z[1].type == CustomGCode::PausePrint);
    CHECK(result.custom_gcode_per_print_z[2].type == CustomGCode::Custom);
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor keeps custom marker move and item indices aligned",
          "[GCodeProcessor][CustomGCode][Indices][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "M83\n"
        "G1 X1 Z0.2 E1 F600\n"
        "; COLOR_CHANGE,T0,#123456\n"
        "; CUSTOM_GCODE\n"
        "G1 X2 Z0.4 E1 F600\n"
        "; PAUSE_PRINTING\n"
        "G1 X3 Z0.6 E1 F600\n");

    REQUIRE(result.moves.size() == 7);
    REQUIRE(result.custom_gcode_per_print_z.size() == 3);

    CHECK(result.moves[2].type == EMoveType::Color_change);
    CHECK(result.moves[2].position.z() == Approx(0.2f));
    CHECK(result.custom_gcode_per_print_z[0].type == CustomGCode::ColorChange);
    CHECK(result.custom_gcode_per_print_z[0].print_z == Approx(0.2));

    CHECK(result.moves[3].type == EMoveType::Custom_GCode);
    CHECK(result.moves[3].position.z() == Approx(0.2f));
    CHECK(result.custom_gcode_per_print_z[1].type == CustomGCode::Custom);
    CHECK(result.custom_gcode_per_print_z[1].print_z == Approx(0.2));

    CHECK(result.moves[5].type == EMoveType::Pause_Print);
    CHECK(result.moves[5].position.z() == Approx(0.4f));
    CHECK(result.custom_gcode_per_print_z[2].type == CustomGCode::PausePrint);
    CHECK(result.custom_gcode_per_print_z[2].print_z == Approx(0.4));
    CHECK(result.moves.back().type == EMoveType::Extrude);
    CHECK(result.moves.back().position.z() == Approx(0.6f));
    require_finite(result);
}

TEST_CASE("Processor dwell and pause commands contribute deterministic time",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "; CHANGE_LAYER\n"
        "G1 X60 F600\n"
        "G4 S2\n"
        "M400 P1500 U1\n"
        "G1 X120 F600\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].time[0] > 0.0f);
    CHECK(result.moves[2].time[0] > result.moves[1].time[0]);
    CHECK(result.print_statistics.modes[0].time >= 3.5f);
    REQUIRE(result.pause_printing.size() == 1);
    CHECK(result.pause_printing[0].layer_id == 1);
    CHECK(result.pause_printing[0].remaining_time >= 0);
    REQUIRE(result.print_statistics.modes[0].layers_times.size() >= 1);
    CHECK(result.moves[1].layer_duration > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor treats unsupported display and progress commands as noops",
          "[GCodeProcessor][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "M117 Printing contour\n"
        "M73 P50 R10\n"
        "G1 X10 F600\n"
        "G1 X20 F600\n"
        "M73 P100 R0\n"
        "M117 Done\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].type == EMoveType::Travel);
    CHECK(result.moves[1].position.isApprox(Vec3f(10.0f, 0.0f, 0.0f)));
    CHECK(result.moves[1].delta_extruder == Approx(0.0f));
    CHECK(result.moves[1].feedrate == Approx(10.0f));
    CHECK(result.moves[2].position.isApprox(Vec3f(20.0f, 0.0f, 0.0f)));
    CHECK(result.print_statistics.total_filament_changes == 0);
    CHECK(result.print_statistics.total_volumes_per_extruder.empty());
    CHECK(result.print_statistics.modes[0].time > 0.0f);
    require_finite(result);
}

TEST_CASE("Processor keeps relative arc centers anchored to the start point",
          "[GCodeProcessor][Arc][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G90\n"
        "M83\n"
        "G1 X4 Y6 Z0.2 F600\n"
        "G91\n"
        "G3 X-4 Y4 I-4 J0 E0.5 F300\n"
        "G2 X4 Y-4 I4 J0 E0.25 F300\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[2].move_path_type == EMovePathType::Arc_move_ccw);
    CHECK(result.moves[2].position.isApprox(Vec3f(0.0f, 10.0f, 0.2f)));
    CHECK(result.moves[2].arc_center_position.isApprox(Vec3f(0.0f, 6.0f, 0.2f)));
    CHECK(result.moves[2].delta_extruder == Approx(0.5f));
    CHECK(result.moves[3].move_path_type == EMovePathType::Arc_move_cw);
    CHECK(result.moves[3].position.isApprox(Vec3f(4.0f, 6.0f, 0.2f)));
    CHECK(result.moves[3].arc_center_position.isApprox(Vec3f(4.0f, 10.0f, 0.2f)));
    CHECK(result.moves[3].delta_extruder == Approx(0.25f));
    CHECK_FALSE(result.moves[2].interpolation_points.empty());
    CHECK_FALSE(result.moves[3].interpolation_points.empty());
    require_finite(result);
}

TEST_CASE("Processor rejects invalid arc forms without disturbing later motion",
          "[GCodeProcessor][Malformed][Arc][Current]")
{
    ProcessorHarness harness;
    const auto &result = harness.process(
        "G1 X5 Y5 Z0.2 F600\n"
        "G3 X20 Y20 F600\n"
        "G2 X5 Y5 P2 I5 J0 F600\n"
        "G3 X7 Y8 I0 J0 F600\n"
        "G1 X9 Y10 F600\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].position.isApprox(Vec3f(5.0f, 5.0f, 0.2f)));
    CHECK(result.moves[2].position.isApprox(Vec3f(9.0f, 10.0f, 0.2f)));
    CHECK(result.moves[2].move_path_type != EMovePathType::Arc_move_cw);
    CHECK(result.moves[2].move_path_type != EMovePathType::Arc_move_ccw);
    CHECK(result.moves[2].delta_extruder == Approx(0.0f));
    require_finite(result);
}

TEST_CASE("Processor handles firmware-specific tool selection M codes",
          "[GCodeProcessor][MCode][Tool][Current]")
{
    ProcessorHarness sailfish(2, gcfSailfish);
    const auto &sailfish_result =
        sailfish.process("M108 T1\nM108\nG1 X1 F600\n");
    REQUIRE(sailfish_result.moves.size() == 3);
    CHECK(sailfish_result.moves[1].type == EMoveType::Tool_change);
    CHECK(sailfish_result.moves[1].extruder_id == 1);
    CHECK(sailfish_result.moves[2].extruder_id == 1);

    ProcessorHarness makerware(2, gcfMakerWare);
    const auto &makerware_result =
        makerware.process("M135 T1\nM135 Tbad\nG1 X2 F600\n");
    REQUIRE(makerware_result.moves.size() == 3);
    CHECK(makerware_result.moves[1].type == EMoveType::Tool_change);
    CHECK(makerware_result.moves[1].extruder_id == 1);
    CHECK(makerware_result.moves[2].position.isApprox(Vec3f(2.0f, 0.0f, 0.0f)));
    require_finite(sailfish_result);
    require_finite(makerware_result);
}

TEST_CASE("Processor snapshots virtual temperature and malformed fan state",
          "[GCodeProcessor][MCode][State][Current]")
{
    ProcessorHarness harness(2);
    const auto &result = harness.process(
        "M106 S255\n"
        "M106 P2 S153\n"
        "M106 P9 Sbad\n"
        "VM104 I1 S235\n"
        "VM109 S205\n"
        "G1 X4 F600\n"
        "T1\n"
        "G1 X8 F600\n"
        "M107 P9\n");

    REQUIRE(result.moves.size() == 4);
    CHECK(result.moves[1].fan_speed == Approx(100.0f));
    CHECK(result.moves[1].additional_fan_speed == Approx(60.0f));
    CHECK(result.moves[1].temperature == Approx(205.0f));
    CHECK(result.moves[2].type == EMoveType::Tool_change);
    CHECK(result.moves[2].temperature == Approx(235.0f));
    CHECK(result.moves[3].temperature == Approx(235.0f));
    CHECK(result.moves[3].fan_speed == Approx(100.0f));
    CHECK(result.moves[3].additional_fan_speed == Approx(60.0f));
    require_finite(result);
}

TEST_CASE("Processor applies only numeric recognized line comment tags",
          "[GCodeProcessor][Comments][Current]")
{
    ProcessorHarness harness;
    harness.processor.detect_layer_based_on_tag(true);
    const auto &result = harness.process(
        "; not a producer tag\n"
        "M83\n"
        "; LAYER_HEIGHT:bad\n"
        "; LINE_WIDTH:nan\n"
        "; CHANGE_LAYER trailing text\n"
        "; FEATURE: unknown\n"
        "G1 X5 Z0.2 E1 F600 ; FEATURE: ignored inline\n"
        "; CHANGE_LAYER\n"
        "; LAYER_HEIGHT: 0.25\n"
        "; LINE_WIDTH: 0.4\n"
        "G1 X10 Z0.25 E1 F600\n");

    REQUIRE(result.moves.size() == 3);
    REQUIRE(result.spiral_vase_layers.size() == 1);
    CHECK(result.spiral_vase_layers[0].first == Approx(0.25f));
    CHECK(result.moves[1].extrusion_role == erNone);
    CHECK(result.moves[1].width != Approx(0.4f));
    CHECK(result.moves[2].extrusion_role == erNone);
    CHECK(result.moves[2].height == Approx(0.25f));
    CHECK(result.moves[2].width == Approx(0.4f));
    require_finite(result);
}

TEST_CASE("Processor keeps malformed custom markers and position branches finite",
          "[GCodeProcessor][Malformed][MCode][Comments][Current]")
{
    ProcessorHarness harness(2);
    const auto &result = harness.process(
        "G1 X3 Y4 Z0.2 F600\n"
        "M104\n"
        "M106 Sbad\n"
        "M109 Sbad\n"
        "M221 T1 S200\n"
        "M1020 Sbad\n"
        "; COLOR_CHANGE,Tbad,#123456\n"
        "; COLOR_CHANGE,T9,#zzzzzz\n"
        "; PAUSE_PRINTING trailing text\n"
        "G1 X6 Y8 F600\n");

    REQUIRE(result.moves.size() == 3);
    CHECK(result.moves[1].position.isApprox(Vec3f(3.0f, 4.0f, 0.2f)));
    CHECK(result.moves[2].position.isApprox(Vec3f(6.0f, 8.0f, 0.2f)));
    CHECK(result.moves[2].temperature == Approx(0.0f));
    CHECK(result.moves[2].fan_speed == Approx(100.0f));
    CHECK(result.custom_gcode_per_print_z.empty());
    CHECK(result.print_statistics.total_filament_changes == 0);
    require_finite(result);
}
