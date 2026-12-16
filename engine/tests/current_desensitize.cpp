#include <catch2/catch.hpp>

#include <string>

#include "libslic3r/Desensitize.hpp"
#include "libslic3r/LogKeys.hpp"
#include "nlohmann/json.hpp"

using namespace Slic3r;

TEST_CASE("Current public redaction masks direct sensitive values",
          "[Log][Redaction][Current]")
{
    CHECK(Desensitize::dev_id("123456") == "123456");
    CHECK(Desensitize::dev_id("ABCDEFGHIJ") == "ABC****HIJ");
    CHECK(Desensitize::dev_ip("192.168.4.25") == "***.***.4.25");
    CHECK(Desensitize::dev_ip("invalid") == "invalid");
    CHECK(Desensitize::dev_name("A") == "*");
    CHECK(Desensitize::dev_name("AB") == "*B");
    CHECK(Desensitize::dev_name("ABC") == "*BC");
    CHECK(Desensitize::dev_name("Printer") == "****ter");
    CHECK(Desensitize::user_id("12") == "******");
    CHECK(Desensitize::user_id("123456") == "****56");
    CHECK(Desensitize::mask_all("secret") == "******");

    REQUIRE(Desensitize::mask_by_key(log_key::token, "secret"));
    CHECK(*Desensitize::mask_by_key(log_key::token, "secret") == "******");
    CHECK_FALSE(Desensitize::mask_by_key(log_key::job_id, "job"));
}

TEST_CASE("Current JSON redaction recursively removes sensitive fields",
          "[Log][Redaction][JSON][Current]")
{
    nlohmann::json input = {
        {"dev_id", "ABCDEFGHIJ"},
        {"printer_sn_extra", "ABCDEFGHIJ"},
        {"dev_name_extra", "Printer"},
        {"ip", "192.168.4.25"},
        {"user_id", 123456},
        {"passwd_extra", "secret"},
        {"access_code_extra", "1234"},
        {"callback_url", "https://example.invalid"},
        {"channel_name", "ABCDEFGHIJ_main"},
        {"ttcode_enc_extra", "encrypted"},
        {"authkey_extra", "auth"},
        {"uid", "123456"},
        {"region_extra", "private"},
        {"token_extra", "token"},
        {"modelId", "X1C"},
        {"model_id", "X1C"},
        {"visible", "kept"},
        {"nested", {{"dev_name", "Printer"}}},
        {"array", {
            {{"dev_ip", "10.20.30.40"}},
            R"({"token":"embedded"})",
            "not json"
        }}
    };

    const nlohmann::json output =
        nlohmann::json::parse(Desensitize::json_log(input, -1));
    CHECK(output["dev_id"] == "ABC****HIJ");
    CHECK(output["printer_sn_extra"] == "ABC****HIJ");
    CHECK(output["dev_name_extra"] == "****ter");
    CHECK(output["ip"] == "***.***.4.25");
    CHECK(output["user_id"] == "****56");
    CHECK(output["passwd_extra"] == "******");
    CHECK(output["access_code_extra"] == "******");
    CHECK(output["callback_url"] == "******");
    CHECK(output["channel_name"] == "ABC****HIJ_main");
    CHECK(output["ttcode_enc_extra"] == "******");
    CHECK(output["authkey_extra"] == "******");
    CHECK(output["uid"] == "****56");
    CHECK(output["region_extra"] == "******");
    CHECK(output["token_extra"] == "******");
    CHECK(output["modelId"] == "******");
    CHECK(output["model_id"] == "******");
    CHECK(output["visible"] == "kept");
    CHECK(output["nested"]["dev_name"] == "****ter");
    CHECK(output["array"][0]["dev_ip"] == "***.***.30.40");
    const std::string embedded = output["array"][1];
    CHECK(embedded.find("embedded") == std::string::npos);
    CHECK(embedded.find("******") != std::string::npos);
    CHECK(output["array"][2] == "not json");
}
