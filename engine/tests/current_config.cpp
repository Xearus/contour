#include <catch2/catch.hpp>

#include "libslic3r/PlaceholderParser.hpp"
#include "libslic3r/PrintConfig.hpp"

using namespace Slic3r;

static DynamicPrintConfig current_defaults()
{
    DynamicPrintConfig config;
    config.apply(FullPrintConfig::defaults());
    return config;
}

TEST_CASE("Current full config exposes active print and boolean options", "[Config][Current]")
{
    DynamicPrintConfig config = current_defaults();

    REQUIRE(config.has("wall_loops"));
    REQUIRE(config.has("enable_support"));
    REQUIRE(config.has("outer_wall_line_width"));

    REQUIRE_NOTHROW(config.set_deserialize_strict("wall_loops", "3"));
    REQUIRE(config.opt_int("wall_loops") == 3);
    REQUIRE_NOTHROW(config.set("enable_support", true));
    REQUIRE(config.opt_bool("enable_support"));
}

TEST_CASE("Current config validation rejects invalid wall loops", "[Config][Current]")
{
    DynamicPrintConfig config = current_defaults();
    config.set("wall_loops", -1);

    const auto errors = config.validate();
    REQUIRE(errors.find("wall_loops") != errors.end());
}

TEST_CASE("Placeholder parser reads current Bambu option names", "[PlaceholderParser][Current]")
{
    DynamicPrintConfig config = current_defaults();
    config.set_deserialize_strict("wall_loops", "3");
    config.set("enable_support", true);

    PlaceholderParser parser;
    REQUIRE_NOTHROW(parser.apply_config(config));
    parser.set("selected_wall", 2);

    REQUIRE(parser.process("{wall_loops}") == "3");
    REQUIRE(parser.process("{selected_wall + 1}") == "3");
    REQUIRE(parser.process("{enable_support}") == "true");
}

TEST_CASE("Current config setters preserve Bambu option types", "[Config][Current]")
{
    DynamicPrintConfig config = current_defaults();

    REQUIRE_THROWS_AS(config.set("enable_support", "not-a-bool"), BadOptionTypeException);
    REQUIRE_THROWS_AS(config.set("wall_loops", 2.5), BadOptionTypeException);
    REQUIRE_THROWS_AS(config.set("unknown_contour_option", true), UnknownOptionException);

    REQUIRE_NOTHROW(config.set_deserialize_strict("outer_wall_speed", "12.5"));
    REQUIRE(config.option<ConfigOptionFloats>("outer_wall_speed")->get_at(0) ==
            Approx(12.5));
    REQUIRE_NOTHROW(config.set("machine_start_gcode", "G28\n"));
    REQUIRE(config.option<ConfigOptionString>("machine_start_gcode")->value == "G28\n");
}

TEST_CASE("Current skirt distance responds to loop count and line width", "[Config][Current]")
{
    DynamicPrintConfig config = current_defaults();
    config.set("skirt_distance", 2.0);
    config.set("skirt_loops", 2);
    config.set("initial_layer_line_width", 0.4);
    config.set_deserialize_strict("draft_shield", "disabled");
    config.set("skirt_per_object", true);

    const double two_loops = get_real_skirt_dist(config);
    config.set("skirt_loops", 3);
    const double three_loops = get_real_skirt_dist(config);
    REQUIRE(three_loops > two_loops);
    REQUIRE(two_loops > 2.0);

    config.set("skirt_loops", 0);
    REQUIRE(get_real_skirt_dist(config) == 0.0);
}

TEST_CASE("Every current print option round-trips through its string form",
          "[Config][Current]")
{
    DynamicPrintConfig source = current_defaults();
    size_t checked = 0;
    for (const std::string &key : source.keys()) {
        const ConfigOption *option = source.option(key);
        REQUIRE(option != nullptr);
        DynamicPrintConfig restored = current_defaults();
        const std::string serialized = option->serialize();
        INFO(key);
        REQUIRE_NOTHROW(restored.set_deserialize_strict(key, serialized));
        REQUIRE(restored.option(key)->serialize() == serialized);
        ++checked;
    }
    REQUIRE(checked > 500);
}
