#include <catch2/catch.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/Format/3mf.hpp"
#include "libslic3r/Format/AMF.hpp"
#include "libslic3r/Format/OBJ.hpp"
#include "libslic3r/Format/STL.hpp"
#include "libslic3r/Model.hpp"

#include <boost/filesystem.hpp>

#include <algorithm>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace Slic3r;

namespace {

class TemporaryPath {
public:
    explicit TemporaryPath(const std::string &pattern)
        : value(boost::filesystem::current_path() /
                boost::filesystem::unique_path(pattern))
    {
        boost::filesystem::remove(value);
    }

    ~TemporaryPath()
    {
        boost::system::error_code ignored;
        boost::filesystem::remove(value, ignored);
    }

    std::string string() const { return value.string(); }
    const char *c_str() const { return storage().c_str(); }

    boost::filesystem::path value;

private:
    const std::string &storage() const
    {
        cached = value.string();
        return cached;
    }

    mutable std::string cached;
};

void write_text(const boost::filesystem::path &path, const std::string &text)
{
    std::ofstream stream(path.string(), std::ios::binary);
    REQUIRE(stream.good());
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(stream.good());
}

void write_text(const TemporaryPath &path, const std::string &text)
{
    write_text(path.value, text);
}

void require_vector(const Vec3d &actual, const Vec3d &expected,
                    double margin = 1e-5)
{
    REQUIRE(actual.x() == Approx(expected.x()).margin(margin));
    REQUIRE(actual.y() == Approx(expected.y()).margin(margin));
    REQUIRE(actual.z() == Approx(expected.z()).margin(margin));
}

void require_size(const TriangleMesh &mesh, const Vec3d &expected,
                  double margin = 1e-5)
{
    require_vector(mesh.bounding_box().size(), expected, margin);
}

void require_cube(const ModelObject &object)
{
    REQUIRE(object.volumes.size() == 1);
    REQUIRE(object.volumes.front()->mesh().its.indices.size() == 12);
    require_size(object.volumes.front()->mesh(), Vec3d(2.0, 3.0, 4.0));
}

Model cube_model()
{
    Model model;
    ModelObject *object = model.add_object();
    object->name = "Contour Cube";
    ModelVolume *volume =
        object->add_volume(make_cube(2.0, 3.0, 4.0));
    volume->name = "cube volume";
    object->add_instance();
    return model;
}

DynamicPrintConfig deterministic_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set("wall_loops", 4);
    config.set_deserialize_strict("layer_height", "0.24");
    config.set_deserialize_strict("sparse_infill_pattern", "gyroid");
    config.set("enable_support", true);
    return config;
}

ConfigSubstitutionContext substitutions()
{
    return ConfigSubstitutionContext(
        ForwardCompatibilitySubstitutionRule::Disable);
}

const std::string &amf_cube()
{
    static const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<amf unit=\"millimeter\">\n"
        " <material id=\"red-pla\">\n"
        "  <metadata type=\"color\">#ff0000</metadata>\n"
        "  <metadata type=\"display\">Red PLA</metadata>\n"
        " </material>\n"
        " <object id=\"cube\">\n"
        "  <metadata type=\"name\">AMF Cube</metadata>\n"
        "  <mesh>\n"
        "   <vertices>\n"
        "    <vertex><coordinates><x>0</x><y>0</y><z>0</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>2</x><y>0</y><z>0</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>2</x><y>3</y><z>0</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>0</x><y>3</y><z>0</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>0</x><y>0</y><z>4</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>2</x><y>0</y><z>4</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>2</x><y>3</y><z>4</z></coordinates></vertex>\n"
        "    <vertex><coordinates><x>0</x><y>3</y><z>4</z></coordinates></vertex>\n"
        "   </vertices>\n"
        "   <volume materialid=\"red-pla\">\n"
        "    <metadata type=\"name\">AMF volume</metadata>\n"
        "    <triangle><v1>0</v1><v2>2</v2><v3>1</v3></triangle>\n"
        "    <triangle><v1>0</v1><v2>3</v2><v3>2</v3></triangle>\n"
        "    <triangle><v1>4</v1><v2>5</v2><v3>6</v3></triangle>\n"
        "    <triangle><v1>4</v1><v2>6</v2><v3>7</v3></triangle>\n"
        "    <triangle><v1>0</v1><v2>1</v2><v3>5</v3></triangle>\n"
        "    <triangle><v1>0</v1><v2>5</v2><v3>4</v3></triangle>\n"
        "    <triangle><v1>1</v1><v2>2</v2><v3>6</v3></triangle>\n"
        "    <triangle><v1>1</v1><v2>6</v2><v3>5</v3></triangle>\n"
        "    <triangle><v1>2</v1><v2>3</v2><v3>7</v3></triangle>\n"
        "    <triangle><v1>2</v1><v2>7</v2><v3>6</v3></triangle>\n"
        "    <triangle><v1>3</v1><v2>0</v2><v3>4</v3></triangle>\n"
        "    <triangle><v1>3</v1><v2>4</v2><v3>7</v3></triangle>\n"
        "   </volume>\n"
        "  </mesh>\n"
        " </object>\n"
        " <constellation>\n"
        "  <instance objectid=\"cube\"><deltax>11</deltax><deltay>-2</deltay></instance>\n"
        "  <instance objectid=\"cube\"><deltax>31</deltax><deltay>7</deltay></instance>\n"
        " </constellation>\n"
        "</amf>\n";
    return xml;
}

} // namespace

TEST_CASE("Current 3MF preserves cube volumes metadata and instances",
          "[MeshFormat][3MF][Current]")
{
    Model source = cube_model();
    ModelObject *object = source.objects.front();
    object->config.set("extruder", 2);

    ModelVolume *second =
        object->add_volume(make_cube(1.0, 2.0, 1.5));
    second->name = "second & metadata";
    second->set_offset(Vec3d(4.0, 1.0, 0.0));
    second->config.set("extruder", 3);

    ModelInstance *first = object->instances.front();
    first->set_offset(Vec3d(7.0, 8.0, 0.0));
    first->printable = true;
    ModelInstance *other = object->add_instance();
    other->set_offset(Vec3d(-13.0, 5.0, 0.0));
    other->set_scaling_factor(Vec3d(2.0, 1.0, 1.0));
    other->printable = false;

    const DynamicPrintConfig config = deterministic_config();
    const TemporaryPath output("contour-current-mesh-%%%%-%%%%.3mf");
    REQUIRE(store_3mf(output.string().c_str(), &source, &config, false,
                      nullptr, false));
    REQUIRE(boost::filesystem::file_size(output.value) > 0);

    Model loaded;
    DynamicPrintConfig loaded_config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext context = substitutions();
    REQUIRE(load_3mf(output.string().c_str(), loaded_config, context, &loaded,
                     true));
    REQUIRE(config.opt_int("wall_loops") == 4);
    REQUIRE(config.opt_bool("enable_support"));
    REQUIRE(config.option("sparse_infill_pattern")->serialize() == "gyroid");

    // The public 3MF loader expands each build item into its own ModelObject.
    REQUIRE(loaded.objects.size() == 2);
    for (const ModelObject *copy : loaded.objects) {
        REQUIRE(copy->name == "Contour Cube");
        REQUIRE(copy->instances.size() == 1);
        REQUIRE(copy->volumes.size() == 2);
        REQUIRE(copy->volumes[0]->name == "cube volume");
        REQUIRE(copy->volumes[0]->is_model_part());
        REQUIRE(copy->volumes[1]->name == "second & metadata");
        REQUIRE(copy->volumes[1]->is_model_part());
    }

    REQUIRE(loaded.objects[0]->instances[0]->printable);
    REQUIRE_FALSE(loaded.objects[1]->instances[0]->printable);
    const Vec3d first_min = loaded.objects[0]->instance_bounding_box(0).min;
    const Vec3d second_min = loaded.objects[1]->instance_bounding_box(0).min;
    REQUIRE(first_min.x() == Approx(7.0).margin(1e-5));
    REQUIRE(first_min.y() == Approx(8.0).margin(1e-5));
    REQUIRE(second_min.x() < -10.0);
}

TEST_CASE("Current OBJ overloads round trip deterministic cube meshes",
          "[MeshFormat][OBJ][Current]")
{
    Model source = cube_model();
    const std::vector<std::pair<
        std::string, std::function<bool(const char *)>>> writers = {
        {"mesh", [&source](const char *path) {
             TriangleMesh mesh = source.objects.front()->volumes.front()->mesh();
             return store_obj(path, &mesh);
         }},
        {"object", [&source](const char *path) {
             return store_obj(path, source.objects.front());
         }},
        {"model", [&source](const char *path) {
             return store_obj(path, &source);
         }},
    };

    for (const auto &writer : writers) {
        DYNAMIC_SECTION(writer.first)
        {
            const TemporaryPath output("contour-current-obj-%%%%-%%%%.obj");
            REQUIRE(writer.second(output.string().c_str()));
            REQUIRE(boost::filesystem::file_size(output.value) > 0);

            Model loaded;
            ObjInfo info;
            std::string message;
            REQUIRE(load_obj(output.string().c_str(), &loaded, info, message,
                             "Imported OBJ"));
            REQUIRE(message.empty());
            REQUIRE(loaded.objects.size() == 1);
            REQUIRE(loaded.objects.front()->name == "Imported OBJ");
            require_cube(*loaded.objects.front());
        }
    }
}

TEST_CASE("Current OBJ reads material and MakerLab metadata",
          "[MeshFormat][OBJ][Metadata][Current]")
{
    const TemporaryPath mtl("contour-current-material-%%%%-%%%%.mtl");
    const TemporaryPath obj("contour-current-material-%%%%-%%%%.obj");
    write_text(mtl, "newmtl contour_red\n"
                    "Ka 0.2 0 0\n"
                    "Kd 0.8 0.1 0.2\n"
                    "Tr 0.75\n");
    const std::string contents =
        "# region:US\n"
        "# ml_name:Contour Model\n"
        "# ml_file_id:model-42\n"
        "mtllib " + mtl.value.filename().string() + "\n"
        "v 0 0 0\nv 2 0 0\nv 2 3 0\nv 0 3 0\n"
        "v 0 0 4\nv 2 0 4\nv 2 3 4\nv 0 3 4\n"
        "usemtl contour_red\n"
        "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\n"
        "f 1 2 6\nf 1 6 5\nf 2 3 7\nf 2 7 6\n"
        "f 3 4 8\nf 3 8 7\nf 4 1 5\nf 4 5 8\n";
    write_text(obj, contents);

    TriangleMesh mesh;
    ObjInfo info;
    std::string message;
    REQUIRE(load_obj(obj.string().c_str(), &mesh, info, message));
    REQUIRE(message.empty());
    require_size(mesh, Vec3d(2.0, 3.0, 4.0));
    REQUIRE(info.ml_region == "US");
    REQUIRE(info.ml_name == "Contour Model");
    REQUIRE(info.ml_id == "model-42");
    REQUIRE(info.mtl_color_names.size() == 1);
    REQUIRE(info.mtl_color_names.front() == "contour_red");
    REQUIRE(info.face_colors.size() == 12);
    REQUIRE(info.is_single_mtl);
}

TEST_CASE("Current STL binary and ASCII save/load preserve cube geometry",
          "[MeshFormat][STL][Current]")
{
    Model source = cube_model();
    const std::vector<std::pair<std::string, bool>> encodings = {
        {"ascii", false},
        {"binary", true},
    };

    for (const auto &encoding : encodings) {
        DYNAMIC_SECTION(encoding.first)
        {
            const TemporaryPath output(
                "contour-current-stl-%%%%-%%%%." + encoding.first + ".stl");
            REQUIRE(store_stl(output.string().c_str(), &source,
                              encoding.second));
            REQUIRE(boost::filesystem::file_size(output.value) > 0);

            Model loaded;
            REQUIRE(load_stl(output.string().c_str(), &loaded, "Imported STL"));
            REQUIRE(loaded.objects.size() == 1);
            REQUIRE(loaded.objects.front()->name == "Imported STL");
            require_cube(*loaded.objects.front());

            Model default_name;
            REQUIRE(load_stl(output.string().c_str(), &default_name));
            REQUIRE(default_name.objects.front()->name ==
                    output.value.filename().string());
        }
    }
}

TEST_CASE("Current AMF loader restores materials volumes names and instances",
          "[MeshFormat][AMF][Current]")
{
    const TemporaryPath source("contour-current-amf-%%%%-%%%%.amf");
    write_text(source, amf_cube());

    Model model;
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext context = substitutions();
    bool uses_inches = true;
    REQUIRE(load_amf(source.string().c_str(), &config, &context, &model,
                     &uses_inches));
    REQUIRE_FALSE(uses_inches);
    REQUIRE(model.materials.size() == 1);
    REQUIRE(model.materials.at("red-pla")->attributes.at("color") ==
            "#ff0000");
    REQUIRE(model.materials.at("red-pla")->attributes.at("display") ==
            "Red PLA");

    REQUIRE(model.objects.size() == 2);
    REQUIRE(model.objects[0]->name == "AMF Cube");
    REQUIRE(model.objects[1]->name == "AMF Cube");
    for (const ModelObject *object : model.objects) {
        REQUIRE(object->instances.size() == 1);
        REQUIRE(object->volumes.size() == 1);
        REQUIRE(object->volumes.front()->name == "AMF volume");
        REQUIRE(object->volumes.front()->mesh().its.indices.size() == 12);
        require_size(object->volumes.front()->mesh(),
                     Vec3d(2.0, 3.0, 4.0));
        REQUIRE(object->volumes.front()->source.input_file == source.string());
    }
    require_vector(model.objects[0]->instances[0]->get_offset(),
                   Vec3d(11.0, -2.0, 0.0));
    require_vector(model.objects[1]->instances[0]->get_offset(),
                   Vec3d(31.0, 7.0, 0.0));
}

TEST_CASE("Current mesh format loaders reject invalid and truncated inputs",
          "[MeshFormat][Invalid][Current]")
{
    SECTION("3MF")
    {
        const TemporaryPath truncated(
            "contour-invalid-truncated-%%%%-%%%%.3mf");
        write_text(truncated, "PK\003\004truncated");
        Model model;
        DynamicPrintConfig config = deterministic_config();
        ConfigSubstitutionContext context = substitutions();
        REQUIRE_FALSE(load_3mf(truncated.string().c_str(), config, context,
                               &model, false));
    }

    SECTION("OBJ")
    {
        const TemporaryPath invalid("contour-invalid-%%%%-%%%%.obj");
        write_text(invalid, "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
                            "f 1 2 99\n");
        TriangleMesh mesh;
        ObjInfo info;
        std::string message;
        REQUIRE_FALSE(load_obj(invalid.string().c_str(), &mesh, info, message));
        REQUIRE_FALSE(message.empty());
        REQUIRE(mesh.empty());
    }

    SECTION("AMF")
    {
        const TemporaryPath truncated("contour-invalid-%%%%-%%%%.amf");
        write_text(truncated,
                   "<amf unit=\"millimeter\"><object id=\"broken\">");
        Model model;
        DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
        ConfigSubstitutionContext context = substitutions();
        REQUIRE_FALSE(load_amf(truncated.string().c_str(), &config, &context,
                               &model, nullptr));
    }

    SECTION("STL")
    {
        const TemporaryPath truncated("contour-invalid-%%%%-%%%%.stl");
        write_text(truncated, "solid incomplete\nfacet normal 0 0 1\n");
        Model model;
        REQUIRE_FALSE(load_stl(truncated.string().c_str(), &model));
        REQUIRE(model.objects.empty());
    }
}
