#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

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
