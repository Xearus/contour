#include <catch2/catch.hpp>

#include <algorithm>
#include <fstream>
#include <set>

#include <boost/filesystem.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;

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

void require_size(const Vec3d &size, double x, double y, double z)
{
    REQUIRE(size.x() == Approx(x).margin(1e-5));
    REQUIRE(size.y() == Approx(y).margin(1e-5));
    REQUIRE(size.z() == Approx(z).margin(1e-5));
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

