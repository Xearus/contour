#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

using namespace Slic3r;

namespace {

DynamicPrintConfig deep_defaults()
{
    DynamicPrintConfig config;
    config.apply(FullPrintConfig::defaults());
    return config;
}

std::string repository_resources()
{
    const std::string file(__FILE__);
    const std::string suffix = "/engine/tests/current_config_deep.cpp";
    const size_t absolute_pos = file.rfind(suffix);
    if (absolute_pos != std::string::npos)
        return file.substr(0, absolute_pos) + "/resources";
    REQUIRE(file == "engine/tests/current_config_deep.cpp");
    return "resources";
}

bool contains(const std::vector<std::string> &values, const std::string &value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

} // namespace

TEST_CASE("Deep config string and grouped option serialization round trips",
          "[Config][CurrentDeep]")
{
    const std::string original = "quote=\" slash=\\ newline=\n tab=\t";
    std::string round_trip;
    REQUIRE(unescape_string_cstyle(escape_string_cstyle(original), round_trip));
    REQUIRE(round_trip == original);

    std::string decoded;
    REQUIRE(unescape_string_cstyle("a\\nb\\rc\\\\d\\\"e", decoded));
    REQUIRE(decoded == "a\nb\rc\\d\"e");
    REQUIRE_FALSE(unescape_string_cstyle("trailing\\", decoded));

    const std::vector<std::string> words{
        "", "plain", "with space", "semi:colon", "line\nbreak"};
    const std::string encoded = escape_strings_cstyle(words);
    std::vector<std::string> restored;
    REQUIRE(unescape_strings_cstyle(encoded, restored));
    REQUIRE(restored == words);
    REQUIRE(unescape_strings_cstyle("a;;b;", restored));
    REQUIRE((restored == std::vector<std::string>{
                            "", "plain", "with space", "semi:colon",
                            "line\nbreak", "a", "", "b", ""}));

    ConfigOptionPointsGroups points{
        {Vec2d(1., 2.), Vec2d(3., 4.)}, {Vec2d(-5., 6.)}};
    ConfigOptionPointsGroups restored_points;
    REQUIRE(restored_points.deserialize(points.serialize(), true));
    REQUIRE(restored_points == points);
    REQUIRE(restored_points.vserialize_single(0) ==
            (std::vector<std::string>{"1x2", "3x4"}));

    ConfigOptionIntsGroups groups{{1, 2}, {}, {3, -4}};
    ConfigOptionIntsGroups restored_groups;
    REQUIRE(restored_groups.deserialize(groups.serialize()));
    REQUIRE(restored_groups == groups);
    REQUIRE(restored_groups.vserialize_single(2) ==
            (std::vector<std::string>{"3", "-4"}));
}

TEST_CASE("Deep config option clones are independent and nullable aware",
          "[Config][CurrentDeep]")
{
    ConfigOptionFloatsNullable source;
    REQUIRE(source.deserialize("1.25,nil,3.5"));
    REQUIRE(source.serialize() == "1.25,nil,3.5");
    REQUIRE(source.nullable());
    REQUIRE_FALSE(source.is_nil());
    REQUIRE(source.is_nil(1));

    std::unique_ptr<ConfigOption> clone(source.clone());
    auto *cloned = dynamic_cast<ConfigOptionFloatsNullable *>(clone.get());
    REQUIRE(cloned != nullptr);
    REQUIRE(*cloned == source);
    cloned->values[0] = 9.;
    REQUIRE(source.values[0] == Approx(1.25));
    REQUIRE_FALSE(*cloned == source);

    ConfigOptionFloatsNullable all_nil;
    REQUIRE(all_nil.deserialize("nil"));
    REQUIRE(all_nil.is_nil());
    REQUIRE(all_nil.serialize() == "nil");

    ConfigOptionFloats non_nullable;
    REQUIRE_THROWS_AS(non_nullable.deserialize("nil"), ConfigurationError);
    non_nullable.values = {std::numeric_limits<double>::quiet_NaN()};
    REQUIRE_THROWS_AS(non_nullable.serialize(), ConfigurationError);

    DynamicConfig config;
    config.set_key_value("broken_float", new ConfigOptionFloats{non_nullable});
    try {
        (void) config.opt_serialize("broken_float");
        FAIL("Expected serialization to carry the option key");
    } catch (const ConfigurationError &error) {
        const std::string message = error.what();
        REQUIRE(message.find("broken_float") != std::string::npos);
        REQUIRE(message.find("NaN") != std::string::npos);
    }

    const ConfigOptionDef *enum_def =
        print_config_def.get("filament_scarf_seam_type");
    REQUIRE(enum_def != nullptr);
    std::unique_ptr<ConfigOption> enum_clone(enum_def->create_default_option()->clone());
    auto *enums = dynamic_cast<ConfigOptionEnumsGeneric *>(enum_clone.get());
    REQUIRE(enums != nullptr);
    REQUIRE(enums->deserialize("external,all"));
    REQUIRE(enums->serialize() == "external,all");
}

TEST_CASE("Deep config merge diff equality and indexed apply stay exact",
          "[Config][CurrentDeep]")
{
    DynamicConfig left;
    left.set_key_value("only_left", new ConfigOptionInt(1));
    left.set_key_value("same", new ConfigOptionString("same"));
    left.set_key_value("changed", new ConfigOptionFloats{1., 2.});

    DynamicConfig right;
    right.set_key_value("only_right", new ConfigOptionInt(2));
    right.set_key_value("same", new ConfigOptionString("same"));
    right.set_key_value("changed", new ConfigOptionFloats{1., 3.});

    REQUIRE_FALSE(left.equals(right));
    REQUIRE(left != right);
    REQUIRE(left.diff(right) == t_config_option_keys{"changed"});
    REQUIRE(left.equal(right) == t_config_option_keys{"same"});

    std::set<std::string> skipped{"changed"};
    REQUIRE(left.equals(right, &skipped));

    DynamicConfig copy(left);
    REQUIRE(copy == left);
    copy.option_throw<ConfigOptionFloats>("changed")->values[0] = 8.;
    REQUIRE(left.option_throw<ConfigOptionFloats>("changed")->values[0] ==
            Approx(1.));

    DynamicConfig merged;
    merged += left;
    merged += right;
    REQUIRE(merged.has("only_left"));
    REQUIRE(merged.has("only_right"));
    REQUIRE(merged.option<ConfigOptionFloats>("changed")->values[1] ==
            Approx(2.));

    DynamicPrintConfig source = deep_defaults();
    source.option_throw<ConfigOptionFloatsNullable>("outer_wall_speed")->values =
        {11., 22., 33.};
    DynamicPrintConfig target = deep_defaults();
    target.apply_only(source, {"outer_wall_speed#1"});
    REQUIRE(target.option<ConfigOptionFloatsNullable>("outer_wall_speed")
                ->values ==
            (std::vector<double>{60., 22.}));

    target.apply_only(left, {"missing"}, true);
    REQUIRE_THROWS_AS(target.apply_only(left, {"missing"}),
                      UnknownOptionException);
}

TEST_CASE("Deep config aliases legacy keys and substitutions are reported",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    const ConfigSubstitutions substitutions =
        config.load_from_ini_string(
            "inner_wall_speed = 41\n"
            "enable_wipe_tower = 1\n"
            "unknown_for_current_version = ignored\n",
            ForwardCompatibilitySubstitutionRule::Disable);
    REQUIRE(substitutions.empty());
    REQUIRE(config.option<ConfigOptionFloatsNullable>("inner_wall_speed")
                ->get_at(0) == Approx(41.));
    REQUIRE(config.opt_bool("enable_prime_tower"));

    ConfigSubstitutionContext obsolete{
        ForwardCompatibilitySubstitutionRule::Disable};
    REQUIRE(config.set_deserialize_nothrow("bed_size", "200,200", obsolete));
    REQUIRE(obsolete.unrecogized_keys ==
            (std::vector<std::string>{"bed_size"}));

    const std::string old_flavor = config.opt_serialize("gcode_flavor");
    ConfigSubstitutionContext replace{
        ForwardCompatibilitySubstitutionRule::Enable};
    REQUIRE(config.set_deserialize_nothrow(
        "gcode_flavor", "future_firmware", replace));
    REQUIRE(replace.substitutions.size() == 1);
    REQUIRE(replace.substitutions.front().old_value == "future_firmware");
    REQUIRE(replace.substitutions.front().new_value->serialize() ==
            old_flavor);

    ConfigSubstitutionContext silent{
        ForwardCompatibilitySubstitutionRule::EnableSilent};
    REQUIRE(config.set_deserialize_nothrow("gcode_flavor",
                                           "another_future_firmware", silent));
    REQUIRE(silent.substitutions.empty());
    REQUIRE(config.opt_serialize("gcode_flavor") == old_flavor);

    ConfigSubstitutionContext booleans{
        ForwardCompatibilitySubstitutionRule::Enable};
    REQUIRE(config.set_deserialize_nothrow(
        "retract_when_changing_layer", "enabled,off,future", booleans));
    REQUIRE((config.option<ConfigOptionBoolsNullable>(
                         "retract_when_changing_layer")->values ==
             std::vector<unsigned char>{1, 0, 0}));
    REQUIRE(booleans.substitutions.size() == 1);

    ConfigSubstitutionContext strict{
        ForwardCompatibilitySubstitutionRule::Disable};
    REQUIRE_FALSE(config.set_deserialize_nothrow(
        "enable_support", "enabled", strict));
    REQUIRE_THROWS_AS(config.set_deserialize_strict("enable_support",
                                                    "enabled"),
                      BadOptionValueException);
}

TEST_CASE("Deep config nullable normalization removes only all nil vectors",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    const size_t nullable_before =
        config.option_throw<ConfigOptionFloatsNullable>("outer_wall_speed")
            ->size();
    REQUIRE(nullable_before > 0);

    config.null_nullables();
    REQUIRE(config.option_throw<ConfigOptionFloatsNullable>("outer_wall_speed")
                ->is_nil());
    REQUIRE(config.option_throw<ConfigOptionBoolsNullable>(
                       "retract_when_changing_layer")
                ->is_nil());
    REQUIRE(config.has("enable_support"));

    const size_t removed = config.remove_nil_options();
    REQUIRE(removed > 20);
    REQUIRE_FALSE(config.has("outer_wall_speed"));
    REQUIRE_FALSE(config.has("retract_when_changing_layer"));
    REQUIRE(config.has("enable_support"));
    REQUIRE(config.remove_nil_options() == 0);
}

TEST_CASE("Deep config validation catches enum and numeric definition failures",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    config.set_deserialize_strict("top_surface_density", "101%");
    const auto errors = config.validate();
    REQUIRE(errors.find("top_surface_density") != errors.end());

    const ConfigOptionDef *flavor = print_config_def.get("gcode_flavor");
    REQUIRE(flavor != nullptr);
    const std::string valid_flavor =
        print_config_def.get("gcode_flavor")
            ->get_default_value<ConfigOption>()->serialize();
    REQUIRE(flavor->has_enum_value(valid_flavor));

}

TEST_CASE("Deep print utility tables select bounded nozzle defaults",
          "[Config][CurrentDeep]")
{
    set_resources_dir(repository_resources());
    DynamicPrintConfig config = deep_defaults();
    config.set("printer_model", "Bambu Lab H2D");
    REQUIRE(multi_nozzle_retraction_length(
                config, 0.2, etDirectDrive, 8.) == Approx(0.4));
    REQUIRE(multi_nozzle_retraction_length(
                config, 0.8, etDirectDrive, 8.) == Approx(3.0));
    REQUIRE(multi_nozzle_retraction_length(
                config, 1.0, etDirectDrive, 8.) == Approx(8.0));
    REQUIRE(multi_nozzle_wall_loops(config, 0.2, 9) == 4);
    REQUIRE(multi_nozzle_top_shell_layers(config, 0.6, 9) == 3);
    REQUIRE(multi_nozzle_prime_tower_line_width(config, 0.4, 1.2) ==
            Approx(0.8));
    REQUIRE(multi_nozzle_prime_tower_ramming_line_width(
                config, 0.6, 0.7) ==
            Approx(0.));
    REQUIRE(is_multi_nozzle_auto_option("wall_loops#2"));
    REQUIRE_FALSE(is_multi_nozzle_auto_option("outer_wall_speed"));

    REQUIRE(has_authoritative_per_slot_nozzle_diameters(
                true, {}, {0.4}) == true);
    REQUIRE(has_authoritative_per_slot_nozzle_diameters(
                false, {2}, {0.4, 0.6}) == true);
    REQUIRE_FALSE(has_authoritative_per_slot_nozzle_diameters(
        false, {2}, {0.4}));
    REQUIRE_FALSE(has_authoritative_per_slot_nozzle_diameters(
        false, {2}, {}));

    REQUIRE(get_extruder_variant_string(etDirectDrive, nvtHighFlow) ==
            "Direct Drive High Flow");
    REQUIRE(get_extruder_variant_string(
                static_cast<ExtruderType>(9), nvtStandard)
                .empty());
    REQUIRE(get_extruder_variant_string(
                etDirectDrive, static_cast<NozzleVolumeType>(99))
                .empty());
    REQUIRE(get_nozzle_volume_type_string(nvtTPU285) == "TPU285");
    REQUIRE(get_nozzle_volume_type_string(
                static_cast<NozzleVolumeType>(99))
                .empty());
}

TEST_CASE("Deep print utilities parse and round trip AMS and nozzle maps",
          "[Config][CurrentDeep]")
{
    REQUIRE(get_ams_type_name(static_cast<int>(AmsTimeType::Ams)) == "AMS");
    REQUIRE(get_ams_type_display_name(
                static_cast<int>(AmsTimeType::N3SF)) == "AMS 2 Pro/AMS HT");
    REQUIRE(get_ams_type_name(99).empty());
    REQUIRE(get_ams_load_time_key(static_cast<int>(AmsTimeType::AmsLite)) ==
            "ams_filament_load_time_ams_lite");
    REQUIRE(get_ams_unload_time_key(static_cast<int>(AmsTimeType::N3SF)) ==
            "ams_filament_unload_time_n3f_s");
    REQUIRE(get_ams_unload_time_key(99).empty());
    REQUIRE((get_supported_ams_time_types(
                 {"AMS", "unknown", "AMS", "N3F_S"}) ==
             std::vector<int>{static_cast<int>(AmsTimeType::Ams),
                              static_cast<int>(AmsTimeType::N3SF)}));

    DynamicPrintConfig config = deep_defaults();
    config.set("ams_filament_load_time_ams", 12.5);
    config.set("ams_filament_unload_time_n3f_s", 7.25);
    const auto loads = get_ams_load_times(config);
    const auto unloads = get_ams_unload_times(config);
    REQUIRE(loads.at(static_cast<int>(AmsTimeType::Ams)) ==
            Approx(12.5));
    REQUIRE(loads.at(0) == 0.);
    REQUIRE(unloads.at(static_cast<int>(AmsTimeType::N3SF)) ==
            Approx(7.25));

    const std::vector<std::map<int, int>> ams_counts{
        {{1, 4}, {3, 2}}, {}, {{2, 1}}};
    REQUIRE(get_extruder_ams_count(
                save_extruder_ams_count_to_string(ams_counts)) == ams_counts);

    const auto nozzle_stats =
        get_extruder_nozzle_stats({"Standard#2|Unknown#1", "bad"});
    REQUIRE(nozzle_stats.at(0).at(nvtStandard) == 3);
    REQUIRE(nozzle_stats.at(1).empty());
    REQUIRE(save_extruder_nozzle_stats_to_string(nozzle_stats) ==
            (std::vector<std::string>{"Standard#3", ""}));
    REQUIRE(nozzle_volume_type_from_string("High Flow") == nvtHighFlow);
    REQUIRE(nozzle_volume_type_from_string("future") == nvtStandard);
}

TEST_CASE("Deep print config nozzle indexes and defaults are direct",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    config.option_throw<ConfigOptionFloatsNullable>("nozzle_diameter")->values =
        {0.4, 0.6};
    config.option_throw<ConfigOptionIntsNullable>(
              "extruder_max_nozzle_count")->values = {2, 1};
    config.set_deserialize_strict(
        "default_nozzle_volume_type", "Standard,High Flow,High Flow");

    REQUIRE(get_default_nozzle_volume_type(config, 0, 0) == nvtStandard);
    REQUIRE(get_default_nozzle_volume_type(config, 0, 1) == nvtHighFlow);
    REQUIRE(get_default_nozzle_volume_type(config, 0, 2) == nvtStandard);
    REQUIRE(get_extruder_default_nozzle_volume_type(config, 0) == nvtHybrid);
    REQUIRE(get_extruder_default_nozzle_volume_type(config, 1) ==
            nvtHighFlow);

    config.set_deserialize_strict(
        "extruder_variant_list",
        "\"Direct Drive Standard,Direct Drive High Flow\";"
        "\"Bowden Standard\"");
    config.set_deserialize_strict(
        "extruder_type", "Direct Drive,Bowden");
    const auto direct = get_extruder_supported_nozzle_volume_types(config, 0);
    REQUIRE(direct.count(nvtStandard) == 1);
    REQUIRE(direct.count(nvtHighFlow) == 1);
    REQUIRE(get_extruder_supported_nozzle_volume_types(config, 9).empty());

    REQUIRE(convert_to_nvt_type("Direct Drive High Flow") == nvtHighFlow);
    REQUIRE(convert_to_nvt_type("not a variant") == nvtHybrid);
    REQUIRE(is_nozzle_printable_for_filament(
        nvtHighFlow, {"Direct Drive High Flow"}, true));
    REQUIRE_FALSE(is_nozzle_printable_for_filament(
        nvtStandard, {"Direct Drive High Flow"}, true));
    REQUIRE(is_nozzle_printable_for_filament(
        nvtStandard, {"Direct Drive High Flow"}, false));
    REQUIRE(is_nozzle_printable_for_filament(
        nvtStandard, {"Direct Drive TPU 2.85"}, false));

    const std::vector<std::string> variants{
        "Direct Drive Standard", "Direct Drive High Flow"};
    REQUIRE(get_config_index_base(
                nvtHighFlow, etDirectDrive, 3, variants, {2, 3}) == 1);
    REQUIRE(get_config_index_base(
                nvtTPU285, etDirectDrive, 2, variants, {2, 3}) == 0);
    REQUIRE(get_config_index_base(
                nvtTPU285, etDirectDrive, 99, variants, {2, 3}) == 0);
}

TEST_CASE("Deep dynamic print direct methods report variant sized values",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    config.option_throw<ConfigOptionStrings>("printer_extruder_variant")
        ->values = {"a", "b", "c"};
    config.option_throw<ConfigOptionStrings>("filament_extruder_variant")
        ->values = {"a", "b"};
    config.option_throw<ConfigOptionStrings>("print_extruder_variant")
        ->values = {"a", "b", "c", "d"};

    REQUIRE(config.get_parameter_size("retraction_length", 9) == 3);
    REQUIRE(config.get_parameter_size("machine_max_speed_x", 9) == 6);
    REQUIRE(config.get_parameter_size("filament_flow_ratio", 9) == 2);
    REQUIRE(config.get_parameter_size("outer_wall_speed", 9) == 4);
    REQUIRE(config.get_parameter_size("not_variant_sized", 9) == 9);

    config.option_throw<ConfigOptionFloatsNullable>("nozzle_diameter")->values =
        {0.4, 0.6};
    config.set_deserialize_strict(
        "extruder_type", "Direct Drive,Bowden");
    config.set_deserialize_strict(
        "nozzle_volume_type", "Standard,Standard");
    REQUIRE(config.is_using_different_extruders());
    config.set_deserialize_strict(
        "extruder_type", "Direct Drive,Direct Drive");
    REQUIRE_FALSE(config.is_using_different_extruders());

    config.set_key_value("extruder_variant_list",
        new ConfigOptionStrings{
            "Direct Drive Standard", "Direct Drive Standard"});
    int extruder_count = 0;
    REQUIRE_FALSE(config.support_different_extruders(extruder_count));
    REQUIRE(extruder_count == 2);
    config.option_throw<ConfigOptionStrings>("extruder_variant_list")
        ->values[1] = "Direct Drive High Flow";
    REQUIRE(config.support_different_extruders(extruder_count));

    config.option_throw<ConfigOptionStrings>("filament_type")->values =
        {"PLA", "PA", "ABS"};
    config.set_key_value("filament_id",
        new ConfigOptionStrings{"GFS00", "GFS01", "custom"});
    config.option_throw<ConfigOptionBools>("filament_is_support")->values =
        {1, 1, 1};
    std::string displayed;
    REQUIRE(config.get_filament_type(displayed, 0) == "PLA-S");
    REQUIRE(displayed == "Sup.PLA");
    REQUIRE(config.get_filament_type(displayed, 1) == "PA-S");
    REQUIRE(displayed == "Sup.PA");
    REQUIRE(config.get_filament_type(displayed, 2) == "ABS");
    REQUIRE(displayed == "ABS");
}

TEST_CASE("Deep print configuration geometry gates handle direct modes",
          "[Config][CurrentDeep]")
{
    DynamicPrintConfig config = deep_defaults();
    REQUIRE(min_object_distance(config) == Approx(6.));
    config.set_deserialize_strict("print_sequence", "by object");
    config.set("extruder_clearance_max_radius", 9.);
    REQUIRE(min_object_distance(config) == Approx(9.));

    config.set_deserialize_strict("skirt_loops", "0");
    config.option_throw<ConfigOptionEnumGeneric>("draft_shield")
        ->setInt(dsDisabled);
    REQUIRE_FALSE(has_skirt(config));
    config.option_throw<ConfigOptionEnumGeneric>("draft_shield")
        ->setInt(dsLimited);
    REQUIRE(has_skirt(config));
    config.option_throw<ConfigOptionEnumGeneric>("draft_shield")
        ->setInt(dsDisabled);
    config.set_deserialize_strict("skirt_loops", "1");
    REQUIRE(has_skirt(config));
    config.set_deserialize_strict("skirt_height", "0");
    REQUIRE_FALSE(has_skirt(config));

    config.set_deserialize_strict("multi_nozzle_diameter_mode", "1");
    config.option<ConfigOptionFloats>("extruder_nozzle_diameter", true)->values =
        {0.4, 0.6};
    config.option<ConfigOptionInts>("extruder_nozzle_count", true)->values =
        {2};
    config.option<ConfigOptionBool>("handle_hotend_as_extruder", true)->value =
        false;
    config.option_throw<ConfigOptionFloatsNullable>("nozzle_diameter")->values =
        {0.4, 0.6};
    REQUIRE(has_multiple_configured_nozzle_diameters(config));
    REQUIRE(primary_nozzle_diameter(config) == Approx(0.4));
    REQUIRE(layer_grid_nozzle_diameter(config) == Approx(0.2));
    REQUIRE(layer_grid_subdivision(config) == 2);
    config.set_deserialize_strict("multi_nozzle_diameter_mode", "0");
    REQUIRE(layer_grid_nozzle_diameter(config) == Approx(0.4));
    REQUIRE(layer_grid_subdivision(config) == 1);
}
