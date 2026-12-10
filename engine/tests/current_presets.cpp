#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

#include <fstream>

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"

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

void load_bundle_presets(PresetBundle &bundle)
{
    DynamicPrintConfig process = bundle.prints.default_preset().config;
    process.set("wall_loops", 4);
    bundle.prints.load_preset("", "Current Process", std::move(process));

    DynamicPrintConfig filament = bundle.filaments.default_preset().config;
    filament.option<ConfigOptionStrings>("filament_settings_id", true)->values = {
        "Current Filament"};
    bundle.filaments.load_preset("", "Current Filament", std::move(filament));

    DynamicPrintConfig printer = bundle.printers.default_preset().config;
    printer.set("printer_model", "Current Model");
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
                "printer_model") == "Current Model");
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
