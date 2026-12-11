#include <catch2/catch.hpp>

#include "libslic3r/Calib.hpp"
#include "libslic3r/Flow.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig calibration_config(unsigned int extruders = 2,
                                      unsigned int filaments = 2)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(filaments);
    config.option<ConfigOptionFloatsNullable>("nozzle_diameter")->values =
        std::vector<double>(extruders, 0.4);
    config.option<ConfigOptionFloatsNullable>("outer_wall_speed")->values =
        std::vector<double>(extruders, 60.);
    config.option<ConfigOptionFloatsNullable>("initial_layer_speed")->values =
        std::vector<double>(extruders, 30.);
    config.option<ConfigOptionFloatsNullable>("filament_max_volumetric_speed")->values =
        std::vector<double>(filaments, 12.);
    config.option<ConfigOptionFloats>("filament_diameter")->values =
        std::vector<double>(filaments, 1.75);
    config.option<ConfigOptionFloatsNullable>("filament_flow_ratio")->values =
        std::vector<double>(filaments, 1.);
    config.set("line_width", 0.45);
    config.set("initial_layer_line_width", 0.56);
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("wall_loops", 3);
    return config;
}

struct CalibrationModel {
    Model model;
    ModelObject *object = nullptr;
    ModelVolume *volume = nullptr;

    CalibrationModel()
    {
        object = model.add_object();
        object->name = "pressure-advance-pattern";
        volume = object->add_volume(make_cube(20., 20., 1.));
        volume->name = "calibration-volume";
        object->add_instance();
        object->ensure_on_bed();
    }
};

Calib_Params calibration_params(CalibMode mode = CalibMode::Calib_PA_Pattern)
{
    Calib_Params params;
    params.extruder_id = 0;
    params.start = 0.0;
    params.end = 0.10;
    params.step = 0.01;
    params.print_numbers = true;
    params.mode = mode;
    return params;
}

struct CoordinateBounds {
    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    double min_z = std::numeric_limits<double>::infinity();
    double max_z = -std::numeric_limits<double>::infinity();
    size_t coordinates = 0;
};

CoordinateBounds gcode_bounds(const CustomGCode::Info &info)
{
    static const std::regex coordinate(
        R"(^([XYZ])([-+]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][-+]?[0-9]+)?))");
    CoordinateBounds bounds;
    for (const CustomGCode::Item &item : info.gcodes) {
        std::stringstream lines(item.extra);
        std::string line;
        while (std::getline(lines, line)) {
            std::stringstream words(line);
            std::string word;
            while (words >> word) {
                std::smatch match;
                if (!std::regex_match(word, match, coordinate))
                    continue;
                const double value = std::stod(match[2].str());
                if (!std::isfinite(value))
                    continue;
                if (match[1].str() == "X") {
                    bounds.min_x = std::min(bounds.min_x, value);
                    bounds.max_x = std::max(bounds.max_x, value);
                } else if (match[1].str() == "Y") {
                    bounds.min_y = std::min(bounds.min_y, value);
                    bounds.max_y = std::max(bounds.max_y, value);
                } else {
                    bounds.min_z = std::min(bounds.min_z, value);
                    bounds.max_z = std::max(bounds.max_z, value);
                }
                ++bounds.coordinates;
            }
        }
    }
    return bounds;
}

void require_custom_gcode(const Model &model, size_t expected_layers = 4)
{
    REQUIRE(model.objects.size() == 1);
    REQUIRE_FALSE(model.objects.front()->volumes.empty());
    const auto found = model.plates_custom_gcodes.find(model.curr_plate_index);
    REQUIRE(found != model.plates_custom_gcodes.end());
    const CustomGCode::Info &info = found->second;
    REQUIRE(info.mode == CustomGCode::Mode::SingleExtruder);
    REQUIRE(info.gcodes.size() == expected_layers);

    double previous_z = -std::numeric_limits<double>::infinity();
    for (const CustomGCode::Item &item : info.gcodes) {
        CHECK(item.type == CustomGCode::Type::Custom);
        CHECK(std::isfinite(item.print_z));
        CHECK(item.print_z > previous_z);
        CHECK_FALSE(item.extra.empty());
        CHECK(item.extra.find("; start pressure advance pattern for layer") !=
              std::string::npos);
        CHECK(item.extra.find("nan") == std::string::npos);
        CHECK(item.extra.find("inf") == std::string::npos);
        previous_z = item.print_z;
    }

    const CoordinateBounds bounds = gcode_bounds(info);
    REQUIRE(bounds.coordinates > 100);
    CHECK(std::isfinite(bounds.min_x));
    CHECK(std::isfinite(bounds.max_x));
    CHECK(std::isfinite(bounds.min_y));
    CHECK(std::isfinite(bounds.max_y));
    CHECK(std::isfinite(bounds.min_z));
    CHECK(std::isfinite(bounds.max_z));
    CHECK(bounds.max_x > bounds.min_x);
    CHECK(bounds.max_y > bounds.min_y);
    CHECK(bounds.max_z >= bounds.min_z);
}

} // namespace

TEST_CASE("Current PA speed is finite across nozzle and material limits",
          "[Calib][PressureAdvance][Current]")
{
    DynamicPrintConfig config = calibration_config();
    config.option<ConfigOptionFloatsNullable>("nozzle_diameter")->values =
        { 0.2, 0.6 };
    config.option<ConfigOptionFloatsNullable>("outer_wall_speed")->values =
        { 35., 180. };
    config.option<ConfigOptionFloatsNullable>("filament_max_volumetric_speed")->values =
        { 1.5, 24. };

    for (const double line_width : { 0.25, 0.45, 0.72 }) {
        for (const double layer_height : { 0.10, 0.2, 0.35 }) {
            for (int extruder = 0; extruder < 2; ++extruder) {
                for (int filament = 0; filament < 2; ++filament) {
                    const float speed = CalibPressureAdvance::find_optimal_PA_speed(
                        config, line_width, layer_height, extruder, filament);
                    INFO("line width=" << line_width << ", layer=" << layer_height
                                       << ", extruder=" << extruder
                                       << ", filament=" << filament);
                    CHECK(std::isfinite(speed));
                    CHECK(speed > 0.f);
                    CHECK(speed <= std::max(100., config.option<ConfigOptionFloatsNullable>(
                                                     "outer_wall_speed")->get_at(extruder)));
                }
            }
        }
    }
}

TEST_CASE("Current PA speed reflects wall speed and volumetric caps",
          "[Calib][PressureAdvance][Current]")
{
    DynamicPrintConfig config = calibration_config();
    const double line_width = 0.4;
    const double layer_height = 0.2;
    const double flow = Flow(line_width, layer_height, 0.4).mm3_per_mm();

    config.option<ConfigOptionFloatsNullable>("outer_wall_speed")->values = { 150. };
    config.option<ConfigOptionFloatsNullable>("filament_max_volumetric_speed")->values =
        { 100. };
    CHECK(CalibPressureAdvance::find_optimal_PA_speed(
              config, line_width, layer_height) == 150.f);

    config.option<ConfigOptionFloatsNullable>("filament_max_volumetric_speed")->values =
        { flow * 73.8 };
    CHECK(CalibPressureAdvance::find_optimal_PA_speed(
              config, line_width, layer_height) == 73.f);
}

TEST_CASE("Current PA pattern builds from current model and config",
          "[Calib][PressureAdvance][Current]")
{
    CalibrationModel fixture;
    DynamicPrintConfig config = calibration_config();
    const Calib_Params params = calibration_params();
    CalibPressureAdvancePattern pattern(params, config, false, fixture.model,
                                        Vec3d::Zero());

    pattern.generate_custom_gcodes(config, false, fixture.model, Vec3d::Zero());
    require_custom_gcode(fixture.model);
    CHECK(pattern.get_start_offset().z() == Approx(0.));
    CHECK(pattern.print_size_x() > 0.);
    CHECK(pattern.print_size_y() > 0.);
    CHECK(pattern.max_layer_z() ==
          Approx(config.opt_float("initial_layer_print_height") +
                 3 * config.opt_float("layer_height")));
}

TEST_CASE("Current PA pattern dimensions scale with process geometry",
          "[Calib][PressureAdvance][Current]")
{
    CalibrationModel fixture;
    DynamicPrintConfig narrow = calibration_config();
    narrow.set("line_width", 0.28);
    narrow.set("initial_layer_line_width", 0.32);
    narrow.set("layer_height", 0.12);
    narrow.set("initial_layer_print_height", 0.16);
    const Calib_Params params = calibration_params();
    CalibPressureAdvancePattern narrow_pattern(params, narrow, false, fixture.model,
                                               Vec3d::Zero());

    DynamicPrintConfig wide = narrow;
    wide.set("line_width", 0.62);
    wide.set("initial_layer_line_width", 0.72);
    wide.set("layer_height", 0.30);
    wide.set("initial_layer_print_height", 0.35);
    CalibPressureAdvancePattern wide_pattern(params, wide, false, fixture.model,
                                             Vec3d::Zero());

    CHECK(std::isfinite(narrow_pattern.print_size_x()));
    CHECK(std::isfinite(wide_pattern.print_size_x()));
    CHECK(std::isfinite(narrow_pattern.print_size_y()));
    CHECK(std::isfinite(wide_pattern.print_size_y()));
    CHECK(wide_pattern.print_size_x() > narrow_pattern.print_size_x());
    CHECK(wide_pattern.print_size_y() > narrow_pattern.print_size_y());
    CHECK(wide_pattern.max_layer_z() > narrow_pattern.max_layer_z());
}

TEST_CASE("Current PA pattern honors explicit placement and plate origin",
          "[Calib][PressureAdvance][Current]")
{
    CalibrationModel fixture;
    DynamicPrintConfig config = calibration_config();
    const Calib_Params params = calibration_params();
    const Vec3d start(31.5, 47.25, 0.);
    const Vec3d origin(8.5, -4.25, 0.);
    CalibPressureAdvancePattern pattern(params, config, false, fixture.model, origin);
    pattern.set_start_offset(start);
    CHECK(pattern.get_start_offset() == start);

    pattern.generate_custom_gcodes(config, false, fixture.model, origin);
    require_custom_gcode(fixture.model);
    const CustomGCode::Info &info =
        fixture.model.plates_custom_gcodes.at(fixture.model.curr_plate_index);
    const CoordinateBounds bounds = gcode_bounds(info);
    CHECK(bounds.min_x >= start.x() - origin.x() - 0.1);
    CHECK(bounds.min_y >= start.y() - origin.y() - 0.1);
    CHECK(bounds.max_x - bounds.min_x <= pattern.print_size_x() + 1.);
    CHECK(bounds.max_y - bounds.min_y <= pattern.print_size_y() + 1.);
}

TEST_CASE("Current PA pattern applies object and volume calibration overrides",
          "[Calib][PressureAdvance][Current]")
{
    CalibrationModel fixture;
    DynamicPrintConfig base = calibration_config();
    fixture.object->config.set("line_width", 0.50);
    fixture.object->config.set("layer_height", 0.18);
    fixture.volume->config.set("initial_layer_line_width", 0.65);
    fixture.volume->config.set("initial_layer_print_height", 0.24);
    const Calib_Params params = calibration_params();
    CalibPressureAdvancePattern pattern(params, base, false, fixture.model,
                                        Vec3d::Zero());

    CHECK(pattern.max_layer_z() == Approx(0.24 + 3 * 0.18));
    CHECK(pattern.print_size_x() > 0.);
    CHECK(pattern.print_size_y() > 0.);
    pattern.generate_custom_gcodes(base, false, fixture.model, Vec3d::Zero());
    require_custom_gcode(fixture.model);
}

TEST_CASE("Current PA calibration modes and bowden generation remain stable",
          "[Calib][PressureAdvance][Current]")
{
    for (const CalibMode mode :
         { CalibMode::Calib_PA_Pattern, CalibMode::Calib_Auto_PA_Line,
           CalibMode::Calib_PA_Line }) {
        for (const bool bowden : { false, true }) {
            CalibrationModel fixture;
            DynamicPrintConfig config = calibration_config(2, 2);
            const Calib_Params params = calibration_params(mode);
            CalibPressureAdvancePattern pattern(params, config, bowden,
                                                fixture.model, Vec3d(3., 5., 0.));
            if (bowden)
                pattern.set_bbl_bowden_mode();
            REQUIRE_NOTHROW(pattern.generate_custom_gcodes(
                config, bowden, fixture.model, Vec3d(3., 5., 0.)));
            INFO("mode=" << static_cast<int>(mode) << ", bowden=" << bowden);
            require_custom_gcode(fixture.model);
        }
    }
}
