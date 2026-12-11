#include <catch2/catch.hpp>

#include "libslic3r/PlaceholderParser.hpp"

using namespace Slic3r;

TEST_CASE("Current placeholders process values overrides and environment",
          "[Placeholder][Current]")
{
    DynamicConfig external;
    external.set_key_value("external_text", new ConfigOptionString("outside"));
    PlaceholderParser parser(&external);
    parser.set("layer_height", 0.2);
    parser.set("enabled", true);
    parser.set("count", 3);
    parser.set("materials", std::vector<std::string>{"PLA", "PETG"});

    CHECK(parser.process("{layer_height}") == "0.2");
    CHECK(parser.process("{count + 2}") == "5");
    CHECK(PlaceholderParser::evaluate_boolean_expression(
        "enabled and count == 3", parser.config()));
    CHECK(parser.process("{materials[1]}") == "PETG");
    CHECK(parser.process("{external_text}") == "outside");

    DynamicConfig override;
    override.set_key_value("layer_height", new ConfigOptionFloat(0.35));
    CHECK(parser.process("{layer_height}", 0, &override) == "0.35");

    parser.apply_env_variables();
    CHECK(parser.option("layer_height") != nullptr);
    CHECK(parser.external_config() == &external);
}

TEST_CASE("Current placeholders apply and diff print configuration changes",
          "[Placeholder][Config][Current]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    PlaceholderParser parser;
    REQUIRE(parser.apply_config(config));
    CHECK_FALSE(parser.apply_config(config));
    const std::vector<std::string> initial = parser.config_diff(config);
    CHECK(initial.empty());

    DynamicPrintConfig changed = config;
    changed.set("layer_height", 0.31);
    CHECK(parser.config_diff(changed) ==
          std::vector<std::string>{"layer_height"});
    parser.apply_only(changed, {"layer_height"});
    CHECK(parser.process("{layer_height}") == "0.31");
    CHECK(parser.config_diff(changed).empty());

    parser.clear_config();
    CHECK(parser.config().empty());
}

TEST_CASE("Current placeholder boolean evaluation supports numeric and logical syntax",
          "[Placeholder][Expression][Current]")
{
    DynamicConfig config;
    config.set_key_value("a", new ConfigOptionInt(2));
    config.set_key_value("b", new ConfigOptionInt(5));
    config.set_key_value("enabled", new ConfigOptionBool(true));
    CHECK(PlaceholderParser::evaluate_boolean_expression(
        "enabled and a * 2 == 4 and b > a", config));
    CHECK_FALSE(PlaceholderParser::evaluate_boolean_expression(
        "enabled and b < a", config));

    PlaceholderParser::update_timestamp(config);
    CHECK(config.has("timestamp"));
    CHECK(config.has("year"));
    CHECK(config.opt_int("year") > 2000);
}

TEST_CASE("Current placeholders report invalid syntax deterministically",
          "[Placeholder][Errors][Current]")
{
    PlaceholderParser parser;
    CHECK_THROWS(parser.process("{"));
    CHECK_THROWS(parser.process("{1 / 0}"));
}
