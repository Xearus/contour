#include <catch2/catch.hpp>

#include "libslic3r/FilamentMixer.hpp"
#include "libslic3r/FilamentGroupUtils.hpp"
#include "libslic3r/FilamentGroup.hpp"
#include "../../tests/filament_group/fg_test_utils.hpp"
#include "../../tests/filament_group/fg_test_evaluator.hpp"
#include "libslic3r/FlushVolCalc.hpp"
#include "libslic3r/MultiNozzleUtils.hpp"
#include "libslic3r/Utils.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <set>
#include <string>
#include <vector>

using namespace Slic3r;
using MultiNozzleUtils::NozzleInfo;

namespace {

std::string repository_resources()
{
    std::string file(__FILE__);
    const std::string suffix = "/engine/tests/current_filament_mixer.cpp";
    const size_t absolute_pos = file.rfind(suffix);
    if (absolute_pos != std::string::npos)
        return file.substr(0, absolute_pos) + "/resources";
    REQUIRE(file == "engine/tests/current_filament_mixer.cpp");
    return "resources";
}

void enable_test_resources()
{
    set_resources_dir(repository_resources());
}

bool is_rgb_hex(const std::string &value)
{
    return value.size() == 7 && value.front() == '#' &&
           std::all_of(value.begin() + 1, value.end(), [](unsigned char c) {
               return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
           });
}

NozzleInfo nozzle(int id, int extruder, NozzleVolumeType volume = nvtStandard)
{
    NozzleInfo result;
    result.group_id = id;
    result.extruder_id = extruder;
    result.volume_type = volume;
    result.diameter = "0.40";
    return result;
}

} // namespace

TEST_CASE("Current filament mixer produces finite deterministic pigment colors",
          "[FilamentMixer][Color][Current]")
{
    enable_test_resources();

    unsigned char r = 0, g = 0, b = 0;
    filament_mixer_lerp(0, 33, 133, 252, 211, 0, .5f, &r, &g, &b);
    CHECK(std::array<unsigned char, 3>{r, g, b} ==
          std::array<unsigned char, 3>{47, 141, 56});

    const std::vector<std::string> outputs = {
        blend_color("#000000", "#FFFFFF", 0.f),
        blend_color("#000000", "#FFFFFF", .25f),
        blend_color("#000000", "#FFFFFF", .5f),
        blend_color("#000000", "#FFFFFF", .75f),
        blend_color("#000000", "#FFFFFF", 1.f)
    };
    REQUIRE(std::all_of(outputs.begin(), outputs.end(), is_rgb_hex));
    CHECK(outputs.front() == "#000000");
    CHECK(outputs.back() == "#FFFFFF");
    CHECK(outputs[1] != outputs[0]);
    CHECK(outputs[2] != outputs[1]);
    CHECK(outputs[3] != outputs[2]);
    CHECK(outputs[4] != outputs[3]);

    float fr = 0.f, fg = 0.f, fb = 0.f;
    filament_mixer_lerp_float(0.f, 0.f, 1.f, 1.f, 1.f, 0.f, .5f,
                               &fr, &fg, &fb);
    CHECK(std::isfinite(fr));
    CHECK(std::isfinite(fg));
    CHECK(std::isfinite(fb));
    CHECK(fr >= 0.f);
    CHECK(fr <= 1.f);
    CHECK(fg >= 0.f);
    CHECK(fg <= 1.f);
    CHECK(fb >= 0.f);
    CHECK(fb <= 1.f);

    filament_mixer_lerp_linear_float(-2.f, .5f, 3.f, 1.f, 0.f, 0.f, .5f,
                                    &fr, &fg, &fb);
    CHECK(std::isfinite(fr));
    CHECK(std::isfinite(fg));
    CHECK(std::isfinite(fb));
    CHECK(fr >= 0.f);
    CHECK(fr <= 1.f);
    CHECK(fg >= 0.f);
    CHECK(fg <= 1.f);
    CHECK(fb >= 0.f);
    CHECK(fb <= 1.f);
}

TEST_CASE("Current filament mixer handles weighted and invalid color inputs",
          "[FilamentMixer][Color][Invalid][Current]")
{
    enable_test_resources();

    CHECK(blend_color_multi({}, {}) == "#000000");
    CHECK(blend_color_multi({"#123456"}, {7}) == "#123456");
    CHECK(blend_color_multi({"#123456", "#ABCDEF"}, {0, 0}) == "#000000");
    CHECK(blend_color_multi({"#102030"}, {0}) == "#102030");

    const std::string generated =
        blend_color_multi({"#FF0000", "#00FF00", "#0000FF"}, {1, 2, 3});
    CHECK(is_rgb_hex(generated));
    CHECK(generated != "#000000");

    CHECK(is_rgb_hex(blend_color("not-a-color", "#FFFFFF", .5f)));
    CHECK(is_rgb_hex(blend_color("#FFFFFF", "not-a-color", .5f)));

    const std::string repeated =
        blend_color_multi({"#2468AC", "#C86420", "#22AABB"}, {2, 5, 3});
    CHECK(blend_color_multi({"#2468AC", "#C86420", "#22AABB"}, {2, 5, 3}) ==
          repeated);
}

TEST_CASE("Current mixed material ratios normalize and preserve invalid semantics",
          "[FilamentMixer][Material][Ratios][Current]")
{
    CHECK(parse_mixed_components("1, 3,garbage,-2,0,4") ==
          std::vector<unsigned int>({1, 3, 0, 4}));

    const std::vector<double> normalized = parse_mixed_ratios("2,3,5", 3);
    REQUIRE(normalized.size() == 3);
    CHECK(normalized[0] == Approx(.2));
    CHECK(normalized[1] == Approx(.3));
    CHECK(normalized[2] == Approx(.5));
    CHECK(std::accumulate(normalized.begin(), normalized.end(), 0.) ==
          Approx(1.));

    CHECK(parse_mixed_ratios("0.8,broken", 2) ==
          std::vector<double>({.5, .5}));
    const std::vector<double> equal = parse_mixed_ratios("", 3);
    REQUIRE(equal.size() == 3);
    CHECK(equal[0] == Approx(1. / 3.));
    CHECK(equal[1] == Approx(1. / 3.));
    CHECK(equal[2] == Approx(1. / 3.));
    CHECK(parse_mixed_ratios("1,2,3", 0).empty());
}

TEST_CASE("Current mixed material integrity and expansion use physical slots",
          "[FilamentMixer][Material][Current]")
{
    const std::vector<unsigned char> mixed = {0, 0, 1, 1};
    const std::vector<std::string> components = {"", "", "1,2", "2,9"};

    CHECK(has_any_mixed_filament(mixed));
    CHECK_FALSE(has_any_mixed_filament({0, 0}));
    CHECK(check_mixed_filament_integrity(mixed, components, 2) ==
          std::vector<size_t>({3}));
    CHECK(expand_mixed_filaments({1, 2, 2, 3}, mixed, components) ==
          std::vector<unsigned int>({0, 1, 8}));

    auto remapped = components;
    remap_mixed_components_on_delete(mixed, remapped, 2);
    CHECK(remapped[2] == "1,0");
    CHECK(remapped[3] == "0,8");

    std::vector<std::set<int>> unprintables = {{2, 3}, {-1, 1}};
    expand_mixed_slots_in_unprintables(unprintables, mixed, components);
    CHECK(unprintables[0] == std::set<int>({0, 1, 8}));
    CHECK(unprintables[1] == std::set<int>({-1, 1}));
}

TEST_CASE("Current mixed material checks types diameters and validation errors",
          "[FilamentMixer][Material][Invalid][Current]")
{
    const std::vector<unsigned char> mixed = {0, 0, 1, 0};
    const std::vector<std::string> components = {"", "", "1,2", ""};

    CHECK(check_mixed_filament_type_consistency(
              mixed, components, {"PLA", "PETG"}) ==
          std::vector<size_t>({2}));
    CHECK(check_mixed_filament_type_consistency(
              mixed, components, {"PLA", "PLA"}).empty());
    CHECK(check_mixed_filament_diameter_consistency(
              mixed, components, {"1.75", "2.85"}) ==
          std::vector<size_t>({2}));
    CHECK(check_mixed_filament_diameter_consistency(
              mixed, components, {"1.75", "1.75"}).empty());

    CHECK(validate_mixed_filament_params(
              mixed, components, {"", "", "1,0", ""}, {0, 0, 0, 0},
              {"", "", "", ""}, {"", "", "", ""}).count(
              "filament_mixed_sublayer_ratios") == 1);

    const auto errors = validate_mixed_filament_params(
        {0, 0, 1}, {"", "", "1,2"},
        {"", "", "0.5,0.5"}, {0, 0, 1},
        {"", "", "0,1.2"}, {"", "", "0.2,0.3"});
    CHECK(errors.count("filament_mixed_gradient_range") == 1);
    CHECK(errors.count("filament_mixed_gradient_curve") == 1);

    const auto duplicate = validate_mixed_filament_params(
        {0, 0, 1}, {"", "", "1,1"}, {"", "", "0.5,0.5"},
        {0, 0, 0}, {"", "", ""}, {"", "", ""});
    CHECK(duplicate.empty());

    const auto orphaned = validate_mixed_filament_params(
        {0, 0}, {"1,2", ""}, {"", ""}, {0, 0}, {"", ""}, {"", ""});
    REQUIRE(orphaned.count("filament_is_mixed") == 1);
    CHECK(orphaned.at("filament_is_mixed").find("must be set") !=
          std::string::npos);
}

TEST_CASE("Current gradient curves clamp parse sample and serialize",
          "[FilamentMixer][Ratios][Gradient][Current]")
{
    CHECK(parse_gradient_curve("").empty());
    CHECK(parse_gradient_curve("0.5,0.5").empty());

    const GradientCurve curve = parse_gradient_curve(
        "0.75,1.4|bad|0.25,-1|0.5,0.5,0.2,");
    REQUIRE(curve.points.size() == 3);
    CHECK(curve.points[0].x == Approx(.25));
    CHECK(curve.points[0].y == Approx(kGradientMinRatio));
    CHECK(curve.points[1].x == Approx(.5));
    CHECK(std::isfinite(curve.points[1].m_in));
    CHECK(std::isnan(curve.points[1].m_out));
    CHECK(curve.points[2].y == Approx(kGradientMaxRatio));
    CHECK(sample_gradient_curve(curve, -1.) == Approx(kGradientMinRatio));
    CHECK(sample_gradient_curve(curve, 2.) == Approx(kGradientMaxRatio));

    for (double t : {0., .25, .5, .75, 1.}) {
        const double ratio = sample_gradient_curve(curve, t);
        CHECK(std::isfinite(ratio));
        CHECK(ratio >= kGradientMinRatio);
        CHECK(ratio <= kGradientMaxRatio);
    }

    const std::string serialized = serialize_gradient_curve(curve);
    CHECK_FALSE(serialized.empty());
    const GradientCurve round_trip = parse_gradient_curve(serialized);
    REQUIRE(round_trip.points.size() == curve.points.size());
    for (size_t i = 0; i < curve.points.size(); ++i) {
        CHECK(round_trip.points[i].x == Approx(curve.points[i].x));
        CHECK(round_trip.points[i].y == Approx(curve.points[i].y));
    }
    CHECK(sample_gradient_curve(GradientCurve{}, .4) == Approx(.5));
}

TEST_CASE("Current flush calculator bounds generated predictions and honors material data",
          "[FlushVolume][Material][Predictions][Current]")
{
    enable_test_resources();

    FlushVolCalculator calculator(120, 700, 7);
    std::array<std::array<unsigned char, 3>, 7> colors = {{
        {{0, 0, 0}}, {{255, 255, 255}}, {{255, 0, 0}},
        {{0, 255, 0}}, {{0, 0, 255}}, {{128, 128, 128}},
        {{30, 180, 220}}
    }};

    for (const auto &from : colors) {
        for (const auto &to : colors) {
            const int first = calculator.calc_flush_vol(
                "unknown-a", "unknown-b", 255,
                from[0], from[1], from[2], 255, to[0], to[1], to[2]);
            const int repeated = calculator.calc_flush_vol(
                "unknown-a", "unknown-b", 255,
                from[0], from[1], from[2], 255, to[0], to[1], to[2]);
            CHECK(first == repeated);
            CHECK(first >= 120);
            CHECK(first <= 700);
        }
    }

    const int transparent = calculator.calc_flush_vol(
        "x", "y", 0, 1, 2, 3, 255, 10, 20, 30);
    const int white = calculator.calc_flush_vol(
        "x", "y", 255, 255, 255, 255, 255, 10, 20, 30);
    CHECK(transparent == white);

    const int changing =
        calculator.calc_flush_vol("x", "y", 255, 0, 0, 0,
                                  255, 255, 255, 255);
    const int unchanged =
        calculator.calc_flush_vol("x", "y", 255, 0, 0, 0,
                                  255, 0, 0, 0);
    CHECK(changing > unchanged);

    const int measured = calculator.calc_flush_vol(
        "GFA00", "GFG00", 255, 0, 0, 0, 255, 0, 0, 0);
    CHECK(measured >= 650);
    CHECK(measured <= 700);
}

TEST_CASE("Current flush RGB output remains a usable volume",
          "[FlushVolume][Predictions][Outputs][Current]")
{
    enable_test_resources();
    FlushVolCalculator calculator(0, g_max_flush_volume, 42);

    const std::vector<std::array<unsigned char, 3>> colors = {
        {0, 0, 0}, {255, 255, 255}, {0, 30, 240},
        {240, 220, 10}, {120, 10, 130}
    };
    std::vector<int> outputs;
    for (const auto &from : colors)
        for (const auto &to : colors)
            outputs.push_back(calculator.calc_flush_vol_rgb(
                from[0], from[1], from[2], to[0], to[1], to[2]));

    REQUIRE(outputs.size() == colors.size() * colors.size());
    CHECK(std::all_of(outputs.begin(), outputs.end(),
                      [](int value) { return value >= 60; }));
    CHECK(std::none_of(outputs.begin(), outputs.end(),
                       [](int value) { return !std::isfinite(double(value)); }));
    CHECK(*std::max_element(outputs.begin(), outputs.end()) <=
          g_max_flush_volume);
}

TEST_CASE("Current multi-nozzle layering exposes mappings and invalid lookups",
          "[MultiNozzle][Current]")
{
    std::vector<NozzleInfo> nozzles = {
        nozzle(0, 0, nvtStandard), nozzle(1, 1, nvtHighFlow)
    };
    const auto layers = std::vector<std::vector<int>>{
        {0, 1, -1}, {0, 0, 1}
    };
    const auto sequence = std::vector<std::vector<unsigned int>>{
        {0, 1}, {0, 2}
    };
    const auto created = MultiNozzleUtils::LayeredNozzleGroupResult::create(
        layers, nozzles, {0, 1, 2}, sequence);
    REQUIRE(created.has_value());

    const auto &group = *created;
    CHECK(group.is_support_dynamic_nozzle_map());
    CHECK(group.get_extruder_count() == 2);
    CHECK(group.get_extruder_map(true, 0) == std::vector<int>({0, 1, -1}));
    CHECK(group.get_extruder_map(false, 0) == std::vector<int>({1, 2, 0}));
    CHECK(group.get_nozzle_map(1) == std::vector<int>({0, 0, 1}));
    CHECK(group.get_volume_map(1) ==
          std::vector<int>({nvtStandard, nvtStandard, nvtHighFlow}));
    CHECK(group.are_filaments_same_extruder(0, 1, 1));
    CHECK_FALSE(group.are_filaments_same_extruder(0, 2, 1));
    CHECK(group.get_nozzle_id(2, 1) == 1);
    CHECK(group.get_extruder_id(99, 1) == -1);
    CHECK_FALSE(group.get_nozzle_for_filament(-1, 0).has_value());
    CHECK(group.get_nozzles_for_filament(0).size() == 1);
    CHECK(group.get_nozzles_for_filament(99).empty());

    CHECK_FALSE(MultiNozzleUtils::LayeredNozzleGroupResult::create(
        std::vector<int>{}, nozzles, {}).has_value());
    CHECK_FALSE(MultiNozzleUtils::LayeredNozzleGroupResult::create(
        std::vector<int>{0}, std::vector<NozzleInfo>{}, {}).has_value());
}

TEST_CASE("Current multi-nozzle recorder predicts only real purge transitions",
          "[MultiNozzle][FlushVolume][Outputs][Current]")
{
    const std::vector<NozzleInfo> nozzles = {
        nozzle(0, 0), nozzle(1, 1)
    };
    const auto result = MultiNozzleUtils::LayeredNozzleGroupResult::create(
        std::vector<int>{0, 0, 1}, nozzles, {0, 1, 2});
    REQUIRE(result.has_value());

    std::vector<std::vector<std::vector<float>>> matrix(
        2, std::vector<std::vector<float>>(3, std::vector<float>(3, 0.f)));
    matrix[0][0][1] = 120.f;
    matrix[0][1][0] = 240.f;
    matrix[1][0][2] = 999.f;

    const int weight =
        result->estimate_seq_flush_weight(matrix, {0, 1, 2, 0, 2, 1, 99});
    CHECK(weight == 6);
    CHECK(result->estimate_seq_flush_weight(matrix, {0, 2, 2}) == 0);
    CHECK(result->estimate_seq_flush_weight({}, {0, 1, 0}) == 0);

    MultiNozzleUtils::NozzleStatusRecorder recorder;
    CHECK(recorder.is_nozzle_empty(0));
    recorder.set_nozzle_status(0, 2, 1);
    CHECK_FALSE(recorder.is_nozzle_empty(0));
    CHECK(recorder.get_filament_in_nozzle(0) == 2);
    CHECK(recorder.get_nozzle_in_extruder(1) == 0);
    recorder.clear_nozzle_status(0);
    CHECK(recorder.is_nozzle_empty(0));
}

TEST_CASE("Current filament group utilities normalize colors and ordering",
          "[FilamentGroup][Utils][Current]")
{
    const FilamentGroupUtils::Color red("#F02080");
    const FilamentGroupUtils::Color alpha("#F0208080");
    CHECK(red.to_hex_str() == "#f02080");
    CHECK(alpha.to_hex_str(true) == "#f0208080");
    CHECK(red == FilamentGroupUtils::Color(0xF0, 0x20, 0x80));
    CHECK(red != alpha);
    CHECK(alpha < red);

    FilamentGroupUtils::MachineFilamentInfo first;
    first.color = red;
    first.type = "PLA";
    first.is_support = false;
    FilamentGroupUtils::MachineFilamentInfo second = first;
    second.filament_id = "different-product-id";
    CHECK_FALSE(first < second);
    CHECK_FALSE(second < first);
    second.is_support = true;
    CHECK(first < second);
}

TEST_CASE("Current filament group capacities include or ignore external slots",
          "[FilamentGroup][Capacity][Current]")
{
    using namespace FilamentGroupUtils;
    const std::vector<std::map<int, int>> ams{
        {{4, 2}, {1, 1}}, {{8, 1}}};
    CHECK(calc_max_group_size(ams, false) == std::vector<int>({9, 8}));
    CHECK(calc_max_group_size({}, false) == std::vector<int>({1, 1}));
    CHECK(calc_max_group_size({}, true) == std::vector<int>({0, 0}));
}

TEST_CASE("Current filament group limits merge conflicts and remap indices",
          "[FilamentGroup][Limits][Current]")
{
    using namespace FilamentGroupUtils;
    std::set<int> first{0, 2, 4};
    std::set<int> second{1, 2, 4, 5};
    REQUIRE(remove_intersection(first, second));
    CHECK(first == std::set<int>({0}));
    CHECK(second == std::set<int>({1, 5}));

    std::vector<std::set<int>> limits;
    REQUIRE_FALSE(collect_unprintable_limits(
        {{0, 1}, {1, 2}}, {{2}, {3}}, limits));
    CHECK(limits.size() == 2);

    std::vector<std::set<int>> extracted;
    extract_indices({7, 11, 19}, {{7, 19}, {11, 31}}, extracted);
    CHECK(extracted == std::vector<std::set<int>>{{0, 2}, {1}});

    std::map<int, int> fixed;
    extract_unprintable_limit_indices(
        {{7, 19}, {11}}, {7, 11, 19}, fixed);
    CHECK(fixed == std::map<int, int>{{0, 0}, {1, 1}, {2, 0}});

    std::unordered_map<int, std::vector<int>> flexible;
    extract_unprintable_limit_indices(
        {{7, 19}, {11}}, {7, 11, 19}, flexible);
    CHECK(flexible.at(0) == std::vector<int>{0});
    CHECK(flexible.at(1) == std::vector<int>{1});
    CHECK(flexible.at(2) == std::vector<int>{0});
    CHECK(check_printable({{0, 1}, {2}}, fixed) == false);
}

TEST_CASE("Current filament group mapping counts nozzle and extruder changes",
          "[FilamentGroup][Changes][Current]")
{
    using namespace FilamentGroupUtils;
    const std::vector<NozzleInfo> nozzles{
        nozzle(0, 0), nozzle(1, 0), nozzle(2, 1)};
    const auto grouped = MultiNozzleUtils::LayeredNozzleGroupResult::create(
        std::vector<std::vector<int>>{{0, 0, 2}, {0, 1, 2}},
        nozzles, {0, 1, 2},
        {{0, 1, 2}, {0, 1, 2}});
    REQUIRE(grouped.has_value());
    CHECK(get_estimate_extruder_change_count(
              {{0, 1, 2}, {0, 1, 2}}, *grouped) == 2);
    CHECK(get_estimate_nozzle_change_count(
              {{0, 1, 2}, {0, 1, 2}}, *grouped) == 1);
    const auto changes =
        get_estimate_extruder_filament_change_count(*grouped);
    CHECK(changes.first == 1);
    CHECK(changes.second >= 1);
    CHECK(changes.second <= 3);

    const auto mapping = build_extruder_nozzle_list({
        nozzle(2, 1), nozzle(0, 0), nozzle(1, 0)});
    CHECK(mapping.at(0) == std::vector<int>{0, 1});
    CHECK(mapping.at(1) == std::vector<int>{2});
}

TEST_CASE("Current filament value replacement is limited to used indices",
          "[FilamentGroup][Update][Current]")
{
    CHECK(FilamentGroupUtils::update_used_filament_values(
              {1, 2, 3, 4}, {9, 8, 7, 6}, {0, 2}) ==
          std::vector<int>({9, 2, 7, 4}));
    CHECK(FilamentGroupUtils::update_used_filament_values(
              {1, 2}, {8, 9}, {}) == std::vector<int>({1, 2}));
    CHECK(FilamentGroupUtils::update_used_filament_values(
              {1}, {8, 9}, {0, 1}) == std::vector<int>({8, 9}));
    CHECK_THROWS_AS(FilamentGroupUtils::update_used_filament_values(
                        {1, 2}, {8}, {0, 1}), Slic3r::RuntimeError);
}

TEST_CASE("Current memoryed group heap retains the best preferred candidates",
          "[FilamentGroup][Memory][Current]")
{
    FilamentGroupUtils::MemoryedGroupHeap heap;
    FilamentGroupUtils::update_memoryed_groups(
        FilamentGroupUtils::MemoryedGroup({0, 1}, 90., 2),
        30., 20., heap);
    FilamentGroupUtils::update_memoryed_groups(
        FilamentGroupUtils::MemoryedGroup({0, 2}, 50., 1),
        30., 20., heap);
    FilamentGroupUtils::update_memoryed_groups(
        FilamentGroupUtils::MemoryedGroup({0, 3}, 70., 2),
        30., 20., heap);
    REQUIRE(heap.size() == 2);
    CHECK_FALSE(heap.top().group.empty());
}

TEST_CASE("Current filament group planner handles deterministic flush match and best-fit modes",
          "[FilamentGroup][Planner][Current]")
{
    const std::vector<std::tuple<std::string, FGMode, FGStrategy>> cases{
        {"A", FGMode::FlushMode, FGStrategy::BestCost},
        {"A", FGMode::MatchMode, FGStrategy::BestCost},
        {"B", FGMode::FlushMode, FGStrategy::BestFit}
    };
    int seed = 12345;
    for (const auto &[machine, mode, strategy] : cases) {
        const FGTest::TestCase test = FGTest::build_test_case(
            "current-" + std::to_string(seed), machine, seed++,
            4, 8, false, false, mode, strategy, false);
        FilamentGroup planner(test.context);
        int cost = -1;
        const std::vector<int> result = planner.calc_filament_group(&cost);
        CHECK(result.size() == 4);
        if (mode == FGMode::FlushMode)
            CHECK(cost >= 0);
        CHECK(std::all_of(result.begin(), result.end(),
                          [](int group) { return group >= 0; }));
        CHECK(planner.get_memoryed_groups().size() <= 50);
    }
}

TEST_CASE("Current filament group planning remains valid with constrained slots",
          "[FilamentGroup][Constraints][Current]")
{
    FGTest::TestRng rng(4242);
    FGTest::TestCase test = FGTest::build_test_case(
        "current-constrained", "B", 4242, 5, 12, true, true,
        FGMode::FlushMode, FGStrategy::BestCost, false);
    const auto used = collect_sorted_used_filaments(
        test.context.model_info.layer_filaments);
    FGTest::inject_unprintable_constraints(
        test.context, used, rng, 2);
    FGTest::inject_volume_constraints(
        test.context, used, rng, 1);

    FilamentGroup planner(test.context);
    const std::vector<int> result = planner.calc_filament_group();
    REQUIRE(result.size() == 5);
    for (size_t filament = 0; filament < result.size(); ++filament) {
        if (!test.context.model_info.unprintable_filaments.empty())
            for (size_t extruder = 0;
                 extruder < test.context.model_info.unprintable_filaments.size();
                 ++extruder)
                if (result[filament] == int(extruder))
                    CHECK_FALSE(test.context.model_info
                                    .unprintable_filaments[extruder]
                                    .count(filament));
    }
}

TEST_CASE("Current filament group planner executes the stable generated state matrix",
          "[FilamentGroup][Planner][Property][Current]")
{
    const std::vector<std::string> machines{"A", "B", "C"};
    for (int index = 0; index < 30; ++index) {
        const std::string machine = machines[size_t(index) % machines.size()];
        const int filaments = 3 + index % 6;
        const FGTest::TestCase test = FGTest::build_test_case(
            "current-matrix-" + std::to_string(index),
            machine, 93000 + index, filaments, 10 + index % 20,
            index % 4 == 0, index % 5 == 0,
            index % 7 == 0 ? FGMode::MatchMode : FGMode::FlushMode,
            index % 3 == 0 ? FGStrategy::BestFit : FGStrategy::BestCost,
            index % 6 == 0);
        const FGTest::TestResult evaluated =
            FGTest::run_and_evaluate(test.context);
        CHECK(evaluated.elapsed_ms >= 0.);
        CHECK(evaluated.elapsed_ms < 20'000.);
        CHECK(evaluated.filament_map.size() == size_t(filaments));
        CHECK(evaluated.flush_cost >= 0);
        CHECK(std::all_of(evaluated.filament_map.begin(),
                          evaluated.filament_map.end(),
                          [](int group) { return group >= 0; }));
    }
}

TEST_CASE("Current filament group planner preserves capacity on known regression seeds",
          "[FilamentGroup][Planner][Regression][Current]")
{
    struct Regression {
        int seed;
        int min_filaments;
        int max_filaments;
        int min_layers;
        int max_layers;
        bool constrained;
        FGMode mode;
    };
    const std::vector<Regression> regressions{
        {90000, 2, 6, 100, 400, false, FGMode::FlushMode},
        {90100, 7, 10, 500, 1000, false, FGMode::FlushMode},
        {90102, 7, 10, 500, 1000, false, FGMode::FlushMode},
        {90202, 3, 8, 100, 400, true, FGMode::FlushMode}
    };
    for (const Regression &regression : regressions) {
        FGTest::TestRng rng(regression.seed);
        const int filaments =
            rng.rand_int(regression.min_filaments, regression.max_filaments);
        const int layers =
            rng.rand_int(regression.min_layers, regression.max_layers);
        const FGTest::TestCase test = FGTest::build_test_case(
            "capacity-regression-" + std::to_string(regression.seed),
            "A", regression.seed, filaments, layers, false,
            regression.constrained, regression.mode, FGStrategy::BestCost,
            false);
        const FGTest::TestResult evaluated =
            FGTest::run_and_evaluate(test.context);
        CHECK(evaluated.constraints_ok);
    }

    const FGTest::TestCase match = FGTest::build_test_case(
        "capacity-regression-90400", "A", 90400, 5, 200, false, false,
        FGMode::MatchMode, FGStrategy::BestCost, false);
    CHECK(FGTest::run_and_evaluate(match.context).constraints_ok);
}
