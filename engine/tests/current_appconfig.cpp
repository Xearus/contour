#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Thread.hpp"
#include "libslic3r/Utils.hpp"

using namespace Slic3r;

namespace {

class AppDataDirectory {
public:
    explicit AppDataDirectory(const std::string &case_name)
        : m_previous(Slic3r::data_dir()),
          m_path(boost::filesystem::current_path() /
                 (".contour-current-appconfig-" + case_name))
    {
        boost::filesystem::remove_all(m_path);
        boost::filesystem::create_directories(m_path);
        Slic3r::set_data_dir(m_path.string());
        save_main_thread_id();
    }

    AppDataDirectory(const AppDataDirectory &) = delete;
    AppDataDirectory &operator=(const AppDataDirectory &) = delete;

    ~AppDataDirectory()
    {
        Slic3r::set_data_dir(m_previous);
        boost::system::error_code ignored;
        boost::filesystem::remove_all(m_path, ignored);
    }

    const boost::filesystem::path &path() const { return m_path; }

private:
    std::string m_previous;
    boost::filesystem::path m_path;
};

void write_text(const boost::filesystem::path &path, const std::string &text)
{
    boost::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path.string());
    REQUIRE(stream.is_open());
    stream << text;
    REQUIRE(stream.good());
}

json read_json(const boost::filesystem::path &path)
{
    std::ifstream stream(path.string());
    REQUIRE(stream.is_open());
    return json::parse(stream);
}

void require_presets_exact(const AppConfig &config)
{
    REQUIRE(config.get("presets", "process") == "Fine process");
    REQUIRE(config.get("presets", "filament") == "PLA Basic");
    REQUIRE(config.get("presets", "filament_01") == "PLA-CF");
    REQUIRE(config.get("presets", "machine") == "X1 Carbon");
    REQUIRE(config.get("presets", "physical_printer") == "Workshop printer");
    REQUIRE(config.get("presets", "custom_key") == "kept");
}

} // namespace

TEST_CASE("AppConfig exposes exact scalar string and boolean values",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.set("scale", "17.250");
    config.set("name", "Contour");
    config.set_bool("enabled", true);
    config.set("app", "disabled", false);

    REQUIRE(config.get("scale") == "17.250");
    REQUIRE(config.get("name") == "Contour");
    REQUIRE(config.get("enabled") == "true");
    REQUIRE(config.get("disabled") == "false");
    REQUIRE(config.get_bool("enabled"));
    REQUIRE_FALSE(config.get_bool("disabled"));
    REQUIRE_FALSE(config.get_bool("scale"));
    REQUIRE(config.has("scale"));

    std::string output = "unchanged";
    REQUIRE(config.get("app", "scale", output));
    REQUIRE(output == "17.250");
    REQUIRE_FALSE(config.get("app", "missing", output));
    REQUIRE(output.empty());
}

TEST_CASE("AppConfig add overwrite and remove operations preserve absence semantics",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.set("custom", "key", std::string("first"));
    REQUIRE(config.get("custom", "key") == "first");

    config.set("custom", "key", std::string("second"));
    REQUIRE(config.get("custom", "key") == "second");
    REQUIRE(config.has("custom", "key"));

    config.erase("custom", "key");
    REQUIRE_FALSE(config.has("custom", "key"));
    REQUIRE(config.get("custom", "key").empty());
    REQUIRE(config.get_section("custom").empty());

    config.set("custom", "empty", std::string());
    REQUIRE_FALSE(config.has("custom", "empty"));
    REQUIRE(config.get("custom", "empty").empty());
}

TEST_CASE("AppConfig section operations are exact",
          "[AppConfig][Current]")
{
    AppConfig config;
    const std::map<std::string, std::string> data{
        {"alpha", "1"}, {"beta", "two words"}, {"flag", "true"}};

    config.set_section("section-a", data);
    REQUIRE(config.has_section("section-a"));
    REQUIRE(config.get_section("section-a") == data);

    config.set_str("section-a", "beta", "overwritten");
    REQUIRE(config.get("section-a", "beta") == "overwritten");
    config.clear_section("section-a");
    REQUIRE(config.has_section("section-a"));
    REQUIRE(config.get_section("section-a").empty());

    config.set_section("section-a", data);
    config.set_section("section-b", data);
    REQUIRE(config.get_section("section-a") == data);
    REQUIRE(config.get_section("section-b") == data);
}

TEST_CASE("AppConfig defaults reset missing keys without replacing configured values",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.set("units", "7");
    config.erase("app", "single_instance");
    config.set_defaults();
    REQUIRE(config.get("units") == "7");
    REQUIRE(config.get("single_instance") == "false");

    config.set("custom_only", "value");
    config.reset();
    REQUIRE(config.get("custom_only").empty());
    REQUIRE(config.get("single_instance") == "false");
    REQUIRE(config.get("use_perspective_camera") == "true");
    REQUIRE_FALSE(config.get("slicer_uuid").empty());
}

TEST_CASE("AppConfig stores filament preset and color vectors exactly",
          "[AppConfig][Current]")
{
    AppConfig config;
    const std::vector<std::string> presets{"PLA", "PETG", "PLA"};
    const std::vector<std::string> colors{"#FF0000", "#00FF00"};
    config.set_filament_presets(presets);
    config.set_filament_colors(colors);

    REQUIRE(config.get_filament_presets() == presets);
    REQUIRE(config.get_filament_colors() == colors);

    config.set_filament_presets({});
    config.set_filament_colors({});
    REQUIRE(config.get_filament_presets().empty());
    REQUIRE(config.get_filament_colors().empty());
}

TEST_CASE("AppConfig records recent projects and directory history in order",
          "[AppConfig][Current]")
{
    AppConfig config;
    const std::vector<std::string> projects{
        "/projects/zebra.3mf", "/projects/alpha.3mf", "/projects/repeat.3mf"};
    config.set_recent_projects(projects);
    REQUIRE(config.get_recent_projects() == projects);

    config.update_config_dir("/settings");
    REQUIRE(config.get_last_dir() == "/settings");
    config.update_skein_dir("/models");
    REQUIRE(config.get_last_dir() == "/models");
    config.update_last_output_dir("/exports");
    REQUIRE(config.get_last_output_dir("/fallback") == "/exports");

    config.erase("recent", "last_opened_folder");
    REQUIRE(config.get_last_dir() == "/settings");
    config.erase("app", "last_export_path");
    REQUIRE(config.get_last_output_dir("/fallback") == "/fallback");
}

TEST_CASE("AppConfig manages preset selections and leaves custom keys intact",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.set("presets", "process", std::string("Fine process"));
    config.set("presets", "filament", std::string("PLA"));
    config.set("presets", "filament_01", std::string("PETG"));
    config.set("presets", "sla_print", std::string("SLA process"));
    config.set("presets", "sla_material", std::string("Resin"));
    config.set("presets", "machine", std::string("Printer"));
    config.set("presets", "physical_printer", std::string("Physical"));
    config.set("presets", "custom_key", std::string("kept"));

    config.reset_selections();
    REQUIRE(config.get("presets", "process").empty());
    REQUIRE(config.get("presets", "filament").empty());
    REQUIRE(config.get("presets", "sla_print").empty());
    REQUIRE(config.get("presets", "sla_material").empty());
    REQUIRE(config.get("presets", "machine").empty());
    REQUIRE(config.get("presets", "physical_printer").empty());
    REQUIRE(config.get("presets", "filament_01") == "PETG");
    REQUIRE(config.get("presets", "custom_key") == "kept");
}

TEST_CASE("AppConfig stores custom colors and nozzle volume types",
          "[AppConfig][Current]")
{
    AppConfig config;
    const std::vector<std::string> colors{"#102030", "#AABBCC", "named"};
    config.save_custom_color_to_config(colors);
    REQUIRE(config.get_custom_color_from_config() == colors);

    config.save_custom_color_to_config({"#FFFFFF"});
    REQUIRE((config.get_custom_color_from_config() ==
             std::vector<std::string>{"#FFFFFF", "#AABBCC", "named"}));
    config.save_custom_color_to_config({});
    REQUIRE((config.get_custom_color_from_config() ==
             std::vector<std::string>{"#FFFFFF", "#AABBCC", "named"}));

    config.save_nozzle_volume_types_to_config("X1", "standard,high-flow");
    config.save_nozzle_volume_types_to_config("P1", "standard");
    config.save_nozzle_volume_types_to_config("X1", "high-flow");
    REQUIRE(config.get_nozzle_volume_types_from_config("X1") == "high-flow");
    REQUIRE(config.get_nozzle_volume_types_from_config("P1") == "standard");
    REQUIRE(config.get_nozzle_volume_types_from_config("missing").empty());
}

TEST_CASE("AppConfig vendor variants support add remove and copy",
          "[AppConfig][Current]")
{
    AppConfig config;
    REQUIRE_FALSE(config.get_variant("Vendor", "Model", "0.4"));
    config.set_variant("Vendor", "Model", "0.4", true);
    config.set_variant("Vendor", "Model", "0.6", true);
    config.set_variant("Vendor", "Model", "0.4", true);
    REQUIRE(config.get_variant("Vendor", "Model", "0.4"));
    REQUIRE(config.get_variant("Vendor", "Model", "0.6"));

    config.set_variant("Vendor", "Model", "0.4", false);
    config.set_variant("Vendor", "Model", "missing", false);
    REQUIRE_FALSE(config.get_variant("Vendor", "Model", "0.4"));
    REQUIRE(config.get_variant("Vendor", "Model", "0.6"));

    AppConfig copied;
    copied.set_vendors(config);
    REQUIRE(copied.vendors() == config.vendors());
}

TEST_CASE("AppConfig mouse device helpers preserve scalar conversions",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.set_mouse_device("SpaceMouse Pro", 12.5, 0.125, 2.5f, 0.25f, 30.75,
                            true, false);

    REQUIRE((config.get_mouse_device_names() ==
             std::vector<std::string>{"SpaceMouse Pro"}));
    double double_value = 0;
    float float_value = 0;
    bool bool_value = false;
    REQUIRE(config.get_mouse_device_translation_speed("SpaceMouse Pro",
                                                      double_value));
    REQUIRE(double_value == 12.5);
    REQUIRE(config.get_mouse_device_translation_deadzone("SpaceMouse Pro",
                                                         double_value));
    REQUIRE(double_value == 0.125);
    REQUIRE(config.get_mouse_device_rotation_speed("SpaceMouse Pro",
                                                   float_value));
    REQUIRE(float_value == 2.5f);
    REQUIRE(config.get_mouse_device_rotation_deadzone("SpaceMouse Pro",
                                                      float_value));
    REQUIRE(float_value == 0.25f);
    REQUIRE(config.get_mouse_device_zoom_speed("SpaceMouse Pro", double_value));
    REQUIRE(double_value == 30.75);
    REQUIRE(config.get_mouse_device_swap_yz("SpaceMouse Pro", bool_value));
    REQUIRE(bool_value);
    REQUIRE(config.get_mouse_device_lock_horizon("SpaceMouse Pro", bool_value));
    REQUIRE_FALSE(bool_value);
    REQUIRE_FALSE(config.get_mouse_device_names().empty());
    REQUIRE_FALSE(config.get_mouse_device_translation_speed(
        "not installed", double_value));
}

TEST_CASE("AppConfig reports missing and malformed files without mutating path",
          "[AppConfig][Current]")
{
    AppDataDirectory temp("invalid");
    AppConfig config;
    const boost::filesystem::path missing = temp.path() / "missing.conf";
    config.set_loading_path(missing.string());

    REQUIRE_FALSE(config.exists());
    REQUIRE(config.load() == "Line break format may be incorrect.");
    REQUIRE(config.loading_path() == missing.string());

    const boost::filesystem::path invalid = temp.path() / "invalid.conf";
    write_text(invalid, "{\"app\":");
    config.set_loading_path(invalid.string());
    REQUIRE_FALSE(config.load().empty());
    REQUIRE(config.loading_path() == invalid.string());
    REQUIRE_FALSE(config.get("slicer_uuid").empty());
}

TEST_CASE("AppConfig loads legacy selection migration and original version",
          "[AppConfig][Current]")
{
    AppDataDirectory temp("legacy");
    const boost::filesystem::path path = temp.path() / "legacy.conf";
    write_text(path,
               "{\"app\":{\"version\":\"1.2.3.4\",\"region\":\"Europe\"},"
               "\"extras\":{\"physical_printer\":\"Old printer\"}}");

    AppConfig config;
    config.set_loading_path(path.string());
    REQUIRE(config.load().empty());
    REQUIRE(config.get("presets", "physical_printer") == "Old printer");
    REQUIRE_FALSE(config.has_section("extras"));
    REQUIRE(config.get("version") == "1.2.3.4");
    REQUIRE(config.orig_version().maj() == 1);
    REQUIRE(config.orig_version().min() == 2);
    REQUIRE(config.orig_version().patch() == 304);
    REQUIRE(config.get_region() == "Europe");
    REQUIRE(config.get_country_code() == "US");
    REQUIRE_FALSE(config.legacy_datadir());
    config.set_legacy_datadir(true);
    REQUIRE(config.legacy_datadir());
}

TEST_CASE("AppConfig save and load round trip all stored config classes exactly",
          "[AppConfig][Current]")
{
    AppDataDirectory temp("roundtrip");
    AppConfig source;
    source.set("text", "spaces and punctuation: !?");
    source.set("scalar", "00123");
    source.set_bool("switch", true);
    source.set("custom", "key", std::string("custom-value"));
    source.set("presets", "process", std::string("Fine process"));
    source.set("presets", "filament", std::string("PLA Basic"));
    source.set("presets", "filament_01", std::string("PLA-CF"));
    source.set("presets", "machine", std::string("X1 Carbon"));
    source.set("presets", "physical_printer", std::string("Workshop printer"));
    source.set("presets", "custom_key", std::string("kept"));
    source.set_filament_presets({"PLA", "PETG"});
    source.set_filament_colors({"#010203", "#FFFFFF"});
    source.set_recent_projects({"/a.3mf", "/b.3mf"});
    source.set_variant("Vendor", "Model", "0.4", true);
    source.set_variant("Vendor", "Model", "0.6", true);
    source.save_custom_color_to_config({"#112233", "#445566"});
    source.save_nozzle_volume_types_to_config("X1", "high-flow");
    source.set("version", "1.2.3.4");

    source.save();
    REQUIRE_FALSE(source.dirty());
    REQUIRE(source.exists());
    REQUIRE(source.config_path() ==
            (temp.path() / (std::string(SLIC3R_APP_KEY) + ".conf")).string());

    AppConfig restored;
    REQUIRE(restored.load().empty());
    REQUIRE_FALSE(restored.dirty());
    REQUIRE(restored.get("text") == source.get("text"));
    REQUIRE(restored.get("scalar") == source.get("scalar"));
    REQUIRE(restored.get_bool("switch"));
    REQUIRE(restored.get("custom", "key") == "custom-value");
    REQUIRE(restored.get_section("recent_projects") ==
            source.get_section("recent_projects"));
    REQUIRE(restored.get_recent_projects() ==
            source.get_recent_projects());
    require_presets_exact(restored);
    REQUIRE(restored.get_filament_presets() ==
            source.get_filament_presets());
    REQUIRE(restored.get_filament_colors() ==
            source.get_filament_colors());
    REQUIRE(restored.vendors() == source.vendors());
    REQUIRE(restored.get_custom_color_from_config() ==
            source.get_custom_color_from_config());
    REQUIRE(restored.get_nozzle_volume_types_from_config("X1") ==
            "high-flow");
    REQUIRE(restored.get("version") == "1.2.3.4");
}

TEST_CASE("AppConfig serializes public JSON types and calibration history exactly",
          "[AppConfig][Current]")
{
    AppDataDirectory temp("serialization");
    AppConfig source;
    source.set_bool("typed_boolean", true);
    source.set("typed_string", "true-ish");
    source.set_filament_presets({"A", "B"});
    source.set("filaments", "PLA", std::string("ignored-value"));

    CaliPresetInfo preset;
    preset.tray_id = 2;
    preset.extruder_id = 1;
    preset.nozzle_volume_type = NozzleVolumeType::nvtStandard;
    preset.bed_type = btPEI;
    preset.nozzle_diameter = 0.5f;
    preset.nozzle_pos_id = 3;
    preset.nozzle_sn = "SN-4";
    preset.filament_id = "filament-id";
    preset.setting_id = "setting-id";
    preset.name = "PLA";

    PrinterCaliInfo calibration;
    calibration.dev_id = "device-id";
    calibration.cali_finished = true;
    calibration.cache_flow_ratio = 0.5f;
    calibration.cache_flow_rate_calibration_type = FINE_CALIBRATION;
    calibration.selected_presets = {preset};
    source.save_printer_cali_infos(calibration);
    source.save();

    const json serialized = read_json(boost::filesystem::path(source.config_path()));
    REQUIRE(serialized["app"]["typed_boolean"].get<bool>());
    REQUIRE(serialized["app"]["typed_string"].get<std::string>() == "true-ish");
    REQUIRE(serialized["app"]["filament_presets"] ==
            json::array({"A", "B"}));
    REQUIRE(serialized["filaments"] == json::array({"PLA"}));
    REQUIRE(serialized["calis"].size() == 1);
    REQUIRE(serialized["calis"][0]["dev_id"] == "device-id");
    REQUIRE(serialized["calis"][0]["cali_finished"] == 1);

    AppConfig restored;
    REQUIRE(restored.load().empty());
    REQUIRE(restored.get_bool("typed_boolean"));
    REQUIRE(restored.get("typed_string") == "true-ish");
    REQUIRE((restored.get_filament_presets() ==
             std::vector<std::string>{"A", "B"}));
    REQUIRE(restored.has("filaments", "PLA"));
    REQUIRE(restored.get_printer_cali_infos().size() == 1);
    const PrinterCaliInfo &restored_calibration =
        restored.get_printer_cali_infos().front();
    REQUIRE(restored_calibration.dev_id == "device-id");
    REQUIRE(restored_calibration.cali_finished);
    REQUIRE(restored_calibration.cache_flow_ratio == 0.5f);
    REQUIRE(restored_calibration.cache_flow_rate_calibration_type ==
            FINE_CALIBRATION);
    REQUIRE(restored_calibration.selected_presets.size() == 1);
    const CaliPresetInfo &restored_preset =
        restored_calibration.selected_presets.front();
    REQUIRE(restored_preset.tray_id == 2);
    REQUIRE(restored_preset.extruder_id == 1);
    REQUIRE(restored_preset.nozzle_volume_type ==
            NozzleVolumeType::nvtStandard);
    REQUIRE(restored_preset.bed_type == btPEI);
    REQUIRE(restored_preset.nozzle_diameter == 0.5f);
    REQUIRE(restored_preset.nozzle_pos_id == 3);
    REQUIRE(restored_preset.nozzle_sn == "SN-4");
    REQUIRE(restored_preset.filament_id == "filament-id");
    REQUIRE(restored_preset.setting_id == "setting-id");
    REQUIRE(restored_preset.name == "PLA");
}
