#include <catch2/catch.hpp>

#include <algorithm>
#include <utility>

#include <boost/filesystem.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Model.hpp"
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

    ~Loaded3mf() { release_PlateData_list(plates); }
};

struct RemoveFile {
    explicit RemoveFile(boost::filesystem::path path)
        : path(std::move(path))
    {
    }

    ~RemoveFile() { boost::filesystem::remove(path); }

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

boost::filesystem::path output_3mf_path(const std::string &name)
{
    return boost::filesystem::current_path() /
           boost::filesystem::path("contour-" + name + ".3mf");
}

void require_size(const Vec3d &size, double x, double y, double z)
{
    REQUIRE(size.x() == Approx(x).margin(1e-5));
    REQUIRE(size.y() == Approx(y).margin(1e-5));
    REQUIRE(size.z() == Approx(z).margin(1e-5));
}

} // namespace

TEST_CASE("Bambu 3MF loader reads the bundled box fixture",
          "[Format][3MF][Current]")
{
    const auto source_fixture =
        boost::filesystem::path(TEST_DATA_DIR) /
        boost::filesystem::path("test_3mf/Geräte/Büchse.3mf");
    const auto fixture = boost::filesystem::temp_directory_path() /
                         boost::filesystem::unique_path("contour-buchse-%%%%.3mf");
    boost::filesystem::copy_file(source_fixture, fixture);
    const RemoveFile cleanup(fixture);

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
    const boost::filesystem::path output = output_3mf_path("roundtrip");
    boost::filesystem::remove(output);
    const RemoveFile cleanup(output);
    const std::string output_string = output.string();

    StoreParams params;
    params.path = output_string.c_str();
    params.model = &source;
    params.config = &config;
    params.strategy = SaveStrategy::Zip64 | SaveStrategy::Silence;
    REQUIRE(store_bbs_3mf(params));
    REQUIRE(boost::filesystem::is_regular_file(output));
    REQUIRE(boost::filesystem::file_size(output) > 0);
    REQUIRE(is_bbs_project_3mf(output.string()));

    Loaded3mf loaded;
    REQUIRE(load_3mf(output, loaded));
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

