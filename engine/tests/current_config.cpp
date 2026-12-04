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
