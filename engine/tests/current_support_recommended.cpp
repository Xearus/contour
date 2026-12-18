#include <catch2/catch.hpp>

#include <string>

#include "libslic3r/SupportRecommendedParams.hpp"
#include "libslic3r/Utils.hpp"

using namespace Slic3r;

namespace {

std::string repository_resources()
{
    const std::string file(__FILE__);
    const std::string suffix =
        "/engine/tests/current_support_recommended.cpp";
    const size_t absolute_pos = file.rfind(suffix);
    if (absolute_pos != std::string::npos)
        return file.substr(0, absolute_pos) + "/resources";
    REQUIRE(file == "engine/tests/current_support_recommended.cpp");
    return "resources";
}

SupportMaterialProperties material(std::string name, std::string type,
                                   bool soluble = false, bool support = false)
{
    return {std::move(name), std::move(type), soluble, support};
}

} // namespace

TEST_CASE("Current support recommendations resolve JSON and built-in rules",
          "[Support][Recommended][Current]")
{
    set_resources_dir(repository_resources());
    load_support_recommended_params();

    CHECK(support_recommended_material_name("Bambu Support @BBL X2D") ==
          "Bambu Support");
    CHECK(support_recommended_material_name("PLA") == "PLA");

    const SupportMaterialCombination pva =
        evaluate_support_material_combination(
            material("Bambu PVA", "PVA", true),
            material("Generic PLA", "PLA"), "Bambu Lab X2D");
    REQUIRE(pva.recommended_params != nullptr);
    CHECK(pva.recommended_params->params.get<bool>("enable_support") ==
          std::optional<bool>{true});
    CHECK(pva.recommended_params->params.get<double>(
              "support_bottom_z_distance") == std::optional<double>{0.});
    CHECK(pva.use_as_support_base);
    CHECK(pva.zero_top);
    CHECK(pva.zero_bottom);

    const SupportMaterialCombination named =
        evaluate_support_material_combination(
            material("Bambu Support For PLA/PETG", "SUPPORT", false, true),
            material("Generic PLA", "PLA"), "Bambu Lab X2D");
    REQUIRE(named.recommended_params != nullptr);
    CHECK(named.recommended_params->priority == 3);
    CHECK(named.recommended_params->model_material_type == "type");
    CHECK(named.recommended_params->support_material_type == "name");
    CHECK(named.recommended_params->params.get<std::string>(
              "support_type") == std::optional<std::string>{"tree(auto)"});
    CHECK_FALSE(named.use_as_support_base);

    const SupportMaterialCombination default_pva =
        evaluate_support_material_combination(
            material("Bambu PVA", "PVA", true),
            material("Generic PLA", "PLA"), "");
    REQUIRE(default_pva.recommended_params != nullptr);
    CHECK(default_pva.zero_top);
    CHECK(default_pva.zero_bottom);
    CHECK(default_pva.use_as_support_base);

    const SupportMaterialCombination pla_for_tpu =
        evaluate_support_material_combination(
            material("PLA", "PLA"), material("TPU", "TPU-AMS"), "");
    REQUIRE(pla_for_tpu.recommended_params != nullptr);
    CHECK(pla_for_tpu.use_as_support_base);
    CHECK(is_tpu_filament_type("TPU"));
    CHECK(is_tpu_filament_type("TPU-AMS"));
    CHECK_FALSE(is_tpu_filament_type("TPU 95A"));
    CHECK(unsuitable_as_support_base("PLA", "TPU"));
    CHECK(unsuitable_as_support_base("PETG", "PLA"));
    CHECK_FALSE(unsuitable_as_support_base("PVA", "PLA"));

    REQUIRE(evaluate_support_material_combination(
                material("PETG", "PETG"), material("PLA", "PLA"), "")
                .recommended_params);
    REQUIRE(evaluate_support_material_combination(
                material("PLA", "PLA"), material("PETG", "PETG"), "")
                .recommended_params);
    CHECK_FALSE(evaluate_support_material_combination(
                    material("ABS", "ABS"), material("ASA", "ASA"), "")
                    .recommended_params);
}

TEST_CASE("Current support parameter variants retain typed values",
          "[Support][Recommended][Current]")
{
    FilamentCombinationParams params;
    params.params["number"] = 2.5;
    params.params["enabled"] = true;
    params.params["name"] = std::string("tree(auto)");
    params.params["array"] = std::vector<double>{1., 2.};

    REQUIRE(params.hasRecommendedParams());
    CHECK(params.get<double>("number") == std::optional<double>{2.5});
    CHECK(params.get<bool>("enabled") == std::optional<bool>{true});
    CHECK(params.get<std::string>("name") ==
          std::optional<std::string>{"tree(auto)"});
    CHECK(params.get<std::vector<double>>("array") ==
          std::optional<std::vector<double>>{{1., 2.}});
    CHECK_FALSE(params.get<double>("missing"));
    CHECK_FALSE(params.get<double>("name"));
}
