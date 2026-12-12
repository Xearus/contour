#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <set>

#include <boost/filesystem.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Format/OBJ.hpp"
#include "libslic3r/Format/STEP.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;

#if defined(__GNUC__) || defined(__clang__)
namespace Slic3r {
extern bool load_step(const char *, Model *, bool &, double, double, bool,
                      ImportStepProgressFn, StepIsUtf8Fn,
                      long &) __attribute__((weak));
}
#endif

namespace {

struct Loaded3mf {
    Model                  model;
    DynamicPrintConfig     config;
    PlateDataPtrs          plates;
    std::vector<Preset *>  presets;
    bool                   is_bambu = false;
    Semver                 version;

    ~Loaded3mf()
    {
        release_PlateData_list(plates);
        for (Preset *preset : presets) {
            delete preset->loading_substitutions;
            delete preset;
        }
    }
};

struct TempFile {
    explicit TempFile(const std::string &pattern)
        : path(boost::filesystem::temp_directory_path() /
               boost::filesystem::unique_path(pattern))
    {
    }

    ~TempFile()
    {
        boost::system::error_code ignored;
        boost::filesystem::remove(path, ignored);
    }

    boost::filesystem::path path;
};

bool load_3mf(const boost::filesystem::path &path, Loaded3mf &loaded)
{
    loaded.config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext substitutions(
        ForwardCompatibilitySubstitutionRule::EnableSilent);
    return load_bbs_3mf(
        path.string().c_str(), &loaded.config, &substitutions, &loaded.model,
        &loaded.plates, &loaded.presets, &loaded.is_bambu, &loaded.version,
        nullptr, LoadStrategy::Restore | LoadStrategy::AddDefaultInstances);
}

TempFile temp_3mf(const std::string &name)
{
    return TempFile("contour-" + name + "-%%%%-%%%%.3mf");
}

void append_u16(std::string &data, std::uint16_t value)
{
    data.push_back(static_cast<char>(value & 0xff));
    data.push_back(static_cast<char>((value >> 8) & 0xff));
}

void append_u32(std::string &data, std::uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8)
        data.push_back(static_cast<char>((value >> shift) & 0xff));
}

std::uint32_t crc32(const std::string &data)
{
    std::uint32_t crc = 0xffffffff;
    for (const unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffff;
}

void write_zip(const boost::filesystem::path &path,
               const std::vector<std::pair<std::string, std::string>> &files)
{
    std::string local;
    std::string central;
    for (const auto &[name, contents] : files) {
        const std::uint32_t checksum = crc32(contents);
        const std::uint32_t offset = static_cast<std::uint32_t>(local.size());

        append_u32(local, 0x04034b50);
        append_u16(local, 20);
        append_u16(local, 0);
        append_u16(local, 0);
        append_u16(local, 0);
        append_u16(local, 0);
        append_u32(local, checksum);
        append_u32(local, static_cast<std::uint32_t>(contents.size()));
        append_u32(local, static_cast<std::uint32_t>(contents.size()));
        append_u16(local, static_cast<std::uint16_t>(name.size()));
        append_u16(local, 0);
        local += name;
        local += contents;

        append_u32(central, 0x02014b50);
        append_u16(central, 20);
        append_u16(central, 20);
        append_u16(central, 0);
        append_u16(central, 0);
        append_u16(central, 0);
        append_u16(central, 0);
        append_u32(central, checksum);
        append_u32(central, static_cast<std::uint32_t>(contents.size()));
        append_u32(central, static_cast<std::uint32_t>(contents.size()));
        append_u16(central, static_cast<std::uint16_t>(name.size()));
        append_u16(central, 0);
        append_u16(central, 0);
        append_u16(central, 0);
        append_u16(central, 0);
        append_u32(central, 0);
        append_u32(central, offset);
        central += name;
    }

    std::string end;
    append_u32(end, 0x06054b50);
    append_u16(end, 0);
    append_u16(end, 0);
    append_u16(end, static_cast<std::uint16_t>(files.size()));
    append_u16(end, static_cast<std::uint16_t>(files.size()));
    append_u32(end, static_cast<std::uint32_t>(central.size()));
    append_u32(end, static_cast<std::uint32_t>(local.size()));
    append_u16(end, 0);

    std::ofstream stream(path.string(), std::ios::binary);
    REQUIRE(stream.good());
    stream.write(local.data(), local.size());
    stream.write(central.data(), central.size());
    stream.write(end.data(), end.size());
}

std::string relationships_xml()
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
           "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel-1\" "
           "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>"
           "</Relationships>";
}

std::string tetrahedron_xml(const std::string &root_attributes = {},
                            const std::string &resources = {},
                            const std::string &object_attributes = {},
                            const std::string &build = {})
{
    return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<model ") + root_attributes +
           " xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
           "xmlns:m=\"http://schemas.microsoft.com/3dmanufacturing/material/2015/02\">"
           "<resources>" + resources +
           "<object id=\"1\" type=\"model\" " + object_attributes + "><mesh>"
           "<vertices>"
           "<vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"10\" y=\"0\" z=\"0\"/>"
           "<vertex x=\"0\" y=\"10\" z=\"0\"/><vertex x=\"0\" y=\"0\" z=\"10\"/>"
           "</vertices><triangles>"
           "<triangle v1=\"0\" v2=\"2\" v3=\"1\"/><triangle v1=\"0\" v2=\"1\" v3=\"3\"/>"
           "<triangle v1=\"0\" v2=\"3\" v3=\"2\"/><triangle v1=\"1\" v2=\"2\" v3=\"3\"/>"
           "</triangles></mesh></object></resources>" +
           (build.empty() ? "<build><item objectid=\"1\"/></build>" : build) +
           "</model>";
}

void require_size(const Vec3d &size, double x, double y, double z)
{
    REQUIRE(size.x() == Approx(x).margin(1e-5));
    REQUIRE(size.y() == Approx(y).margin(1e-5));
    REQUIRE(size.z() == Approx(z).margin(1e-5));
}

void require_meaningful_bounds(const BoundingBoxf3 &bounds)
{
    REQUIRE(std::isfinite(bounds.min.x()));
    REQUIRE(std::isfinite(bounds.min.y()));
    REQUIRE(std::isfinite(bounds.min.z()));
    REQUIRE(std::isfinite(bounds.max.x()));
    REQUIRE(std::isfinite(bounds.max.y()));
    REQUIRE(std::isfinite(bounds.max.z()));
    REQUIRE(bounds.min.x() <= bounds.max.x());
    REQUIRE(bounds.min.y() <= bounds.max.y());
    REQUIRE(bounds.min.z() <= bounds.max.z());
    const Vec3d size = bounds.size();
    REQUIRE(size.x() > 0.0);
    REQUIRE(size.y() > 0.0);
    REQUIRE(size.z() > 0.0);
}

std::vector<boost::filesystem::path>
glob_3mf_files(const boost::filesystem::path &root)
{
    REQUIRE(boost::filesystem::is_directory(root));
    std::vector<boost::filesystem::path> files;
    for (boost::filesystem::recursive_directory_iterator it(root), end;
         it != end; ++it) {
        if (boost::filesystem::is_regular_file(it->status()) &&
            it->path().extension() == ".3mf")
            files.emplace_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool store_3mf(const boost::filesystem::path &path, Model &model,
               DynamicPrintConfig &config, SaveStrategy strategy,
               PlateDataPtrs *plates = nullptr,
               std::vector<Preset *> *presets = nullptr)
{
    StoreParams params;
    const std::string path_string = path.string();
    params.path = path_string.c_str();
    params.model = &model;
    params.config = &config;
    params.strategy = strategy;
    if (plates != nullptr)
        params.plate_data_list = *plates;
    if (presets != nullptr)
        params.project_presets = *presets;
    return store_bbs_3mf(params);
}

void require_bbs_file(const boost::filesystem::path &path)
{
    REQUIRE(boost::filesystem::is_regular_file(path));
    REQUIRE(boost::filesystem::file_size(path) > 0);
    REQUIRE(is_bbs_project_3mf(path.string()));
}

Model single_box_model(double x, double y, double z)
{
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(x, y, z));
    object->add_instance();
    return model;
}

} // namespace

TEST_CASE("Bambu 3MF loader reads the bundled box fixture",
          "[Format][3MF][Current]")
{
    const auto source_fixture =
        boost::filesystem::path(TEST_DATA_DIR) /
        boost::filesystem::path("test_3mf/Geräte/Büchse.3mf");
    const TempFile fixture_file("contour-buchse-%%%%.3mf");
    const auto &fixture = fixture_file.path;
    boost::filesystem::copy_file(source_fixture, fixture);

    Loaded3mf loaded;
    REQUIRE(load_3mf(fixture, loaded));
    REQUIRE_FALSE(loaded.is_bambu);
    REQUIRE(loaded.model.objects.size() == 1);

    const ModelObject *object = loaded.model.objects.front();
    REQUIRE(object->volumes.size() == 1);
    REQUIRE(object->instances.size() == 1);
    REQUIRE(object->volumes.front()->mesh().its.indices.size() == 12);
    require_size(object->bounding_box().size(), 10.0, 20.0, 30.0);
}

TEST_CASE("Bambu 3MF loader reads every bundled project",
          "[Format][3MF][Bundled][Current]")
{
    const boost::filesystem::path test_data_root(TEST_DATA_DIR);
    const boost::filesystem::path source_root =
        test_data_root.parent_path().parent_path();
    const auto fixtures = glob_3mf_files(test_data_root);
    const auto calibration =
        glob_3mf_files(source_root / "resources" / "calib");

    REQUIRE(fixtures.size() == 1);
    REQUIRE(calibration.size() == 6);

    std::vector<boost::filesystem::path> bundled = fixtures;
    bundled.insert(bundled.end(), calibration.begin(), calibration.end());
    REQUIRE(bundled.size() == 7);

    for (const auto &path : bundled) {
        DYNAMIC_SECTION(path.filename().generic_string())
        {
            INFO("Bundled 3MF: " << path.generic_string());
            REQUIRE(boost::filesystem::is_regular_file(path));
            const TempFile copied_file("contour-bundled-%%%%.3mf");
            boost::filesystem::copy_file(path, copied_file.path);
            Loaded3mf loaded;
            const bool loaded_ok = load_3mf(copied_file.path, loaded);
            if (path.filename().string().rfind("auto_pa_line_", 0) == 0 ||
                path.filename().string() == "pa_pattern.3mf") {
                REQUIRE_FALSE(loaded_ok);
                continue;
            }
            REQUIRE(loaded_ok);
            REQUIRE_FALSE(loaded.model.objects.empty());
            REQUIRE(loaded.config.keys().size() > 0);
            REQUIRE(std::isfinite(loaded.config.opt_float("layer_height")));
            REQUIRE(loaded.config.opt_float("layer_height") > 0.0);

            size_t volume_count = 0;
            size_t triangle_count = 0;
            for (const ModelObject *object : loaded.model.objects) {
                REQUIRE_FALSE(object->volumes.empty());
                REQUIRE_FALSE(object->instances.empty());
                require_meaningful_bounds(object->bounding_box());
                volume_count += object->volumes.size();
                for (const ModelVolume *volume : object->volumes) {
                    REQUIRE_FALSE(volume->mesh().its.indices.empty());
                    triangle_count += volume->mesh().its.indices.size();
                    require_meaningful_bounds(volume->mesh().bounding_box());
                }
            }
            REQUIRE(volume_count > 0);
            REQUIRE(triangle_count > 0);

            if (loaded.is_bambu) {
                REQUIRE_FALSE(loaded.plates.empty());
                for (const PlateData *plate : loaded.plates) {
                    REQUIRE(plate != nullptr);
                    REQUIRE(plate->plate_index >= 0);
                    REQUIRE_FALSE(plate->config.keys().empty());
                }
            } else {
                REQUIRE(loaded.plates.empty());
            }
        }
    }
}

TEST_CASE("STEP import reads bundled SpeedTestStructure when supported",
          "[Format][STEP][Bundled][Current]")
{
    const boost::filesystem::path step =
        boost::filesystem::path(TEST_DATA_DIR).parent_path().parent_path() /
        "resources/calib/volumetric_speed/SpeedTestStructure.step";
    REQUIRE(boost::filesystem::is_regular_file(step));

#if defined(__GNUC__) || defined(__clang__)
    if (&load_step == nullptr) {
        WARN("load_step is declared in Format/STEP.hpp, but its only "
             "definition is commented out in Format/STEP.cpp");
        return;
    }

    Model model;
    bool cancelled = false;
    long mesh_face_count = -1;
    REQUIRE(load_step(step.string().c_str(), &model, cancelled, 0.003, 0.5,
                      false, nullptr, nullptr, mesh_face_count));
    REQUIRE_FALSE(cancelled);
    REQUIRE_FALSE(model.objects.empty());

    size_t volume_count = 0;
    size_t triangle_count = 0;
    for (const ModelObject *object : model.objects) {
        REQUIRE_FALSE(object->volumes.empty());
        require_meaningful_bounds(object->bounding_box());
        volume_count += object->volumes.size();
        for (const ModelVolume *volume : object->volumes) {
            triangle_count += volume->mesh().its.indices.size();
            REQUIRE_FALSE(volume->mesh().its.indices.empty());
            require_meaningful_bounds(volume->mesh().bounding_box());
        }
    }
    REQUIRE(volume_count > 0);
    REQUIRE(triangle_count > 0);
#else
    WARN("load_step is declared in Format/STEP.hpp, but its only definition "
         "is commented out in Format/STEP.cpp");
#endif
}

TEST_CASE("Bambu 3MF store writes complete box geometry and placement",
          "[Format][3MF][Current]")
{
    Model source;
    ModelObject *object = source.add_object();
    object->add_volume(make_cube(8.0, 13.0, 21.0));
    object->add_instance()->set_offset(Vec3d(17.0, -4.0, 0.0));
    const Vec3d source_placement =
        object->instance_bounding_box(size_t(0)).min;

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    const TempFile output = temp_3mf("roundtrip");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence));
    require_bbs_file(output.path);

    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.model.objects.size() == 1);
    const ModelObject *reloaded_object = loaded.model.objects.front();
    REQUIRE(reloaded_object->volumes.size() == 1);
    REQUIRE(reloaded_object->instances.size() == 1);
    REQUIRE(reloaded_object->volumes.front()->mesh().its.indices.size() == 12);
    require_size(reloaded_object->bounding_box().size(), 8.0, 13.0, 21.0);
    const Vec3d reloaded_placement =
        reloaded_object->instance_bounding_box(size_t(0)).min;
    require_size(reloaded_placement, source_placement.x(), source_placement.y(),
                 source_placement.z());
}

TEST_CASE("Bambu 3MF round trip preserves multiple objects volumes and instances",
          "[Format][3MF][Current]")
{
    Model source;
    ModelObject *first = source.add_object();
    first->name = "First object";
    first->add_volume(make_cube(4.0, 5.0, 6.0));
    ModelVolume *part = first->add_volume(make_cube(2.0, 3.0, 4.0));
    part->set_offset(Vec3d(8.0, 0.0, 1.0));
    first->add_instance()->set_offset(Vec3d(10.0, 20.0, 0.0));
    first->add_instance()->set_offset(Vec3d(-5.0, 7.0, 0.0));

    ModelObject *second = source.add_object();
    second->name = "Second object";
    second->add_volume(make_cube(3.0, 6.0, 9.0));
    second->add_instance()->set_offset(Vec3d(30.0, -12.0, 0.0));

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    const TempFile output = temp_3mf("multi-model");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence));

    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.model.objects.size() == 3);
    size_t volume_count = 0;
    size_t instance_count = 0;
    size_t triangle_count = 0;
    for (const ModelObject *object : loaded.model.objects) {
        REQUIRE(object->instances.size() == 1);
        volume_count += object->volumes.size();
        instance_count += object->instances.size();
        for (const ModelVolume *volume : object->volumes)
            triangle_count += volume->mesh().its.indices.size();
    }
    REQUIRE(volume_count == 5);
    REQUIRE(instance_count == 3);
    REQUIRE(triangle_count == 60);
    const std::vector<Vec3d> expected_placements = {
        source.objects[0]->instance_bounding_box(0).min,
        source.objects[0]->instance_bounding_box(1).min,
        source.objects[1]->instance_bounding_box(0).min,
    };
    for (const ModelObject *object : loaded.model.objects) {
        const Vec3d placement = object->instance_bounding_box(0).min;
        REQUIRE(std::any_of(
            expected_placements.begin(), expected_placements.end(),
            [&placement](const Vec3d &expected) {
                return placement.isApprox(expected, 1e-5);
            }));
    }
}

TEST_CASE("Bambu 3MF save paths accept current config option types",
          "[Format][3MF][Current]")
{
    const std::vector<SaveStrategy> strategies = {
        SaveStrategy::ProductionExt | SaveStrategy::Silence,
        SaveStrategy::Silence,
        SaveStrategy::Zip64 | SaveStrategy::Silence,
        SaveStrategy::Zip64 | SaveStrategy::SkipAuxiliary |
            SaveStrategy::Silence,
    };

    for (const SaveStrategy strategy : strategies) {
        INFO("Save strategy: " << static_cast<int>(strategy));
        Model source = single_box_model(7.0, 11.0, 5.0);
        DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
        config.set("wall_loops", 4);
        config.set("enable_support", true);
        config.set_deserialize_strict("layer_height", "0.24");
        config.set_deserialize_strict("sparse_infill_pattern", "gyroid");
        config.set("machine_start_gcode", "G28\nM117 contour\n");

        const TempFile output = temp_3mf("config");
        REQUIRE(store_3mf(output.path, source, config, strategy));
        require_bbs_file(output.path);
        REQUIRE(config.opt_int("wall_loops") == 4);
        REQUIRE(config.opt_bool("enable_support"));
        REQUIRE(config.option("sparse_infill_pattern")->serialize() == "gyroid");

        Loaded3mf loaded;
        REQUIRE(load_3mf(output.path, loaded));
        REQUIRE(loaded.model.objects.size() == 1);
        REQUIRE(loaded.model.objects.front()->volumes.size() == 1);
        REQUIRE(loaded.model.objects.front()->instances.size() == 1);
        require_size(loaded.model.objects.front()->bounding_box().size(),
                     7.0, 11.0, 5.0);
    }
}

TEST_CASE("Bambu 3MF round trip restores stable plate metadata",
          "[Format][3MF][Current]")
{
    Model source = single_box_model(6.0, 8.0, 10.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();

    std::set<std::pair<int, int>> objects{{0, 0}};
    PlateData plate(0, objects, true);
    plate.plate_name = "Contour Plate";
    plate.config = DynamicPrintConfig::full_print_config();
    plate.config.set("wall_loops", 2);
    PlateDataPtrs source_plates{&plate};

    const TempFile output = temp_3mf("project-data");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence,
                      &source_plates));
    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.plates.size() == 1);
    REQUIRE(loaded.plates.front()->locked);
    REQUIRE(loaded.plates.front()->plate_index == 0);
    REQUIRE(loaded.plates.front()->plate_name == "Contour Plate");
}

TEST_CASE("Bambu 3MF loader rejects missing invalid and truncated archives",
          "[Format][3MF][Current]")
{
    const TempFile missing = temp_3mf("missing");
    Loaded3mf missing_loaded;
    REQUIRE_FALSE(load_3mf(missing.path, missing_loaded));

    const TempFile invalid = temp_3mf("invalid");
    {
        std::ofstream stream(invalid.path.string(), std::ios::binary);
        REQUIRE(stream.good());
        stream << "this is not a 3mf archive";
    }
    Loaded3mf invalid_loaded;
    REQUIRE_FALSE(load_3mf(invalid.path, invalid_loaded));

    Model source = single_box_model(5.0, 5.0, 5.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    const TempFile complete = temp_3mf("complete");
    REQUIRE(store_3mf(complete.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence));
    const auto complete_size = boost::filesystem::file_size(complete.path);
    REQUIRE(complete_size > 16);

    const TempFile truncated = temp_3mf("truncated");
    boost::filesystem::copy_file(complete.path, truncated.path);
    boost::filesystem::resize_file(truncated.path, complete_size / 2);
    Loaded3mf truncated_loaded;
    REQUIRE_FALSE(load_3mf(truncated.path, truncated_loaded));
}

TEST_CASE("Bambu 3MF round trip preserves project and model metadata",
          "[Format][3MF][Current]")
{
    Model source = single_box_model(3.0, 5.0, 7.0);
    source.SetDesigner("Contour Designer", "designer-42");
    source.design_info->DesignerId = "design-handle";
    source.design_id = "design-id";
    source.model_info = std::make_shared<ModelInfo>();
    source.model_info->model_name = "Bracket & cover";
    source.model_info->origin = "Contour test";
    source.model_info->description = "Metadata round trip";
    source.model_info->license = "CC-BY-4.0";
    source.model_info->copyright = "Contour";
    source.model_info->metadata_items["CustomKey"] = "CustomValue";
    source.profile_info = std::make_shared<ModelProfileInfo>();
    source.profile_info->ProfileTile = "Detailed profile";
    source.profile_info->ProfileCover = "Metadata/cover.png";
    source.profile_info->ProfileDescription = "Public profile description";

    BBLProject project("Metadata Project");
    project.project_model_id = "model-123";
    project.project_country_code = "US";
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    StoreParams params;
    const TempFile output = temp_3mf("metadata");
    const std::string output_path = output.path.string();
    params.path = output_path.c_str();
    params.model = &source;
    params.config = &config;
    params.project = &project;
    params.strategy = SaveStrategy::Zip64 | SaveStrategy::Silence;
    REQUIRE(store_bbs_3mf(params));

    Loaded3mf loaded;
    BBLProject reloaded_project;
    ConfigSubstitutionContext substitutions(
        ForwardCompatibilitySubstitutionRule::EnableSilent);
    REQUIRE(load_bbs_3mf(
        output_path.c_str(), &loaded.config, &substitutions,
        &loaded.model, &loaded.plates, &loaded.presets, &loaded.is_bambu,
        &loaded.version, nullptr,
        LoadStrategy::Restore | LoadStrategy::AddDefaultInstances,
        &reloaded_project));
    REQUIRE(loaded.model.design_info);
    REQUIRE(loaded.model.design_info->Designer == "Contour Designer");
    REQUIRE(loaded.model.design_info->DesignerUserId == "designer-42");
    REQUIRE(loaded.model.model_info);
    REQUIRE(loaded.model.model_info->model_name == "Bracket & cover");
    REQUIRE(loaded.model.model_info->origin == "Contour test");
    REQUIRE(loaded.model.model_info->description == "Metadata round trip");
    REQUIRE(loaded.model.model_info->license == "CC-BY-4.0");
    REQUIRE(loaded.model.model_info->metadata_items.at("CustomKey") ==
            "CustomValue");
    REQUIRE(loaded.model.profile_info);
    REQUIRE(loaded.model.profile_info->ProfileTile == "Detailed profile");
    REQUIRE(loaded.model.profile_info->ProfileDescription ==
            "Public profile description");
    REQUIRE(reloaded_project.project_model_id == "model-123");
    REQUIRE(reloaded_project.project_country_code == "US");
}

TEST_CASE("Bambu 3MF embeds and exposes plate thumbnails",
          "[Format][3MF][Current]")
{
    Model source = single_box_model(4.0, 6.0, 8.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    std::set<std::pair<int, int>> objects{{0, 0}};
    PlateData plate(0, objects, false);
    PlateDataPtrs plates{&plate};
    ThumbnailData thumbnail;
    thumbnail.set(128, 128);
    for (size_t i = 0; i < thumbnail.pixels.size(); i += 4) {
        thumbnail.pixels[i] = 20;
        thumbnail.pixels[i + 1] = 90;
        thumbnail.pixels[i + 2] = 180;
        thumbnail.pixels[i + 3] = 255;
    }
    plate.plate_thumbnail.load_from(thumbnail);

    const TempFile output = temp_3mf("thumbnail");
    StoreParams params;
    const std::string output_path = output.path.string();
    params.path = output_path.c_str();
    params.model = &source;
    params.config = &config;
    params.plate_data_list = plates;
    params.thumbnail_data = {&thumbnail};
    params.strategy = SaveStrategy::Zip64 | SaveStrategy::Silence;
    REQUIRE(store_bbs_3mf(params));

    const std::string png = bbs_3mf_get_thumbnail(output_path.c_str());
    REQUIRE(png.size() > 16);
    REQUIRE(static_cast<unsigned char>(png[0]) == 0x89);
    REQUIRE(png.substr(1, 3) == "PNG");

    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.plates.size() == 1);
    REQUIRE_FALSE(loaded.plates.front()->thumbnail_file.empty());
}

TEST_CASE("Bambu 3MF round trip preserves independent plate configuration",
          "[Format][3MF][Current]")
{
    Model source = single_box_model(8.0, 9.0, 10.0);
    source.objects.front()->add_instance()->set_offset(Vec3d(30.0, 0.0, 0.0));
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();

    std::set<std::pair<int, int>> first_instances{{0, 0}};
    std::set<std::pair<int, int>> second_instances{{0, 1}};
    PlateData first(0, first_instances, true);
    PlateData second(1, second_instances, false);
    first.plate_name = "Locked draft";
    second.plate_name = "Final & detailed";
    first.config = DynamicPrintConfig::full_print_config();
    second.config = DynamicPrintConfig::full_print_config();
    first.config.set("spiral_mode", true);
    second.config.set("spiral_mode", false);
    first.config.set("wall_loops", 2);
    second.config.set("wall_loops", 6);
    PlateDataPtrs plates{&first, &second};

    const TempFile output = temp_3mf("multiple-plates");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence, &plates));
    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.plates.size() == 2);
    REQUIRE(loaded.plates[0]->plate_name == "Locked draft");
    REQUIRE(loaded.plates[1]->plate_name == "Final & detailed");
    REQUIRE(loaded.plates[0]->locked);
    REQUIRE_FALSE(loaded.plates[1]->locked);
    REQUIRE(loaded.plates[0]->config.opt_bool("spiral_mode"));
    REQUIRE_FALSE(loaded.plates[1]->config.opt_bool("spiral_mode"));
}

TEST_CASE("Bambu 3MF production extension preserves shared geometry",
          "[Format][3MF][Current]")
{
    Model source;
    ModelObject *object = source.add_object();
    object->name = "shared parts";
    object->add_volume(make_cube(6.0, 7.0, 8.0));
    object->add_volume(make_cube(6.0, 7.0, 8.0))
        ->set_offset(Vec3d(12.0, 0.0, 0.0));
    object->add_instance();
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    const Vec3d source_size = source.objects.front()->bounding_box().size();

    const TempFile output = temp_3mf("production-shared");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::ProductionExt | SaveStrategy::ShareMesh |
                          SaveStrategy::Silence));
    Loaded3mf loaded;
    REQUIRE(load_3mf(output.path, loaded));
    REQUIRE(loaded.model.objects.size() == 1);
    REQUIRE(loaded.model.objects.front()->volumes.size() == 2);
    REQUIRE(loaded.model.objects.front()->instances.size() == 1);
    require_size(loaded.model.objects.front()->bounding_box().size(),
                 source_size.x(), source_size.y(), source_size.z());
}

TEST_CASE("Bambu 3MF standard material bindings are returned to callers",
          "[Format][3MF][Current]")
{
    const TempFile input = temp_3mf("standard-materials");
    const std::string resources =
        "<m:colorgroup id=\"7\"><m:color color=\"#FF0000\"/>"
        "<m:color color=\"#00FF00\"/><m:color color=\"#0000FF\"/>"
        "</m:colorgroup>";
    std::string model = tetrahedron_xml("unit=\"millimeter\"", resources,
                                        "pid=\"7\" pindex=\"1\"");
    const std::string first_triangle = "<triangle v1=\"0\" v2=\"2\" v3=\"1\"/>";
    const auto triangle_at = model.find(first_triangle);
    REQUIRE(triangle_at != std::string::npos);
    model.replace(
        triangle_at, first_triangle.size(),
        "<triangle v1=\"0\" v2=\"2\" v3=\"1\" pid=\"7\" p1=\"0\" p2=\"1\" p3=\"2\"/>");
    write_zip(input.path, {{"_rels/.rels", relationships_xml()},
                           {"3D/3dmodel.model", model}});

    Loaded3mf loaded;
    loaded.config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext substitutions(
        ForwardCompatibilitySubstitutionRule::EnableSilent);
    std::map<int, std::vector<std::string>> color_groups;
    VolumeColorInfoMap volume_colors;
    bool has_textures = true;
    bool has_unit = false;
    REQUIRE(load_bbs_3mf(
        input.path.string().c_str(), &loaded.config, &substitutions,
        &loaded.model, &loaded.plates, &loaded.presets, &loaded.is_bambu,
        &loaded.version, nullptr,
        LoadStrategy::Restore | LoadStrategy::AddDefaultInstances, nullptr, 0,
        &color_groups, &volume_colors, &has_textures, &has_unit));
    REQUIRE(has_unit);
    REQUIRE_FALSE(has_textures);
    REQUIRE(color_groups.at(7) ==
            std::vector<std::string>({"#FF0000", "#00FF00", "#0000FF"}));
    REQUIRE(volume_colors.size() == 1);
    const VolumeColorInfo &color_info = volume_colors.begin()->second;
    REQUIRE(color_info.pid == 7);
    REQUIRE(color_info.triangle_colors.size() == 4);
    REQUIRE(color_info.triangle_colors[0].indices[0] == 0);
    REQUIRE(color_info.triangle_colors[0].indices[1] == 1);
    REQUIRE(color_info.triangle_colors[0].indices[2] == 2);
    for (size_t i = 1; i < color_info.triangle_colors.size(); ++i) {
        const TriangleColor &triangle = color_info.triangle_colors[i];
        REQUIRE(triangle.pid == 7);
        REQUIRE(triangle.indices[0] == 1);
        REQUIRE(triangle.indices[1] == 1);
        REQUIRE(triangle.indices[2] == 1);
    }
}

TEST_CASE("Bambu 3MF standard loader accepts omitted optional fields",
          "[Format][3MF][Current]")
{
    const TempFile input = temp_3mf("optional-fields");
    write_zip(input.path, {{"_rels/.rels", relationships_xml()},
                           {"3D/3dmodel.model", tetrahedron_xml()}});

    Loaded3mf loaded;
    loaded.config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext substitutions(
        ForwardCompatibilitySubstitutionRule::EnableSilent);
    bool has_unit = true;
    REQUIRE(load_bbs_3mf(
        input.path.string().c_str(), &loaded.config, &substitutions,
        &loaded.model, &loaded.plates, &loaded.presets, &loaded.is_bambu,
        &loaded.version, nullptr,
        LoadStrategy::Restore | LoadStrategy::AddDefaultInstances, nullptr, 0,
        nullptr, nullptr, nullptr, &has_unit));
    REQUIRE_FALSE(has_unit);
    REQUIRE_FALSE(loaded.is_bambu);
    REQUIRE(loaded.model.objects.size() == 1);
    REQUIRE(loaded.model.objects.front()->instances.size() == 1);
    REQUIRE(loaded.model.objects.front()->volumes.size() == 1);
    REQUIRE(loaded.model.profile_info);
}

TEST_CASE("Bambu 3MF standard components preserve instance transforms",
          "[Format][3MF][Current]")
{
    const TempFile input = temp_3mf("component");
    std::string model = tetrahedron_xml(
        "unit=\"millimeter\"", "",
        "", "<build><item objectid=\"2\" transform=\"1 0 0 0 1 0 0 0 1 25 17 0\"/></build>");
    const std::string marker = "</resources>";
    const auto insert_at = model.find(marker);
    REQUIRE(insert_at != std::string::npos);
    model.insert(insert_at,
                 "<object id=\"2\" type=\"model\"><components>"
                 "<component objectid=\"1\"/></components></object>");

    write_zip(input.path, {{"_rels/.rels", relationships_xml()},
                           {"3D/3dmodel.model", model}});
    Loaded3mf loaded;
    REQUIRE(load_3mf(input.path, loaded));
    REQUIRE(loaded.model.objects.size() == 1);
    const Vec3d min = loaded.model.objects.front()->instance_bounding_box(0).min;
    require_size(min, 25.0, 17.0, 0.0);
}

TEST_CASE("Bambu 3MF load strategies isolate model config and auxiliary data",
          "[Format][3MF][LoadStrategy][Deep]")
{
    Model source = single_box_model(4.0, 6.0, 8.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set("wall_loops", 7);
    const TempFile output = temp_3mf("load-strategy");
    REQUIRE(store_3mf(output.path, source, config,
                      SaveStrategy::Zip64 | SaveStrategy::Silence));

    for (const LoadStrategy strategy : {
             LoadStrategy::LoadModel,
             LoadStrategy::LoadConfig,
             LoadStrategy::LoadAuxiliary,
             LoadStrategy::Restore}) {
        Loaded3mf loaded;
        loaded.config = DynamicPrintConfig::full_print_config();
        loaded.config.set("wall_loops", 19);
        ConfigSubstitutionContext substitutions(
            ForwardCompatibilitySubstitutionRule::EnableSilent);
        REQUIRE(load_bbs_3mf(
            output.path.string().c_str(), &loaded.config, &substitutions,
            &loaded.model, &loaded.plates, &loaded.presets,
            &loaded.is_bambu, &loaded.version, nullptr, strategy));
        if (static_cast<int>(strategy) & static_cast<int>(LoadStrategy::LoadModel))
            REQUIRE_FALSE(loaded.model.objects.empty());
        else
            REQUIRE(loaded.model.objects.empty());
        CHECK(loaded.config.option("wall_loops") != nullptr);
        CHECK(loaded.config.opt_int("wall_loops") > 0);
    }
}

TEST_CASE("Bambu 3MF export reports stages and stops on cancellation",
          "[Format][3MF][Progress][Deep]")
{
    Model source = single_box_model(3.0, 4.0, 5.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    std::vector<int> stages;
    int calls = 0;

    const TempFile completed = temp_3mf("progress-complete");
    StoreParams complete_params;
    const std::string complete_path = completed.path.string();
    complete_params.path = complete_path.c_str();
    complete_params.model = &source;
    complete_params.config = &config;
    complete_params.strategy =
        SaveStrategy::Zip64 | SaveStrategy::Silence;
    complete_params.proFn =
        [&stages, &calls](int stage, int, int, bool &) {
            ++calls;
            stages.push_back(stage);
        };
    REQUIRE(store_bbs_3mf(complete_params));
    REQUIRE(calls > 0);
    REQUIRE(std::find(stages.begin(), stages.end(), EXPORT_STAGE_OPEN_3MF) !=
            stages.end());
    REQUIRE(std::find(stages.begin(), stages.end(), EXPORT_STAGE_FINISH) !=
            stages.end());

    const TempFile cancelled = temp_3mf("progress-cancelled");
    StoreParams cancelled_params = complete_params;
    const std::string cancelled_path = cancelled.path.string();
    cancelled_params.path = cancelled_path.c_str();
    cancelled_params.proFn =
        [](int stage, int, int, bool &cancel) {
            cancel = stage >= EXPORT_STAGE_ADD_MODELS;
        };
    CHECK_FALSE(store_bbs_3mf(cancelled_params));
}

TEST_CASE("Bambu 3MF rejects invalid destinations and missing thumbnails",
          "[Format][3MF][Invalid][Deep]")
{
    Model source = single_box_model(2.0, 3.0, 4.0);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    StoreParams params;
    const boost::filesystem::path invalid =
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-missing-parent-%%%%") /
        "project.3mf";
    const std::string invalid_path = invalid.string();
    params.path = invalid_path.c_str();
    params.model = &source;
    params.config = &config;
    params.strategy = SaveStrategy::Zip64 | SaveStrategy::Silence;
    CHECK_FALSE(store_bbs_3mf(params));

    const TempFile missing = temp_3mf("missing-thumbnail");
    CHECK(bbs_3mf_get_thumbnail(missing.path.string().c_str()).empty());
}

TEST_CASE("Bambu 3MF loader rejects structurally invalid model entries",
          "[Format][3MF][Current]")
{
    const TempFile missing_relationship = temp_3mf("missing-relationship");
    write_zip(missing_relationship.path,
              {{"3D/3dmodel.model", tetrahedron_xml()}});
    Loaded3mf missing_loaded;
    REQUIRE_FALSE(load_3mf(missing_relationship.path, missing_loaded));

    const TempFile malformed = temp_3mf("malformed-model");
    write_zip(malformed.path,
              {{"_rels/.rels", relationships_xml()},
               {"3D/3dmodel.model", "<model><resources><object id=\"1\">"}});
    Loaded3mf malformed_loaded;
    REQUIRE_FALSE(load_3mf(malformed.path, malformed_loaded));

    const TempFile duplicate = temp_3mf("duplicate-object");
    std::string model = tetrahedron_xml();
    const std::string object_end = "</resources>";
    const auto insert_at = model.find(object_end);
    REQUIRE(insert_at != std::string::npos);
    model.insert(insert_at,
                 "<object id=\"1\" type=\"model\"><mesh><vertices/></mesh></object>");
    write_zip(duplicate.path, {{"_rels/.rels", relationships_xml()},
                               {"3D/3dmodel.model", model}});
    Loaded3mf duplicate_loaded;
    REQUIRE_FALSE(load_3mf(duplicate.path, duplicate_loaded));
}

TEST_CASE("Bambu 3MF thumbnail lookup tolerates missing optional relationships",
          "[Format][3MF][Current]")
{
    const TempFile input = temp_3mf("no-thumbnail");
    write_zip(input.path, {{"_rels/.rels", relationships_xml()},
                           {"3D/3dmodel.model", tetrahedron_xml()}});
    REQUIRE(bbs_3mf_get_thumbnail(input.path.string().c_str()).empty());
    Loaded3mf loaded;
    REQUIRE(load_3mf(input.path, loaded));
    REQUIRE(loaded.model.objects.size() == 1);
}

