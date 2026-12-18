#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <map>

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Utils.hpp"

using namespace Slic3r;

namespace {

PresetCollection make_print_collection()
{
    return PresetCollection(Preset::TYPE_PRINT, Preset::print_options(),
                            static_cast<const PrintRegionConfig &>(
                                FullPrintConfig::defaults()));
}

DynamicPrintConfig print_config(const PresetCollection &presets, int wall_loops)
{
    DynamicPrintConfig config = presets.default_preset().config;
    config.set("wall_loops", wall_loops);
    return config;
}

void require_selected(const PresetCollection &presets, const std::string &name,
                      int wall_loops)
{
    REQUIRE(presets.get_selected_preset_name() == name);
    REQUIRE(presets.get_selected_preset().config.has("wall_loops"));
    REQUIRE(presets.get_edited_preset().config.has("wall_loops"));
    REQUIRE(presets.get_selected_preset().config.opt_int("wall_loops") ==
            wall_loops);
    REQUIRE(presets.get_edited_preset().config.opt_int("wall_loops") ==
            wall_loops);
    REQUIRE_FALSE(presets.get_selected_preset().config.keys().empty());
}

struct RemoveTree {
    explicit RemoveTree(boost::filesystem::path path) : path(path) {}
    ~RemoveTree() { boost::filesystem::remove_all(path); }
    boost::filesystem::path path;
};

std::string repository_resources()
{
    const std::string file(__FILE__);
    const std::string suffix = "/engine/tests/current_presets.cpp";
    const size_t absolute_pos = file.rfind(suffix);
    if (absolute_pos != std::string::npos)
        return file.substr(0, absolute_pos) + "/resources";
    return "resources";
}

void load_bundle_presets(PresetBundle &bundle)
{
    set_resources_dir(repository_resources());
    DynamicPrintConfig process = bundle.prints.default_preset().config;
    process.set("wall_loops", 4);
    bundle.prints.load_preset("", "Current Process", std::move(process));

    DynamicPrintConfig filament = bundle.filaments.default_preset().config;
    filament.option<ConfigOptionStrings>("filament_settings_id", true)->values = {
        "Current Filament"};
    bundle.filaments.load_preset("", "Current Filament", std::move(filament));

    DynamicPrintConfig printer = bundle.printers.default_preset().config;
    printer.set("printer_model", "Bambu Lab H2D");
    printer.set("printer_variant", "0.4");
    bundle.printers.load_preset("", "Current Printer", std::move(printer));
    bundle.filament_presets = {"Current Filament"};
}

void write_text(const boost::filesystem::path &path, const std::string &text)
{
    boost::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path.string());
    REQUIRE(stream.is_open());
    stream << text;
    REQUIRE(stream.good());
}

std::string version_json(const std::string &body)
{
    return "{\"version\":\"1.0.0\"," + body + "}";
}

void write_vendor_root(const boost::filesystem::path &root,
                       const std::string &vendor,
                       const std::string &process_list = "[]",
                       const std::string &filament_list = "[]")
{
    write_text(root / (vendor + ".json"),
               "{\"version\":\"1.2.3\",\"name\":\"" + vendor + "\","
               "\"machine_model_list\":[],\"process_list\":" + process_list + ","
               "\"filament_list\":" + filament_list + ",\"machine_list\":[]}");
}

boost::filesystem::path bundled_profiles_path()
{
    return boost::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
           "resources" / "profiles";
}

void require_bundled_anker_files()
{
    const boost::filesystem::path profiles = bundled_profiles_path();
    REQUIRE(boost::filesystem::is_regular_file(profiles / "Anker.json"));
    REQUIRE(boost::filesystem::is_regular_file(
        profiles / "Anker" / "process" / "0.20mm Standard @Anker.json"));
    REQUIRE(boost::filesystem::is_regular_file(
        profiles / "Anker" / "filament" / "Generic PLA @Anker.json"));
    REQUIRE(boost::filesystem::is_regular_file(
        profiles / "Anker" / "machine" / "Anker M5 0.4 nozzle.json"));
}

size_t load_bundled_anker(PresetBundle &bundle)
{
    set_resources_dir(repository_resources());
    require_bundled_anker_files();
    const auto loaded = bundle.load_vendor_configs_from_json(
        bundled_profiles_path().string(), "Anker",
        PresetBundle::LoadConfigBundleAttribute::LoadSystem,
        ForwardCompatibilitySubstitutionRule::Disable);
    REQUIRE(loaded.first.empty());
    return loaded.second;
}

struct ManifestPreset {
    std::string name;
    std::string sub_path;
};

struct VendorManifest {
    std::vector<ManifestPreset> process;
    std::vector<ManifestPreset> filament;
    std::vector<ManifestPreset> machine;
    std::vector<ManifestPreset> models;
};

nlohmann::json read_profile_json(const boost::filesystem::path &path)
{
    REQUIRE(boost::filesystem::is_regular_file(path));
    std::ifstream stream(path.string());
    REQUIRE(stream.is_open());
    nlohmann::json profile;
    REQUIRE_NOTHROW(stream >> profile);
    REQUIRE(profile.is_object());
    return profile;
}

std::vector<ManifestPreset> manifest_presets(
    const nlohmann::json &manifest, const char *category,
    const boost::filesystem::path &vendor_path)
{
    REQUIRE(manifest.contains(category));
    REQUIRE(manifest.at(category).is_array());

    std::vector<ManifestPreset> presets;
    for (const nlohmann::json &entry : manifest.at(category)) {
        REQUIRE(entry.is_object());
        REQUIRE(entry.contains("name"));
        REQUIRE(entry.at("name").is_string());
        REQUIRE(entry.contains("sub_path"));
        REQUIRE(entry.at("sub_path").is_string());
        ManifestPreset preset{entry.at("name").get<std::string>(),
                              entry.at("sub_path").get<std::string>()};
        REQUIRE_FALSE(preset.name.empty());
        REQUIRE_FALSE(preset.sub_path.empty());
        CAPTURE(category, preset.name, preset.sub_path);
        read_profile_json(vendor_path / preset.sub_path);
        presets.push_back(std::move(preset));
    }
    return presets;
}

VendorManifest read_vendor_manifest(const std::string &vendor)
{
    const boost::filesystem::path profiles = bundled_profiles_path();
    const nlohmann::json manifest =
        read_profile_json(profiles / (vendor + ".json"));
    REQUIRE(manifest.contains("name"));
    REQUIRE(manifest.at("name").is_string());
    REQUIRE_FALSE(manifest.at("name").get<std::string>().empty());
    REQUIRE(manifest.contains("version"));
    REQUIRE(manifest.at("version").is_string());

    const boost::filesystem::path vendor_path = profiles / vendor;
    VendorManifest result;
    result.models =
        manifest_presets(manifest, "machine_model_list", vendor_path);
    result.process = manifest_presets(manifest, "process_list", vendor_path);
    result.filament = manifest_presets(manifest, "filament_list", vendor_path);
    result.machine = manifest_presets(manifest, "machine_list", vendor_path);
    return result;
}

bool profile_is_instantiated(const nlohmann::json &profile)
{
    if (!profile.contains("instantiation"))
        return !profile.value("name", std::string()).empty() &&
               profile.value("name", std::string()).find("gcode") ==
                   std::string::npos;
    return profile.at("instantiation") != "false";
}

void require_manifest_presets(
    const std::string &vendor, const char *category,
    const std::vector<ManifestPreset> &expected,
    const PresetCollection &presets, size_t &loaded)
{
    const boost::filesystem::path vendor_path =
        bundled_profiles_path() / vendor;
    for (const ManifestPreset &entry : expected) {
        const nlohmann::json profile =
            read_profile_json(vendor_path / entry.sub_path);
        if (!profile_is_instantiated(profile))
            continue;

        const std::string name = profile.value("name", std::string());
        CAPTURE(vendor, category, entry.sub_path, name);
        REQUIRE_FALSE(name.empty());
        const Preset *preset = presets.find_preset(name);
        REQUIRE(preset != nullptr);
        REQUIRE(preset->is_system);
        REQUIRE(preset->setting_id ==
                profile.value("setting_id", std::string()));

        if (presets.type() == Preset::TYPE_PRINT) {
            REQUIRE(preset->config.has("layer_height"));
            REQUIRE(preset->config.has("wall_loops"));
            REQUIRE(preset->config.has("compatible_printers"));
        } else if (presets.type() == Preset::TYPE_FILAMENT) {
            REQUIRE(preset->config.has("filament_type"));
            REQUIRE(preset->config.has("nozzle_temperature"));
            REQUIRE_FALSE(preset->filament_id.empty());
        } else {
            REQUIRE(presets.type() == Preset::TYPE_PRINTER);
            REQUIRE(preset->config.has("printer_model"));
            REQUIRE(preset->config.has("printer_variant"));
            REQUIRE(preset->config.has("nozzle_diameter"));
        }
        ++loaded;
    }
}

} // namespace

TEST_CASE("Preset collections begin with one selected default preset",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();

    REQUIRE(presets.size() == 1);
    REQUIRE(presets.num_default_presets() == 1);
    REQUIRE(presets.begin() == presets.end());
    REQUIRE(presets.get_selected_idx() == 0);
    REQUIRE(presets.default_preset().is_default);
    require_selected(presets, "Default Setting",
                     presets.default_preset().config.opt_int("wall_loops"));
}

TEST_CASE("Preset collections replace duplicates and fall back for missing names",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();
    const int selected_before = presets.get_selected_preset().config.keys().size();

    presets.load_preset("first", "Named", print_config(presets, 2));
    presets.load_preset("second", "Named", print_config(presets, 7));

    REQUIRE(presets.size() == 2);
    REQUIRE(presets.get_selected_preset_name() == "Named");
    REQUIRE(presets.find_preset("Named")->file == "second");
    REQUIRE(presets.find_preset("Missing") == nullptr);
    REQUIRE(presets.get_selected_preset().config.keys().size() == selected_before);
    require_selected(presets, "Named", 7);

    REQUIRE_FALSE(presets.select_preset_by_name("Missing", false));
    REQUIRE(presets.size() == 2);
    require_selected(presets, "Named", 7);
}

TEST_CASE("Current preset config saves and loads through preset files",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-temp");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetCollection source = make_print_collection();
    source.update_user_presets_directory(root.string(), "process");
    source.get_edited_preset().config.set("wall_loops", 6);
    const boost::optional<Semver> version = Semver::parse("1.0.0");
    REQUIRE(version.is_initialized());
    source.get_edited_preset().version = *version;
    source.save_current_preset("Saved Process");

    const boost::filesystem::path saved_file(
        source.path_for_preset(source.get_selected_preset()));
    REQUIRE(boost::filesystem::is_regular_file(saved_file));
    REQUIRE(saved_file.filename() == "Saved Process.json");
    REQUIRE(source.size() == 2);
    require_selected(source, "Saved Process", 6);

    PresetCollection restored = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    restored.load_presets(root.string(), "process", substitutions,
                          ForwardCompatibilitySubstitutionRule::Enable);
    REQUIRE(restored.size() == 2);
    REQUIRE(substitutions.empty());
    REQUIRE(restored.select_preset_by_name("Saved Process", false));
    require_selected(restored, "Saved Process", 6);
}

TEST_CASE("PresetBundle round-trips current selections and configs in AppConfig",
          "[PresetBundle][Current]")
{
    PresetBundle source;
    load_bundle_presets(source);
    source.project_config.option<ConfigOptionStrings>("filament_colour")
        ->values = {"#123456"};

    AppConfig history;
    source.export_selections(history);
    REQUIRE(history.get("presets", PRESET_PRINT_NAME) == "Current Process");
    REQUIRE(history.get("presets", PRESET_FILAMENT_NAME) == "Current Filament");
    REQUIRE(history.get("presets", PRESET_PRINTER_NAME) == "Current Printer");

    PresetBundle restored;
    load_bundle_presets(restored);
    restored.load_selections(history);

    REQUIRE(restored.prints.size() == 2);
    REQUIRE(restored.filaments.size() == 2);
    REQUIRE(restored.printers.size() == 2);
    require_selected(restored.prints, "Current Process", 4);
    REQUIRE(restored.filaments.get_selected_preset_name() == "Current Filament");
    REQUIRE(restored.filaments.get_edited_preset().config.has(
        "filament_settings_id"));
    REQUIRE(restored.printers.get_selected_preset_name() == "Current Printer");
    REQUIRE(restored.printers.get_edited_preset().config.opt_string(
                "printer_model") == "Bambu Lab H2D");
    REQUIRE(restored.filament_presets ==
            std::vector<std::string>{"Current Filament"});
}

TEST_CASE("Preset inheritance resolves a parent and keeps the child config",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();
    DynamicPrintConfig parent_config = print_config(presets, 2);
    Preset &parent =
        presets.load_preset("", "Parent", std::move(parent_config), false);
    parent.is_system = true;

    DynamicPrintConfig child_config = parent.config;
    child_config.set("wall_loops", 5);
    child_config.option<ConfigOptionString>("inherits", true)->value =
        parent.name;
    presets.load_preset("", "Child", std::move(child_config));
    const Preset *loaded_parent =
        presets.find_preset("Parent", false, true);

    REQUIRE(presets.size() == 3);
    REQUIRE(loaded_parent != nullptr);
    REQUIRE(presets.get_preset_parent(presets.get_selected_preset()) ==
            loaded_parent);
    REQUIRE(presets.get_selected_preset_parent() == loaded_parent);
    REQUIRE(presets.get_preset_base(presets.get_selected_preset()) ==
            loaded_parent);
    REQUIRE(presets.get_selected_preset().config.keys().size() ==
            loaded_parent->config.keys().size());
    require_selected(presets, "Child", 5);
}

TEST_CASE("Compatibility selects a matching preset and honors printer parents",
          "[Preset][Current]")
{
    PresetBundle bundle;

    DynamicPrintConfig matching = bundle.prints.default_preset().config;
    matching.set("wall_loops", 3);
    matching.option<ConfigOptionStrings>("compatible_printers", true)->values =
        {"Printer A"};
    Preset &matching_preset = bundle.prints.load_preset(
        "", "Matching Process", std::move(matching), false);

    DynamicPrintConfig other = bundle.prints.default_preset().config;
    other.set("wall_loops", 8);
    other.option<ConfigOptionStrings>("compatible_printers", true)->values =
        {"Printer B"};
    Preset &other_preset = bundle.prints.load_preset(
        "", "Other Process", std::move(other), true);

    DynamicPrintConfig printer_config = bundle.printers.default_preset().config;
    Preset &printer = bundle.printers.load_preset(
        "", "Printer A", std::move(printer_config), true);
    const PresetWithVendorProfile active =
        bundle.printers.get_preset_with_vendor_profile(printer);

    bundle.prints.update_compatible(
        active, nullptr, PresetSelectCompatibleType::Always);

    REQUIRE(bundle.prints.size() == 3);
    REQUIRE(matching_preset.is_compatible);
    REQUIRE_FALSE(other_preset.is_compatible);
    require_selected(bundle.prints, "Matching Process", 3);

    Preset derived(Preset::TYPE_PRINTER, "Derived Printer");
    derived.config = printer.config;
    derived.inherits() = printer.name;
    REQUIRE(is_compatible_with_printer(
        bundle.prints.get_preset_with_vendor_profile(matching_preset),
        PresetWithVendorProfile(derived, nullptr)));
}

TEST_CASE("PresetBundle initializes independent typed preset collections",
          "[PresetBundle][Current]")
{
    PresetBundle bundle;

    REQUIRE(bundle.vendors.empty());
    REQUIRE(bundle.has_defauls_only());
    REQUIRE(bundle.prints.type() == Preset::TYPE_PRINT);
    REQUIRE(bundle.filaments.type() == Preset::TYPE_FILAMENT);
    REQUIRE(bundle.printers.type() == Preset::TYPE_PRINTER);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.filaments.get_selected_preset_name() == "Default Filament");
    REQUIRE(bundle.printers.get_selected_preset_name() == "Default Printer");
    REQUIRE(bundle.prints.default_preset().config.has("wall_loops"));
    REQUIRE(bundle.filaments.default_preset().config.has(
        "filament_settings_id"));
    REQUIRE(bundle.printers.default_preset().config.has("printer_model"));
}

TEST_CASE("Edited preset changes can be detected and discarded",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();
    const int original = presets.get_selected_preset().config.opt_int("wall_loops");

    presets.get_edited_preset().config.set("wall_loops", original + 3);
    REQUIRE(presets.current_is_dirty());
    REQUIRE(presets.current_dirty_options() ==
            std::vector<std::string>{"wall_loops"});

    presets.discard_current_changes();
    REQUIRE_FALSE(presets.current_is_dirty());
    REQUIRE(presets.get_edited_preset().config.opt_int("wall_loops") == original);
    REQUIRE(presets.get_selected_preset_name() == "Default Setting");
}

TEST_CASE("Saving over a user preset updates it without growing the collection",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-overwrite");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetCollection presets = make_print_collection();
    presets.update_user_presets_directory(root.string(), "process");
    presets.get_edited_preset().config.set("wall_loops", 2);
    presets.save_current_preset("Reusable", true);
    REQUIRE(presets.size() == 2);

    presets.get_edited_preset().config.set("wall_loops", 9);
    presets.save_current_preset("Reusable");

    REQUIRE(presets.size() == 2);
    REQUIRE(presets.get_selected_preset_name() == "Reusable");
    REQUIRE(presets.get_selected_preset().config.opt_int("wall_loops") == 9);
    REQUIRE_FALSE(presets.current_is_dirty());
}

TEST_CASE("Preset inheritance walks multiple levels to the root base",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();
    Preset &root =
        presets.load_preset("", "Root", print_config(presets, 1), false);
    root.is_system = true;

    DynamicPrintConfig middle_config = root.config;
    middle_config.set("wall_loops", 4);
    Preset::inherits(middle_config) = root.name;
    Preset &middle =
        presets.load_preset("", "Middle", std::move(middle_config), false);

    DynamicPrintConfig leaf_config = middle.config;
    leaf_config.set("wall_loops", 8);
    Preset::inherits(leaf_config) = middle.name;
    presets.load_preset("", "Leaf", std::move(leaf_config));
    Preset *stored_root = presets.find_preset("Root", false, true);
    Preset *stored_middle = presets.find_preset("Middle", false, true);
    Preset *leaf = presets.find_preset("Leaf", false, true);

    REQUIRE(stored_root != nullptr);
    REQUIRE(stored_middle != nullptr);
    REQUIRE(leaf != nullptr);
    REQUIRE(presets.get_preset_parent(*leaf) == stored_middle);
    REQUIRE(presets.get_preset_base(*leaf) == stored_root);
    REQUIRE(presets.get_preset_base(*stored_middle) == stored_root);
    require_selected(presets, "Leaf", 8);
}

TEST_CASE("Compatibility never keeps an incompatible print when substitution is enabled",
          "[Preset][Current]")
{
    PresetBundle bundle;
    DynamicPrintConfig incompatible = bundle.prints.default_preset().config;
    incompatible.option<ConfigOptionStrings>("compatible_printers", true)
        ->values = {"Absent Printer"};
    bundle.prints.load_preset("", "Incompatible", std::move(incompatible));

    DynamicPrintConfig printer = bundle.printers.default_preset().config;
    printer.set("printer_model", "Current Model");
    bundle.printers.load_preset(
        "", "Current Printer", std::move(printer), true);

    bundle.update_compatible(PresetSelectCompatibleType::Always);

    REQUIRE_FALSE(bundle.prints.find_preset("Incompatible")->is_compatible);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
}

TEST_CASE("Preset file loading reports forward compatibility substitutions",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-substitution");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    const boost::filesystem::path process = root / "process";
    boost::filesystem::create_directories(process);
    write_text(process / "Future Enum.json",
               version_json("\"seam_position\":\"future-seam-mode\""));

    PresetCollection presets = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    presets.load_presets(root.string(), "process", substitutions,
                          ForwardCompatibilitySubstitutionRule::Enable);

    REQUIRE(presets.size() == 2);
    REQUIRE(substitutions.size() == 1);
    REQUIRE(substitutions.front().preset_name == "Future Enum");
    REQUIRE(substitutions.front().substitutions.size() == 1);
    REQUIRE(substitutions.front().substitutions.front().old_value ==
            "future-seam-mode");
    REQUIRE(presets.find_preset("Future Enum") != nullptr);
}

TEST_CASE("Preset file loading rejects malformed and orphaned inheritance files",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-invalid");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    const boost::filesystem::path process = root / "process";
    boost::filesystem::create_directories(process);
    write_text(process / "Malformed.json", "{\"version\":");
    write_text(process / "No Parent.json",
               version_json("\"inherits\":\"Missing Parent\",\"wall_loops\":\"5\""));
    write_text(process / "Future Major.json",
               "{\"version\":\"999.0.0\",\"wall_loops\":\"6\"}");

    PresetCollection presets = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    presets.load_presets(root.string(), "process", substitutions,
                          ForwardCompatibilitySubstitutionRule::Enable);

    REQUIRE(presets.size() == 1);
    REQUIRE(substitutions.empty());
    REQUIRE(presets.find_preset("Malformed") == nullptr);
    REQUIRE(presets.find_preset("No Parent") == nullptr);
    REQUIRE(presets.find_preset("Future Major") == nullptr);
    REQUIRE_FALSE(boost::filesystem::exists(process / "Malformed.json"));
}

TEST_CASE("Preset files resolve inheritance chains on disk",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-file-chain");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    const boost::filesystem::path process = root / "process";
    const boost::filesystem::path base = process / "base";
    const boost::filesystem::path base_base = base / "base";
    boost::filesystem::create_directories(base_base);
    write_text(base_base / "Disk Root.json",
               version_json("\"wall_loops\":\"2\""));
    write_text(base / "Disk Middle.json",
               version_json("\"inherits\":\"Disk Root\",\"wall_loops\":\"4\""));
    write_text(process / "Disk Leaf.json",
               version_json("\"inherits\":\"Disk Middle\",\"wall_loops\":\"7\""));

    PresetCollection presets = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    presets.load_presets(root.string(), "process", substitutions,
                          ForwardCompatibilitySubstitutionRule::Enable);

    const Preset *root_preset = presets.find_preset("Disk Root");
    const Preset *middle = presets.find_preset("Disk Middle");
    const Preset *leaf = presets.find_preset("Disk Leaf");
    REQUIRE(root_preset != nullptr);
    REQUIRE(middle != nullptr);
    REQUIRE(leaf != nullptr);
    REQUIRE(presets.get_preset_parent(*leaf) == middle);
    REQUIRE(presets.get_preset_base(*leaf) == root_preset);
    REQUIRE(leaf->config.opt_int("wall_loops") == 7);
}

TEST_CASE("Vendor metadata loads without requiring GUI or preset resources",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-vendor");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);
    write_text(root / "DeskVendor.json",
               "{\"version\":\"1.2.3\",\"name\":\"Desk Vendor\","
               "\"url\":\"https://example.invalid/vendor\","
               "\"machine_model_list\":[],\"process_list\":[],"
               "\"filament_list\":[],\"machine_list\":[]}");

    PresetBundle bundle;
    const auto result = bundle.load_vendor_configs_from_json(
        root.string(), "DeskVendor",
        PresetBundle::LoadConfigBundleAttribute::LoadVendorOnly,
        ForwardCompatibilitySubstitutionRule::Disable);

    REQUIRE(result.first.empty());
    REQUIRE(result.second == 0);
    REQUIRE(bundle.vendors.size() == 1);
    const VendorProfile &vendor = bundle.vendors.at("DeskVendor");
    REQUIRE(vendor.valid());
    REQUIRE(vendor.name == "Desk Vendor");
    REQUIRE(vendor.id == "DeskVendor");
    REQUIRE(vendor.config_version.to_string() == "1.2.0.3");
    REQUIRE(bundle.has_defauls_only());
}

TEST_CASE("Vendor metadata rejects an invalid version",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-vendor-bad");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);
    write_text(root / "Broken.json",
               "{\"version\":\"not-a-version\",\"name\":\"Broken\"}");

    PresetBundle bundle;
    REQUIRE_THROWS_AS(
        bundle.load_vendor_configs_from_json(
            root.string(), "Broken",
            PresetBundle::LoadConfigBundleAttribute::LoadVendorOnly,
            ForwardCompatibilitySubstitutionRule::Disable),
        ConfigurationError);
    REQUIRE(bundle.vendors.empty());
}

TEST_CASE("Each preset collection round trips its own user JSON",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-all-types");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetBundle source;
    source.prints.update_user_presets_directory(root.string(), "process");
    source.filaments.update_user_presets_directory(root.string(), "filament");
    source.printers.update_user_presets_directory(root.string(), "machine");
    const Semver test_version = *Semver::parse("1.0.0");
    source.prints.get_edited_preset().version = test_version;
    source.filaments.get_edited_preset().version = test_version;
    source.printers.get_edited_preset().version = test_version;
    source.prints.get_edited_preset().config.set("wall_loops", 6);
    source.prints.save_current_preset("Saved Print", true);
    source.filaments.get_edited_preset()
        .config.option<ConfigOptionStrings>("filament_settings_id", true)
        ->values = {"Saved Filament"};
    source.filaments.save_current_preset("Saved Filament", true);
    source.printers.get_edited_preset().config.set(
        "printer_model", "Saved Model");
    source.printers.save_current_preset("Saved Printer", true);

    const boost::filesystem::path saved_print_file(
        source.prints.path_for_preset(source.prints.get_selected_preset()));
    const boost::filesystem::path saved_filament_file(
        source.filaments.path_for_preset(
            source.filaments.get_selected_preset()));
    const boost::filesystem::path saved_printer_file(
        source.printers.path_for_preset(
            source.printers.get_selected_preset()));
    REQUIRE(boost::filesystem::is_regular_file(saved_print_file));
    REQUIRE(boost::filesystem::is_regular_file(saved_filament_file));
    REQUIRE(boost::filesystem::is_regular_file(saved_printer_file));

    PresetBundle restored;
    PresetsConfigSubstitutions substitutions;
    restored.prints.load_presets(root.string(), "process", substitutions,
                                 ForwardCompatibilitySubstitutionRule::Enable);
    restored.filaments.load_presets(
        root.string(), "filament", substitutions,
        ForwardCompatibilitySubstitutionRule::Enable);
    restored.printers.load_presets(root.string(), "machine", substitutions,
                                   ForwardCompatibilitySubstitutionRule::Enable);

    REQUIRE(restored.prints.select_preset_by_name("Saved Print", false));
    REQUIRE(restored.filaments.select_preset_by_name("Saved Filament", false));
    REQUIRE(restored.printers.select_preset_by_name("Saved Printer", false));
    REQUIRE(restored.prints.get_selected_preset().config.opt_int("wall_loops") ==
            6);
    REQUIRE(restored.filaments.get_selected_preset().config
                .option<ConfigOptionStrings>("filament_settings_id")
                ->values == std::vector<std::string>{"Saved Filament"});
    REQUIRE(restored.printers.get_selected_preset().config.opt_string(
                "printer_model") == "Saved Model");
}

TEST_CASE("Bundle selection loading falls back deterministically when names are missing",
          "[PresetBundle][Current]")
{
    PresetBundle bundle;

    AppConfig missing;
    missing.set("presets", PRESET_PRINT_NAME, "Unknown Process");
    missing.set("presets", PRESET_FILAMENT_NAME, "Unknown Filament");
    missing.set("presets", PRESET_PRINTER_NAME, "Unknown Printer");
    missing.set("presets", "filament_01", "Also Missing");
    bundle.load_selections(missing);

    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.filaments.get_selected_preset_name() == "Default Filament");
    REQUIRE(bundle.printers.get_selected_preset_name() == "Default Printer");
    REQUIRE(bundle.filament_presets ==
            std::vector<std::string>{"Default Filament", "Default Filament"});
}

TEST_CASE("Resetting a bundle removes in-memory presets and retained files",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-reset");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetBundle bundle;
    bundle.prints.update_user_presets_directory(root.string(), "process");
    bundle.filaments.update_user_presets_directory(root.string(), "filament");
    const Semver test_version = *Semver::parse("1.0.0");
    bundle.prints.get_edited_preset().version = test_version;
    bundle.filaments.get_edited_preset().version = test_version;
    bundle.prints.save_current_preset("Temporary Print");
    bundle.filaments.save_current_preset("Temporary Filament");
    const boost::filesystem::path print_file =
        bundle.prints.path_for_preset(bundle.prints.get_selected_preset());
    const boost::filesystem::path filament_file = bundle.filaments.path_for_preset(
        bundle.filaments.get_selected_preset());
    REQUIRE(boost::filesystem::is_regular_file(print_file));
    REQUIRE(boost::filesystem::is_regular_file(filament_file));

    bundle.reset(true);

    REQUIRE(bundle.has_defauls_only());
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.filaments.get_selected_preset_name() == "Default Filament");
    REQUIRE_FALSE(boost::filesystem::exists(print_file));
    REQUIRE_FALSE(boost::filesystem::exists(filament_file));
}

TEST_CASE("Bundled vendor metadata exposes models variants and assets",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    REQUIRE(load_bundled_anker(bundle) == 21);

    REQUIRE(bundle.vendors.size() == 1);
    const VendorProfile &vendor = bundle.vendors.at("Anker");
    REQUIRE(vendor.name == "Anker");
    REQUIRE(vendor.id == "Anker");
    REQUIRE(vendor.config_version.to_string() == "2.0.0.2");
    REQUIRE(vendor.models.size() == 2);
    REQUIRE(vendor.num_variants() == 2);
    const auto model_it = std::find_if(
        vendor.models.begin(), vendor.models.end(),
        [](const VendorProfile::PrinterModel &model) {
            return model.id == "Anker M5";
        });
    REQUIRE(model_it != vendor.models.end());
    const VendorProfile::PrinterModel &m5 = *model_it;
    REQUIRE(m5.id == "Anker M5");
    REQUIRE(m5.model_id == "Anker-M5");
    REQUIRE(m5.bed_model == "M5-CE-bed.stl");
    REQUIRE(m5.bed_texture == "M5-CE-texture.svg");
    REQUIRE(m5.variant("0.4") != nullptr);
}

TEST_CASE("Bundled vendor loader installs only instantiable typed presets",
          "[PresetBundle][Resource]")
{
    const std::vector<std::string> vendors = {
        "Anker",   "Anycubic", "BBL",      "Creality",
        "Elegoo",  "Geeetech", "Prusa",    "Qidi",
        "Tronxy",  "Vivedino", "Voron",    "Voxelab"};
    for (const std::string &vendor : vendors) {
        CAPTURE(vendor);
        const VendorManifest manifest = read_vendor_manifest(vendor);
        PresetBundle bundle;
        const auto result = bundle.load_vendor_configs_from_json(
            bundled_profiles_path().string(), vendor,
            PresetBundle::LoadConfigBundleAttribute::LoadSystem,
            ForwardCompatibilitySubstitutionRule::Disable);

        REQUIRE(result.first.empty());
        REQUIRE(bundle.vendors.size() == 1);
        REQUIRE(bundle.vendors.at(vendor).id == vendor);
        REQUIRE(bundle.vendors.at(vendor).models.size() == manifest.models.size());
        for (const ManifestPreset &model : manifest.models) {
            CAPTURE(vendor, model.name, model.sub_path);
            const VendorProfile &profile = bundle.vendors.at(vendor);
            const auto model_it =
                std::find_if(profile.models.begin(), profile.models.end(),
                             [&model](const VendorProfile::PrinterModel &loaded) {
                                 return loaded.id == model.name;
                             });
            REQUIRE(model_it != profile.models.end());
            REQUIRE_FALSE(model_it->variants.empty());
        }

        size_t expected_loaded = 0;
        require_manifest_presets(vendor, "process_list", manifest.process,
                                 bundle.prints, expected_loaded);
        require_manifest_presets(vendor, "filament_list", manifest.filament,
                                 bundle.filaments, expected_loaded);
        require_manifest_presets(vendor, "machine_list", manifest.machine,
                                 bundle.printers, expected_loaded);
        REQUIRE(result.second == expected_loaded);

        const boost::filesystem::path vendor_path =
            bundled_profiles_path() / vendor;
        std::vector<std::string> printer_names;
        for (const ManifestPreset &entry : manifest.machine) {
            const nlohmann::json profile =
                read_profile_json(vendor_path / entry.sub_path);
            if (profile_is_instantiated(profile))
                printer_names.push_back(
                    profile.value("name", std::string()));
        }
        for (const std::string &printer_name : printer_names) {
            CAPTURE(printer_name);
            REQUIRE(bundle.printers.select_preset_by_name(
                printer_name, true, true));
            bundle.update_compatible(
                PresetSelectCompatibleType::Always);
            REQUIRE(bundle.printers.get_selected_preset_name() == printer_name);
            REQUIRE(bundle.prints.get_selected_preset().is_compatible);
            REQUIRE(bundle.filaments.get_selected_preset().is_compatible);
            REQUIRE(bundle.prints.get_selected_preset_name() ==
                    bundle.prints.get_selected_preset().name);
            REQUIRE(bundle.filaments.get_selected_preset_name() ==
                    bundle.filaments.get_selected_preset().name);
        }
    }
}

TEST_CASE("Bundled process preset applies inherited and local values",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    const Preset *preset =
        bundle.prints.find_preset("0.20mm Standard @Anker");

    REQUIRE(preset != nullptr);
    REQUIRE(preset->is_system);
    REQUIRE(preset->inherits().empty());
    REQUIRE(preset->setting_id == "GP_Anker_000");
    REQUIRE(preset->config.has("wall_loops"));
    REQUIRE(preset->config.has("sparse_infill_pattern"));
    REQUIRE(preset->config.opt_int("wall_loops") == 3);
    REQUIRE(preset->config.has("layer_height"));
    REQUIRE(preset->config.opt_float("layer_height") == 0.2);
    REQUIRE(preset->config.has("initial_layer_print_height"));
    REQUIRE(preset->config.opt_float("initial_layer_print_height") == 0.2);
    REQUIRE(preset->config.has("bottom_shell_layers"));
    REQUIRE(preset->config.has("top_shell_layers"));
    REQUIRE(preset->config.opt_int("bottom_shell_layers") == 4);
    REQUIRE(preset->config.opt_int("top_shell_layers") == 5);
    REQUIRE(preset->config.option("sparse_infill_pattern")->serialize() == "cubic");
    REQUIRE(preset->config.has("compatible_printers"));
    REQUIRE(preset->config.option<ConfigOptionStrings>("compatible_printers")
                ->values ==
            std::vector<std::string>{"Anker M5 0.4 nozzle",
                                     "Anker M5C 0.4 nozzle"});
}

TEST_CASE("Bundled filament preset inherits material temperatures and ID",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    const Preset *preset = bundle.filaments.find_preset("Generic PLA @Anker");

    REQUIRE(preset != nullptr);
    REQUIRE(preset->is_system);
    REQUIRE(preset->inherits().empty());
    REQUIRE(preset->filament_id == "GFL99");
    REQUIRE(preset->setting_id == "GFSL99_Anker_00");
    REQUIRE(preset->config.has("filament_type"));
    REQUIRE(preset->config.opt_string("filament_type", 0) == "PLA");
    REQUIRE(preset->config.has("filament_flow_ratio"));
    REQUIRE(preset->config.opt_float("filament_flow_ratio", 0) == 1.0);
    REQUIRE(preset->config.has("filament_max_volumetric_speed"));
    REQUIRE(preset->config.opt_float("filament_max_volumetric_speed", 0) ==
            17.0);
    REQUIRE(preset->config.has("nozzle_temperature"));
    REQUIRE(preset->config.has("hot_plate_temp"));
    REQUIRE(preset->config.has("filament_density"));
    REQUIRE(preset->config.option("nozzle_temperature")->serialize() == "220");
    REQUIRE(preset->config.option("hot_plate_temp")->serialize() == "60");
    REQUIRE(preset->config.option("filament_density")->serialize() == "1.24");
}

TEST_CASE("Bundled presets construct full current FFF configurations",
          "[PresetBundle][FullConfig][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    REQUIRE(bundle.printers.select_preset_by_name(
        "Anker M5 0.4 nozzle", true, true));
    bundle.update_compatible(PresetSelectCompatibleType::Always);

    Preset second = bundle.filaments.get_selected_preset();
    second.name = "Second Filament";
    second.filament_id = "GFG00";
    second.config.option<ConfigOptionStrings>("filament_type")->values = {"PETG"};

    std::vector<Preset> single{bundle.filaments.get_selected_preset()};
    const DynamicPrintConfig one =
        PresetBundle::construct_full_config(
            bundle.printers.get_selected_preset(),
            bundle.prints.get_selected_preset(),
            bundle.project_config, single, false,
            std::nullopt, std::nullopt);
    CHECK(one.option<ConfigOptionStrings>("filament_ids")->size() == 1);
    CHECK(one.option<ConfigOptionInts>("filament_self_index")->size() >= 1);
    CHECK(one.opt_float("layer_height") > 0.);

    std::vector<Preset> multiple{
        bundle.filaments.get_selected_preset(), second};
    const DynamicPrintConfig two =
        PresetBundle::construct_full_config(
            bundle.printers.get_selected_preset(),
            bundle.prints.get_selected_preset(),
            bundle.project_config, multiple, false,
            std::vector<int>{1, 2},
            std::vector<int>{int(nvtStandard), int(nvtStandard)});
    CHECK(two.option<ConfigOptionStrings>("filament_type")->values ==
          (std::vector<std::string>{"PLA", "PETG"}));
    CHECK(two.option<ConfigOptionStrings>("filament_ids")->values.size() == 2);
    CHECK(two.option<ConfigOptionInts>("filament_map")->values ==
          (std::vector<int>{1, 2}));
    CHECK(two.option<ConfigOptionInts>("filament_self_index")->size() >= 2);

    const DynamicPrintConfig variant =
        PresetBundle::construct_full_config(
            bundle.printers.get_selected_preset(),
            bundle.prints.get_selected_preset(),
            bundle.project_config, multiple, true,
            std::vector<int>{1, 2},
            std::vector<int>{int(nvtStandard), int(nvtStandard)});
    CHECK(variant.option("filament_extruder_variant") != nullptr);
    CHECK(variant.option("print_extruder_variant") != nullptr);
    CHECK(variant.option<ConfigOptionStrings>("filament_ids")->size() == 2);
    CHECK(variant.option<ConfigOptionInts>("filament_map")->values ==
          (std::vector<int>{1, 2}));
}

TEST_CASE("Bundled printer preset inherits base machine limits",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    const Preset *preset =
        bundle.printers.find_preset("Anker M5 0.4 nozzle");

    REQUIRE(preset != nullptr);
    REQUIRE(preset->is_system);
    REQUIRE(preset->inherits().empty());
    REQUIRE(preset->setting_id == "GM_Anker_000");
    REQUIRE(preset->config.has("printer_model"));
    REQUIRE(preset->config.has("printer_variant"));
    REQUIRE(preset->config.has("nozzle_diameter"));
    REQUIRE(preset->config.has("max_layer_height"));
    REQUIRE(preset->config.has("machine_max_speed_x"));
    REQUIRE(preset->config.has("printable_height"));
    REQUIRE(preset->config.has("default_print_profile"));
    REQUIRE(preset->config.has("default_filament_profile"));
    REQUIRE(preset->config.opt_string("printer_model") == "Anker M5");
    REQUIRE(preset->config.opt_string("printer_variant") == "0.4");
    REQUIRE(preset->config.opt_float("nozzle_diameter", 0) == 0.4);
    REQUIRE(preset->config.opt_float("max_layer_height", 0) == 0.32);
    REQUIRE(preset->config.opt_float("machine_max_speed_x", 0) == 600.0);
    REQUIRE(preset->config.opt_float("printable_height") == 250.0);
    REQUIRE(preset->config.opt_string("default_print_profile") ==
            "0.20mm Standard @Anker");
    REQUIRE(preset->config.option<ConfigOptionStrings>("default_filament_profile")
                ->values ==
            std::vector<std::string>{"Generic PLA @Anker.json"});
}

TEST_CASE("Bundled compatibility selects printer defaults and exposes full config",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    REQUIRE(bundle.printers.select_preset_by_name(
        "Anker M5 0.4 nozzle", true, true));
    bundle.update_compatible(PresetSelectCompatibleType::Always);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.prints.select_preset_by_name(
        "0.20mm Standard @Anker", true, true));
    REQUIRE(bundle.filaments.select_preset_by_name(
        "Generic PLA @Anker", true, true));
    bundle.set_filament_preset(0, "Generic PLA @Anker");

    REQUIRE(bundle.prints.get_selected_preset_name() ==
            "0.20mm Standard @Anker");
    REQUIRE(bundle.filaments.get_selected_preset_name() ==
            "Generic PLA @Anker");
    REQUIRE(bundle.filament_presets ==
            std::vector<std::string>{"Generic PLA @Anker"});
    REQUIRE(bundle.prints.find_preset("0.20mm Standard @Anker")->is_compatible);
    REQUIRE(bundle.filaments.find_preset("Generic PLA @Anker")->is_compatible);

    const DynamicPrintConfig full = bundle.full_config(false);
    REQUIRE(full.opt_string("print_settings_id") ==
            "0.20mm Standard @Anker");
    REQUIRE(full.opt_string("printer_settings_id") ==
            "Anker M5 0.4 nozzle");
    REQUIRE(full.opt_string("filament_settings_id", 0) ==
            "Generic PLA @Anker");
    REQUIRE(full.opt_float("layer_height") == 0.2);
    REQUIRE(full.opt_float("filament_max_volumetric_speed", 0) == 17.0);
    REQUIRE(full.opt_float("printable_height") == 250.0);
}

TEST_CASE("Bundle selections explicitly select bundled presets and fall back",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    AppConfig selections;
    selections.set("presets", PRESET_PRINT_NAME,
                   "0.20mm Standard @Anker");
    selections.set("presets", PRESET_FILAMENT_NAME, "Generic PLA @Anker");
    selections.set("presets", PRESET_PRINTER_NAME,
                   "Anker M5 0.4 nozzle");
    bundle.load_selections(selections);

    REQUIRE(bundle.printers.get_selected_preset_name() == "Default Printer");
    REQUIRE(bundle.printers.select_preset_by_name(
        "Anker M5 0.4 nozzle", true, true));
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.prints.select_preset_by_name(
        "0.20mm Standard @Anker", true, true));
    REQUIRE(bundle.filaments.select_preset_by_name(
        "Generic PLA @Anker", true, true));
    bundle.set_filament_preset(0, "Generic PLA @Anker");
    REQUIRE(bundle.prints.get_selected_preset_name() ==
            "0.20mm Standard @Anker");
    REQUIRE(bundle.filament_presets ==
            std::vector<std::string>{"Generic PLA @Anker"});

    AppConfig missing;
    bundle.load_selections(missing);
    REQUIRE(bundle.printers.get_selected_preset_name() == "Default Printer");
    REQUIRE(bundle.prints.get_selected_preset_name() == "Default Setting");
    REQUIRE(bundle.filament_presets ==
            std::vector<std::string>{"Default Filament"});
}

TEST_CASE("Bundled JSON profiles round trip through preset INI files",
          "[Preset][Resource]")
{
    const boost::filesystem::path root(
        "contour-current-presets-resource-ini");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    const boost::filesystem::path profiles = bundled_profiles_path();
    boost::filesystem::create_directories(root);

    DynamicPrintConfig source;
    std::map<std::string, std::string> values;
    std::string reason;
    ConfigSubstitutions substitutions = source.load_from_json(
        (profiles / "Anker" / "process" /
         "0.20mm Standard @Anker.json").string(),
        ForwardCompatibilitySubstitutionRule::Disable, values, reason);
    REQUIRE(reason.empty());
    REQUIRE(substitutions.empty());
    REQUIRE(values.at("name") == "0.20mm Standard @Anker");
    source.save((root / "process.ini").string());

    DynamicPrintConfig restored;
    substitutions = restored.load_from_ini(
        (root / "process.ini").string(),
        ForwardCompatibilitySubstitutionRule::Disable);
    REQUIRE(substitutions.empty());
    REQUIRE(restored.keys() == source.keys());
    REQUIRE(restored.opt_float("layer_height") == 0.2);
    REQUIRE(restored.opt_int("bottom_shell_layers") == 4);
    REQUIRE(restored.option<ConfigOptionStrings>("compatible_printers")
                ->values ==
            std::vector<std::string>{"Anker M5 0.4 nozzle",
                                     "Anker M5C 0.4 nozzle"});

    DynamicPrintConfig applied;
    DynamicPrintConfig defaults;
    defaults.apply(FullPrintConfig::defaults());
    const int default_wall_loops = defaults.opt_int("wall_loops");
    applied.apply(defaults);
    applied.apply(restored);
    REQUIRE(applied.opt_float("layer_height") == 0.2);
    REQUIRE(applied.opt_int("wall_loops") == default_wall_loops);
}

TEST_CASE("Updating an edited bundled preset affects the applied config",
          "[PresetBundle][Resource]")
{
    PresetBundle bundle;
    load_bundled_anker(bundle);
    REQUIRE(bundle.prints.select_preset_by_name(
        "0.20mm Standard @Anker", true, true));
    REQUIRE(bundle.printers.select_preset_by_name(
        "Anker M5 0.4 nozzle", true, true));
    REQUIRE(bundle.filaments.select_preset_by_name(
        "Generic PLA @Anker", true, true));
    bundle.set_filament_preset(0, "Generic PLA @Anker");

    bundle.prints.get_edited_preset().config.set("wall_loops", 9);
    bundle.prints.update_dirty();
    REQUIRE(bundle.prints.current_is_dirty());
    REQUIRE(bundle.prints.current_dirty_options() ==
            std::vector<std::string>{"wall_loops"});
    REQUIRE(bundle.full_config(false).opt_int("wall_loops") == 9);

    bundle.prints.discard_current_changes();
    REQUIRE_FALSE(bundle.prints.current_is_dirty());
    REQUIRE(bundle.full_config(false).opt_int("wall_loops") == 3);
}

TEST_CASE("Preset aliases drive labels and display names without changing identity",
          "[Preset][Current]")
{
    Preset preset(Preset::TYPE_PRINT, "0.20mm Standard @Example");
    preset.alias = "Standard";
    preset.set_dirty();

    REQUIRE(preset.label(false) == Preset::suffix_modified() + "Standard");
    REQUIRE(preset.label(true) ==
            Preset::suffix_modified() + "0.20mm Standard @Example");
    REQUIRE(preset.display_name() == "Standard");

    preset.alias.clear();
    preset.reset_dirty();
    REQUIRE(preset.label(false) == "0.20mm Standard @Example");
    REQUIRE(preset.display_name() == "0.20mm Standard");
}

TEST_CASE("System JSON presets expose aliases renamed names and default values",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-system-json");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    write_vendor_root(
        root, "ExampleVendor",
        "[{\"name\":\"Current Process\",\"sub_path\":\"process/profile.json\"}]");
    write_text(root / "ExampleVendor" / "process" / "profile.json",
               "{\"version\":\"1.2.3\",\"name\":\"Current Process @ExampleVendor\","
               "\"type\":\"process\",\"from\":\"system\",\"setting_id\":\"PROC-1\","
               "\"instantiation\":\"true\",\"wall_loops\":\"6\"}");

    PresetBundle bundle;
    const auto result = bundle.load_vendor_configs_from_json(
        root.string(), "ExampleVendor",
        PresetBundle::LoadConfigBundleAttribute::LoadSystem,
        ForwardCompatibilitySubstitutionRule::Disable);

    REQUIRE(result.first.empty());
    REQUIRE(result.second == 1);
    AppConfig installed;
    bundle.load_installed_printers(installed);
    const Preset *preset =
        bundle.prints.find_preset("Current Process @ExampleVendor");
    REQUIRE(preset != nullptr);
    REQUIRE(preset->is_system);
    REQUIRE(preset->vendor == &bundle.vendors.at("ExampleVendor"));
    REQUIRE(preset->setting_id == "PROC-1");
    REQUIRE(preset->alias == "Current Process");
    REQUIRE(preset->renamed_from ==
            std::vector<std::string>{"Current Process ExampleVendor"});
    REQUIRE(bundle.get_preset_name_by_alias(
                Preset::TYPE_PRINT, "Current Process") ==
            "Current Process @ExampleVendor");
    const std::string *renamed =
        bundle.prints.get_preset_name_renamed(
            "Current Process ExampleVendor");
    REQUIRE(renamed != nullptr);
    REQUIRE(*renamed == "Current Process @ExampleVendor");
    REQUIRE(bundle.prints.system_preset_names() ==
            std::vector<std::string>{"Current Process @ExampleVendor",
                                     "Current Process ExampleVendor"});
    REQUIRE(preset->config.opt_int("wall_loops") == 6);
    REQUIRE(preset->config.has("layer_height"));
}

TEST_CASE("JSON config loading resolves key aliases and legacy keys and drops removed keys",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-legacy-keys");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);
    write_text(root / "legacy.json",
               "{\"inner_wall_speed\":[\"71\"],"
               "\"wiping_volume\":[\"19\"],"
               "\"enable_wipe_tower\":\"1\","
               "\"ams_filament_load_time\":[\"4\"]}");

    DynamicPrintConfig config;
    std::map<std::string, std::string> values;
    std::string reason;
    const ConfigSubstitutions substitutions = config.load_from_json(
        (root / "legacy.json").string(),
        ForwardCompatibilitySubstitutionRule::Disable, values, reason);

    REQUIRE(reason.empty());
    REQUIRE(substitutions.empty());
    REQUIRE(config.has("inner_wall_speed"));
    REQUIRE(config.has("filament_prime_volume"));
    REQUIRE(config.has("enable_prime_tower"));
    REQUIRE(config.option<ConfigOptionFloatsNullable>("inner_wall_speed")
                ->values == std::vector<double>{71.0});
    REQUIRE(config.opt_float("filament_prime_volume", 0) == 19.0);
    REQUIRE(config.option<ConfigOptionBool>("enable_prime_tower")->value);
    REQUIRE_FALSE(config.has("wiping_volume"));
    REQUIRE_FALSE(config.has("ams_filament_load_time"));
}

TEST_CASE("JSON nullable vectors preserve explicit nil entries",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-nullable");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);
    write_text(root / "nullable.json",
               "{\"filament_retraction_length\":[\"1.5\",\"nil\"],"
               "\"nozzle_temperature\":[\"220\",\"nil\"]}");

    DynamicPrintConfig config;
    std::map<std::string, std::string> values;
    std::string reason;
    REQUIRE(config
                .load_from_json((root / "nullable.json").string(),
                                ForwardCompatibilitySubstitutionRule::Disable,
                                values, reason)
                .empty());
    REQUIRE(reason.empty());
    const auto *retraction =
        config.option<ConfigOptionFloatsNullable>(
            "filament_retraction_length");
    const auto *temperature =
        config.option<ConfigOptionIntsNullable>("nozzle_temperature");
    REQUIRE(retraction->values.size() == 2);
    REQUIRE(retraction->values.at(0) == 1.5);
    REQUIRE(retraction->is_nil(1));
    REQUIRE(temperature->values.size() == 2);
    REQUIRE(temperature->values.at(0) == 220);
    REQUIRE(temperature->is_nil(1));
}

TEST_CASE("Cloud user preset loading validates metadata and allows shared IDs",
          "[Preset][Current]")
{
    PresetCollection presets = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    std::map<std::string, std::string> values = {
        {BBL_JSON_KEY_VERSION, "1.0.0"},
        {BBL_JSON_KEY_SETTING_ID, "shared-setting"},
        {BBL_JSON_KEY_USER_ID, "user-1"},
        {BBL_JSON_KEY_BASE_ID, ""},
        {"wall_loops", "4"}};

    std::map<std::string, std::string> incomplete = values;
    incomplete.erase(BBL_JSON_KEY_SETTING_ID);
    REQUIRE_FALSE(presets.load_user_preset(
        "Incomplete", std::move(incomplete), substitutions,
        ForwardCompatibilitySubstitutionRule::Disable));
    REQUIRE(presets.find_preset("Incomplete") == nullptr);

    REQUIRE(presets.load_user_preset(
        "Cloud One", values, substitutions,
        ForwardCompatibilitySubstitutionRule::Disable));
    REQUIRE(presets.load_user_preset(
        "Cloud Two", values, substitutions,
        ForwardCompatibilitySubstitutionRule::Disable));
    const Preset *one = presets.find_preset("Cloud One");
    const Preset *two = presets.find_preset("Cloud Two");
    REQUIRE(one != nullptr);
    REQUIRE(two != nullptr);
    REQUIRE(one->is_user());
    REQUIRE(two->is_user());
    REQUIRE(one->setting_id == "shared-setting");
    REQUIRE(two->setting_id == "shared-setting");
    REQUIRE(one->user_id == "user-1");
    REQUIRE(one->config.opt_int("wall_loops") == 4);
    REQUIRE(one->config.has("layer_height"));
    REQUIRE(substitutions.empty());
}

TEST_CASE("Cloud user preset refresh rejects older data for the same name",
          "[Preset][Current]")
{
    const boost::filesystem::path root("contour-current-presets-cloud-refresh");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetCollection presets = make_print_collection();
    PresetsConfigSubstitutions substitutions;
    std::map<std::string, std::string> newer = {
        {BBL_JSON_KEY_VERSION, "1.0.0"},
        {BBL_JSON_KEY_SETTING_ID, "cloud-setting"},
        {BBL_JSON_KEY_USER_ID, "user-1"},
        {BBL_JSON_KEY_BASE_ID, ""},
        {BBL_JSON_KEY_UPDATE_TIME, "20"},
        {"wall_loops", "7"}};
    REQUIRE(presets.load_user_preset(
        "Cloud Current", newer, substitutions,
        ForwardCompatibilitySubstitutionRule::Disable));
    presets.find_preset("Cloud Current")->file =
        (root / "Cloud Current.json").string();

    auto older = newer;
    older[BBL_JSON_KEY_UPDATE_TIME] = "10";
    older[BBL_JSON_KEY_SETTING_ID] = "replacement-id";
    older["wall_loops"] = "2";
    REQUIRE_FALSE(presets.load_user_preset(
        "Cloud Current", std::move(older), substitutions,
        ForwardCompatibilitySubstitutionRule::Disable));
    const Preset *preset = presets.find_preset("Cloud Current");
    REQUIRE(preset != nullptr);
    REQUIRE(preset->setting_id == "replacement-id");
    REQUIRE(preset->config.opt_int("wall_loops") == 7);
    REQUIRE(preset->updated_time == 20);
}

TEST_CASE("AppConfig set_defaults restores missing values without replacing set values",
          "[AppConfig][Current]")
{
    AppConfig config;
    config.erase("app", "single_instance");
    config.set("single_instance", std::string("custom-empty"));
    config.set_defaults();
    REQUIRE(config.get("single_instance") == "custom-empty");

    config.erase("app", "single_instance");
    config.set_defaults();
    REQUIRE(config.get("single_instance") == "false");
    REQUIRE_FALSE(config.get_bool("single_instance"));

    config.set_str("custom", "key", "value");
    config.set_defaults();
    REQUIRE(config.get("custom", "key") == "value");
}

TEST_CASE("Vendor JSON profile arrays ignore incomplete entries and apply defaults",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-json-array");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    write_vendor_root(
        root, "ArrayVendor",
        "[{\"name\":4,\"sub_path\":false},{\"name\":\"missing-path\"},"
        "{\"name\":\"Valid\",\"sub_path\":\"process/valid.json\"}]");
    write_text(root / "ArrayVendor" / "process" / "valid.json",
               "{\"name\":\"Valid Array Profile\",\"type\":\"process\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"ARRAY-1\",\"wall_loops\":\"3\"}");

    PresetBundle bundle;
    const auto result = bundle.load_vendor_configs_from_json(
        root.string(), "ArrayVendor",
        PresetBundle::LoadConfigBundleAttribute::LoadSystem,
        ForwardCompatibilitySubstitutionRule::Disable);

    REQUIRE(result.first.empty());
    REQUIRE(result.second == 1);
    const Preset *preset = bundle.prints.find_preset("Valid Array Profile");
    REQUIRE(preset != nullptr);
    REQUIRE(preset->config.opt_int("wall_loops") == 3);
    REQUIRE(preset->config.has("layer_height"));
    REQUIRE(preset->config.opt_float("layer_height") ==
            bundle.prints.default_preset().config.opt_float("layer_height"));
}

TEST_CASE("Vendor JSON rejects a duplicate name after preserving the first profile",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root(
        "contour-current-presets-json-duplicate");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    write_vendor_root(
        root, "DuplicateVendor",
        "[{\"name\":\"First\",\"sub_path\":\"process/first.json\"},"
        "{\"name\":\"Second\",\"sub_path\":\"process/second.json\"}]");
    write_text(root / "DuplicateVendor" / "process" / "first.json",
               "{\"name\":\"Duplicate Process\",\"type\":\"process\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"DUP-1\"}");
    write_text(root / "DuplicateVendor" / "process" / "second.json",
               "{\"name\":\"Duplicate Process\",\"type\":\"process\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"DUP-2\"}");

    PresetBundle bundle;
    REQUIRE_THROWS_AS(
        bundle.load_vendor_configs_from_json(
            root.string(), "DuplicateVendor",
            PresetBundle::LoadConfigBundleAttribute::LoadSystem,
            ForwardCompatibilitySubstitutionRule::Disable),
        ConfigurationError);
    REQUIRE(bundle.prints.find_preset("Duplicate Process") != nullptr);
    REQUIRE(bundle.prints.size() == 2);
}

TEST_CASE("Compatibility replacement modes distinguish never only-if and always",
          "[Preset][Current]")
{
    PresetBundle bundle;
    DynamicPrintConfig compatible = bundle.prints.default_preset().config;
    compatible.option<ConfigOptionStrings>("compatible_printers", true)->values =
        {"Active Printer"};
    bundle.prints.load_preset("", "Compatible", std::move(compatible), false);
    DynamicPrintConfig incompatible = bundle.prints.default_preset().config;
    incompatible.option<ConfigOptionStrings>("compatible_printers", true)
        ->values = {"Other Printer"};
    bundle.prints.load_preset("", "Incompatible", std::move(incompatible), true);

    DynamicPrintConfig printer = bundle.printers.default_preset().config;
    bundle.printers.load_preset("", "Active Printer", std::move(printer), true);
    const PresetWithVendorProfile active =
        bundle.printers.get_preset_with_vendor_profile(
            bundle.printers.get_edited_preset());

    bundle.prints.update_compatible(
        active, nullptr, PresetSelectCompatibleType::Never);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Incompatible");

    bundle.prints.get_edited_preset().is_compatible = false;
    bundle.prints.update_compatible(
        active, nullptr, PresetSelectCompatibleType::OnlyIfWasCompatible);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Incompatible");

    bundle.prints.update_compatible(
        active, nullptr, PresetSelectCompatibleType::Always);
    REQUIRE(bundle.prints.get_selected_preset_name() == "Compatible");
}

TEST_CASE("Resetting a bundle without deletion clears memory but retains user files",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-reset-keep");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetBundle bundle;
    bundle.prints.update_user_presets_directory(root.string(), "process");
    bundle.prints.get_edited_preset().version = *Semver::parse("1.0.0");
    bundle.prints.get_edited_preset().config.set("wall_loops", 8);
    bundle.prints.save_current_preset("Retained");
    const boost::filesystem::path retained(
        bundle.prints.path_for_preset(bundle.prints.get_selected_preset()));

    bundle.reset(false);

    REQUIRE(bundle.has_defauls_only());
    REQUIRE(bundle.vendors.empty());
    REQUIRE(bundle.filament_presets ==
            std::vector<std::string>{"Default Filament"});
    REQUIRE(boost::filesystem::is_regular_file(retained));

    PresetsConfigSubstitutions substitutions;
    bundle.prints.load_presets(root.string(), "process", substitutions,
                               ForwardCompatibilitySubstitutionRule::Disable);
    REQUIRE(bundle.prints.select_preset_by_name("Retained", false));
    REQUIRE(bundle.prints.get_selected_preset().config.opt_int("wall_loops") ==
            8);
}

TEST_CASE("A system load error resets old profiles and exposes no failed vendor",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root("contour-current-presets-reset-error");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);
    write_vendor_root(
        root, "GoodVendor",
        "[{\"name\":\"Good\",\"sub_path\":\"process/good.json\"}]");
    write_text(root / "GoodVendor" / "process" / "good.json",
               "{\"name\":\"Good Process\",\"type\":\"process\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"GOOD-1\"}");

    PresetBundle bundle;
    bundle.load_vendor_configs_from_json(
        root.string(), "GoodVendor",
        PresetBundle::LoadConfigBundleAttribute::LoadSystem,
        ForwardCompatibilitySubstitutionRule::Disable);
    write_text(root / "BrokenVendor.json",
               "{\"version\":\"invalid\",\"process_list\":[]}");

    REQUIRE_THROWS_AS(
        bundle.load_vendor_configs_from_json(
            root.string(), "BrokenVendor",
            PresetBundle::LoadConfigBundleAttribute::LoadSystem,
            ForwardCompatibilitySubstitutionRule::Disable),
        ConfigurationError);
    REQUIRE(bundle.has_defauls_only());
    REQUIRE(bundle.vendors.empty());
}

TEST_CASE("Filament-only vendor loading omits process and machine profiles",
          "[PresetBundle][Current]")
{
    const boost::filesystem::path root(
        "contour-current-presets-filament-only");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    write_vendor_root(
        root, "FilamentOnlyVendor",
        "[{\"name\":\"Process\",\"sub_path\":\"process/process.json\"}]",
        "[{\"name\":\"Filament\",\"sub_path\":\"filament/filament.json\"}]");
    write_text(root / "FilamentOnlyVendor" / "process" / "process.json",
               "{\"name\":\"Ignored Process\",\"type\":\"process\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"P-1\"}");
    write_text(root / "FilamentOnlyVendor" / "filament" / "filament.json",
               "{\"name\":\"Loaded Filament\",\"type\":\"filament\","
               "\"from\":\"system\",\"instantiation\":\"true\","
               "\"setting_id\":\"F-1\",\"filament_id\":\"MATERIAL-1\"}");

    PresetBundle bundle;
    const auto result = bundle.load_vendor_configs_from_json(
        root.string(), "FilamentOnlyVendor",
        PresetBundle::LoadConfigBundleAttribute::LoadFilamentOnly,
        ForwardCompatibilitySubstitutionRule::Disable);

    REQUIRE(result.second == 1);
    REQUIRE(bundle.prints.size() == 1);
    REQUIRE(bundle.filaments.size() == 2);
    const Preset *filament =
        bundle.filaments.find_preset("Loaded Filament");
    REQUIRE(filament != nullptr);
    REQUIRE(filament->is_user());
    REQUIRE(filament->filament_id.empty());
}

TEST_CASE("Clone duplicate presets honor custom directories and keep the active source",
          "[Preset][Current][Deep]")
{
    const boost::filesystem::path root("contour-current-presets-deep-clone");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetCollection presets = make_print_collection();
    presets.update_user_presets_directory(root.string(), "process");
    Preset &source =
        presets.load_preset("", "Clone Source", print_config(presets, 5), true);
    source.is_system = true;

    std::vector<std::string> failures;
    REQUIRE(presets.clone_presets(
        {&source}, failures,
        [](Preset &preset, Preset::Type &) {
            preset.name = "Clone Result";
        }));
    REQUIRE(failures.empty());
    REQUIRE(presets.get_selected_preset_name() == "Clone Source");

    const Preset *duplicate =
        presets.find_preset("Clone Result", false, true);
    REQUIRE(duplicate != nullptr);
    REQUIRE(duplicate->is_user());
    REQUIRE_FALSE(duplicate->is_project_embedded);
    REQUIRE(duplicate->inherits().empty());
    REQUIRE(duplicate->config.opt_int("wall_loops") == 5);
    const boost::filesystem::path duplicate_file =
        presets.path_for_preset(*duplicate);
    REQUIRE(duplicate_file ==
            boost::filesystem::absolute(root / "process" / "base" /
                                        "Clone Result.json"));
    REQUIRE(boost::filesystem::is_regular_file(duplicate_file));

    REQUIRE_FALSE(presets.clone_presets(
        {&source}, failures,
        [](Preset &preset, Preset::Type &) {
            preset.name = "Clone Result";
        }));
    REQUIRE(failures == std::vector<std::string>{"Clone Result"});
}

TEST_CASE("Renaming deleting and inheriting user presets preserves selection and files",
          "[Preset][Current][Deep]")
{
    const boost::filesystem::path root("contour-current-presets-deep-delete");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root);

    PresetCollection presets = make_print_collection();
    presets.update_user_presets_directory(root.string(), "process");
    presets.get_edited_preset().config.set("wall_loops", 3);
    presets.get_edited_preset().version = *Semver::parse("1.0.0");
    presets.save_current_preset("Root", true);
    const boost::filesystem::path root_file(
        presets.path_for_preset(presets.get_selected_preset()));
    REQUIRE(root_file.filename() == "Root.json");
    REQUIRE(root_file.parent_path().filename() == "base");

    presets.get_edited_preset().config.set("wall_loops", 7);
    presets.save_current_preset("Child");
    const boost::filesystem::path child_file(
        presets.path_for_preset(presets.get_selected_preset()));
    REQUIRE(presets.get_selected_preset().inherits() == "Root");
    REQUIRE(child_file.parent_path().filename() == "process");
    REQUIRE(boost::filesystem::is_regular_file(child_file));

    REQUIRE(presets.select_preset_by_name("Root", true));
    REQUIRE_FALSE(presets.delete_current_preset());
    REQUIRE(presets.get_selected_preset_name() == "Root");
    REQUIRE(boost::filesystem::is_regular_file(root_file));

    REQUIRE(presets.select_preset_by_name("Child", true));
    REQUIRE(presets.delete_current_preset());
    REQUIRE(presets.get_selected_preset_name() == "Root");
    REQUIRE_FALSE(boost::filesystem::exists(child_file));

    presets.get_edited_preset().config.set("wall_loops", 11);
    presets.save_current_preset("Renamed");
    const boost::filesystem::path renamed_file(
        presets.path_for_preset(presets.get_selected_preset()));
    REQUIRE(presets.select_preset_by_name("Root", true));
    REQUIRE(presets.delete_preset("Renamed"));
    REQUIRE(presets.get_selected_preset_name() == "Root");
    REQUIRE(boost::filesystem::is_regular_file(root_file));
    REQUIRE_FALSE(boost::filesystem::exists(renamed_file));
    REQUIRE(presets.delete_current_preset());
    REQUIRE(presets.get_selected_preset_name() == "Default Setting");
    REQUIRE_FALSE(boost::filesystem::exists(root_file));
    REQUIRE_FALSE(presets.delete_current_preset());
}

TEST_CASE("Active preset access dirty state and default suppression remain coherent",
          "[Preset][Current][Deep]")
{
    PresetCollection presets = make_print_collection();
    Preset &alpha =
        presets.load_preset("", "Alpha", print_config(presets, 2), true);
    presets.load_preset("", "Beta", print_config(presets, 4), false);

    const size_t alpha_idx = presets.get_selected_idx();
    presets.get_edited_preset().config.set("wall_loops", 9);
    REQUIRE(presets.preset(alpha_idx).config.opt_int("wall_loops") == 9);
    REQUIRE(presets.preset(alpha_idx, true).config.opt_int("wall_loops") == 2);
    REQUIRE(alpha.config.opt_int("wall_loops") == 2);
    REQUIRE(presets.update_dirty());
    REQUIRE(presets.get_selected_preset().is_dirty);
    REQUIRE(presets.get_edited_preset().is_dirty);
    REQUIRE_FALSE(presets.update_dirty());
    REQUIRE(presets.current_is_dirty());

    presets.select_preset_by_name("Alpha", true);
    REQUIRE_FALSE(presets.current_is_dirty());
    REQUIRE_FALSE(presets.saved_is_dirty());
    presets.get_edited_preset().config.set("wall_loops", 6);
    REQUIRE(presets.current_is_dirty());
    REQUIRE(presets.saved_is_dirty());
    presets.update_saved_preset_from_current_preset();
    REQUIRE_FALSE(presets.saved_is_dirty());

    presets.set_default_suppressed(true);
    REQUIRE(presets.is_default_suppressed());
    REQUIRE_FALSE(presets.default_preset().is_visible);
    REQUIRE(presets.num_visible() == 2);
    REQUIRE(presets.select_preset_by_name("Missing", true));
    REQUIRE(presets.get_selected_preset_name() == "Alpha");

    presets.set_default_suppressed(false);
    REQUIRE(presets.default_preset().is_visible);
    REQUIRE(presets.select_preset_by_name("Missing", false));
    REQUIRE(presets.get_selected_preset_name() == "Default Setting");
}

TEST_CASE("Compatibility APIs handle print lists conditions and printer aliases",
          "[Preset][Current][Deep]")
{
    Preset print(Preset::TYPE_PRINT, "Print");
    print.config.apply(FullPrintConfig::defaults());
    print.config.set("layer_height", 0.2);

    Preset filament(Preset::TYPE_FILAMENT, "Filament");
    filament.config.option<ConfigOptionStrings>("compatible_prints", true)
        ->values = {"Print"};
    filament.config.option<ConfigOptionStrings>("compatible_printers", true)
        ->values = {"Printer A", "Printer B"};

    Preset other_print(Preset::TYPE_PRINT, "Other Print");
    other_print.config.apply(FullPrintConfig::defaults());
    REQUIRE(is_compatible_with_print(PresetWithVendorProfile(filament, nullptr),
                                     PresetWithVendorProfile(print, nullptr),
                                     PresetWithVendorProfile(
                                         Preset(Preset::TYPE_PRINTER, "Printer A"),
                                         nullptr)));
    REQUIRE_FALSE(is_compatible_with_print(
        PresetWithVendorProfile(filament, nullptr),
        PresetWithVendorProfile(other_print, nullptr),
        PresetWithVendorProfile(
            Preset(Preset::TYPE_PRINTER, "Printer A"), nullptr)));
    REQUIRE(is_compatible_with_printer_names(
        PresetWithVendorProfile(filament, nullptr),
        {"Unrelated", "Printer B"}));
    REQUIRE_FALSE(is_compatible_with_printer_names(
        PresetWithVendorProfile(filament, nullptr), {"Unrelated"}));

    filament.config.option<ConfigOptionStrings>("compatible_prints", true)
        ->values.clear();
    filament.compatible_prints_condition() = "not valid {";
    REQUIRE(is_compatible_with_print(PresetWithVendorProfile(filament, nullptr),
                                     PresetWithVendorProfile(other_print,
                                                             nullptr),
                                     PresetWithVendorProfile(
                                         Preset(Preset::TYPE_PRINTER, "Printer A"),
                                         nullptr)));
}

TEST_CASE("External project loads de-duplicate and preserve modified active values",
          "[Preset][Current][Deep]")
{
    PresetCollection presets = make_print_collection();
    DynamicPrintConfig source_config = print_config(presets, 3);
    Preset &source =
        presets.load_preset("", "System Source", std::move(source_config), true);
    source.is_system = true;

    DynamicPrintConfig changed = source.config;
    changed.set("wall_loops", 9);
    auto existing = presets.load_external_preset(
        "model.3mf", "model.3mf", "System Source", changed, {},
        PresetCollection::LoadAndSelect::Always,
        *Semver::parse("1.2.3"));
    REQUIRE(existing.first != nullptr);
    REQUIRE_FALSE(existing.second == false);
    REQUIRE(existing.first->name == "System Source");
    REQUIRE(presets.get_edited_preset().config.opt_int("wall_loops") == 9);
    REQUIRE(presets.current_is_dirty());

    DynamicPrintConfig embedded = source.config;
    embedded.set("wall_loops", 12);
    auto loaded = presets.load_external_preset(
        "model.3mf", "model.3mf", "Embedded Print", embedded, {},
        PresetCollection::LoadAndSelect::Always,
        *Semver::parse("1.2.3"));
    REQUIRE(loaded.first != nullptr);
    REQUIRE(loaded.first->name == "Embedded Print(model.3mf)");
    REQUIRE(loaded.first->is_external);
    REQUIRE(loaded.first->is_project_embedded);
    REQUIRE_FALSE(loaded.first->is_user());
    REQUIRE(presets.get_selected_preset_name() == loaded.first->name);

    const size_t loaded_count = presets.size();
    auto repeated = presets.load_external_preset(
        "model.3mf", "model.3mf", "Embedded Print", embedded, {},
        PresetCollection::LoadAndSelect::Always,
        *Semver::parse("1.2.3"));
    REQUIRE(repeated.first == loaded.first);
    REQUIRE_FALSE(repeated.second);
    REQUIRE(presets.size() == loaded_count);
}

TEST_CASE("Current config export serializes active edits and invalid JSON safely",
          "[PresetBundle][Current][Deep]")
{
    const boost::filesystem::path root("contour-current-presets-deep-export");
    boost::filesystem::remove_all(root);
    const RemoveTree cleanup(root);
    boost::filesystem::create_directories(root / "out");
    boost::filesystem::create_directories(root / "presets");

    PresetBundle bundle;
    bundle.prints.update_user_presets_directory(
        (root / "presets").string(), "process");
    bundle.prints.get_edited_preset().version = *Semver::parse("1.0.0");
    bundle.prints.get_edited_preset().config.set("wall_loops", 5);
    bundle.prints.save_current_preset("Exported");
    bundle.prints.get_edited_preset().config.set("wall_loops", 13);

    int confirmations = 0;
    const std::vector<std::string> exported = bundle.export_current_configs(
        (root / "out").string(),
        [&confirmations](const std::string &) {
            ++confirmations;
            return 1;
        },
        true, false);
    REQUIRE(exported ==
            std::vector<std::string>{(root / "out" / "Exported.json").string()});
    const nlohmann::json profile = read_profile_json(root / "out" /
                                                     "Exported.json");
    REQUIRE(profile.at("name") == "Exported");
    REQUIRE(profile.at("wall_loops") == std::string("13"));
    REQUIRE(confirmations == 0);

    REQUIRE(bundle.export_current_configs(
                (root / "out").string(),
                [&confirmations](const std::string &) {
                    ++confirmations;
                    return 0;
                },
                true, false)
                .empty());
    REQUIRE(confirmations == 1);

    write_text(root / "malformed.json", "{\"version\":");
    REQUIRE_FALSE(get_version_from_json(
        (root / "malformed.json").string()).valid());
    std::vector<std::string> keys{"version", "name"};
    std::map<std::string, std::string> values;
    REQUIRE(get_values_from_json((root / "malformed.json").string(), keys,
                                 values) == 0);
    REQUIRE(values.empty());

    write_text(root / "metadata.json",
               "{\"version\":\"not-a-version\",\"name\":\"Metadata\"}");
    REQUIRE_FALSE(get_version_from_json(
        (root / "metadata.json").string()).valid());
    REQUIRE(get_values_from_json((root / "metadata.json").string(), keys,
                                 values) == 2);
    REQUIRE(values.at("version") == "not-a-version");
    REQUIRE(values.at("name") == "Metadata");
}
