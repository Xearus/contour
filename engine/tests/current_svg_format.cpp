#include <catch2/catch.hpp>

#include "libslic3r/Format/svg.hpp"
#include "libslic3r/Model.hpp"

#include <boost/filesystem.hpp>

#include <fstream>
#include <string>

using namespace Slic3r;

namespace {

class TemporarySvg
{
public:
    explicit TemporarySvg(const std::string &contents)
        : path_(boost::filesystem::current_path() /
                boost::filesystem::unique_path(
                    "contour-current-svg-%%%%-%%%%.svg"))
    {
        std::ofstream output(path_.string(), std::ios::binary);
        REQUIRE(output.good());
        output << contents;
        REQUIRE(output.good());
    }

    ~TemporarySvg()
    {
        boost::system::error_code ignored;
        boost::filesystem::remove(path_, ignored);
    }

    const char *c_str() const
    {
        path_string_ = path_.string();
        return path_string_.c_str();
    }

private:
    boost::filesystem::path path_;
    mutable std::string path_string_;
};

void require_size(const BoundingBoxf3 &bounds, const Vec3d &size,
                  double margin = 2e-3)
{
    CHECK(bounds.size().x() == Approx(size.x()).margin(margin));
    CHECK(bounds.size().y() == Approx(size.y()).margin(margin));
    CHECK(bounds.size().z() == Approx(size.z()).margin(margin));
}

ModelObject &require_single_volume(Model &model)
{
    REQUIRE(model.objects.size() == 1);
    ModelObject *object = model.objects.front();
    REQUIRE(object->volumes.size() == 1);
    return *object;
}

Model load_successfully(const char *path)
{
    Model model;
    std::string message;
    REQUIRE(load_svg(path, &model, message));
    REQUIRE(message.empty());
    return model;
}

} // namespace

TEST_CASE("Current SVG loader extrudes a simple closed path",
          "[Format][SVG][Current]")
{
    const TemporarySvg svg(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "width=\"20mm\" height=\"14mm\" viewBox=\"0 0 20 14\">"
        "<defs><linearGradient id=\"flat\"><stop offset=\"0\" "
        "stop-color=\"#000\"/></linearGradient></defs>"
        "<path d=\"M 2 3 H 17 V 11 H 2 Z\" fill=\"url(#flat)\"/>"
        "</svg>");
    Model model = load_successfully(svg.c_str());
    ModelObject &object = require_single_volume(model);

    CHECK(object.volumes.front()->mesh().its.indices.size() > 0);
    require_size(object.volumes.front()->mesh().bounding_box(),
                 Vec3d(15., 8., 10.));
}

TEST_CASE("Current SVG loader applies group transforms before extrusion",
          "[Format][SVG][Transform][Current]")
{
    const TemporarySvg svg(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "width=\"30mm\" height=\"24mm\" viewBox=\"0 0 30 24\">"
        "<defs><linearGradient id=\"flat\"><stop offset=\"0\" "
        "stop-color=\"#000\"/></linearGradient></defs>"
        "<g transform=\"translate(6 4)\">"
        "<path d=\"M 2 3 H 12 V 13 H 2 Z\" fill=\"url(#flat)\"/>"
        "</g></svg>");
    Model model = load_successfully(svg.c_str());
    ModelObject &object = require_single_volume(model);

    require_size(object.volumes.front()->mesh().bounding_box(),
                 Vec3d(10., 10., 10.));
}

TEST_CASE("Current SVG loader preserves filled compound path holes",
          "[Format][SVG][Hole][Current]")
{
    const TemporarySvg svg(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "width=\"20mm\" height=\"20mm\" viewBox=\"0 0 20 20\">"
        "<defs><linearGradient id=\"flat\"><stop offset=\"0\" "
        "stop-color=\"#fff\"/></linearGradient></defs>"
        "<path fill=\"url(#flat)\" fill-rule=\"evenodd\" d=\""
        "M 1 1 H 19 V 19 H 1 Z "
        "M 6 6 V 14 H 14 V 6 Z\"/>"
        "</svg>");
    Model model = load_successfully(svg.c_str());
    ModelObject &object = require_single_volume(model);
    TriangleMesh mesh = object.volumes.front()->mesh();

    require_size(mesh.bounding_box(), Vec3d(18., 18., 10.));
    CHECK(mesh.volume() == Approx(2600.).margin(8.));
}

TEST_CASE("Current SVG loader expands strokes and imports filled paths",
          "[Format][SVG][Paint][Current]")
{
    const TemporarySvg stroked(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "width=\"20mm\" height=\"20mm\" viewBox=\"0 0 20 20\">"
        "<path d=\"M 4 4 H 14 V 14 H 4 Z\" fill=\"none\" stroke=\"#000\" "
        "stroke-width=\"2\" stroke-linejoin=\"miter\"/>"
        "</svg>");
    Model model = load_successfully(stroked.c_str());
    ModelObject &object = require_single_volume(model);
    require_size(object.volumes.front()->mesh().bounding_box(),
                 Vec3d(12., 12., 10.), 3e-3);

    const TemporarySvg filled(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" "
        "width=\"20mm\" height=\"20mm\" viewBox=\"0 0 20 20\">"
        "<defs><radialGradient id=\"paint\"><stop offset=\"0\" "
        "stop-color=\"#123456\"/></radialGradient></defs>"
        "<path d=\"M 5 6 H 16 V 17 H 5 Z\" fill=\"url(#paint)\"/>"
        "</svg>");
    Model filled_model = load_successfully(filled.c_str());
    ModelObject &filled_object = require_single_volume(filled_model);
    require_size(filled_object.volumes.front()->mesh().bounding_box(),
                 Vec3d(11., 11., 10.));
}

TEST_CASE("Current SVG loader rejects missing invalid and empty inputs",
          "[Format][SVG][Invalid][Current]")
{
    SECTION("missing file")
    {
        const boost::filesystem::path missing =
            boost::filesystem::current_path() /
            boost::filesystem::unique_path(
                "contour-current-svg-missing-%%%%-%%%%.svg");
        boost::filesystem::remove(missing);
        Model model;
        std::string message;
        REQUIRE_FALSE(load_svg(missing.string().c_str(), &model, message));
        CHECK(message == "import svg failed: could not open svg.");
        CHECK(model.objects.empty());
    }

    SECTION("invalid content")
    {
        const TemporarySvg svg(
            "<svg xmlns=\"http://www.w3.org/2000/svg\"><path");
        Model model;
        std::string message;
        REQUIRE_FALSE(load_svg(svg.c_str(), &model, message));
        CHECK_FALSE(message.empty());
        CHECK(model.objects.empty());
    }

    SECTION("empty document")
    {
        const TemporarySvg svg(
            "<svg xmlns=\"http://www.w3.org/2000/svg\" "
            "width=\"10mm\" height=\"10mm\"></svg>");
        Model model;
        std::string message;
        REQUIRE_FALSE(load_svg(svg.c_str(), &model, message));
        CHECK(message ==
              "import svg failed: could not parse imported svg data.");
        CHECK(model.objects.empty());
    }
}
