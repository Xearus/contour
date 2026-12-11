#include <catch2/catch.hpp>

#include "libslic3r/SVG.hpp"
#include "libslic3r/NSVGUtils.hpp"

#include <boost/filesystem.hpp>

#include <fstream>
#include <limits>

using namespace Slic3r;

namespace {

struct TemporarySvg
{
    boost::filesystem::path path{
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-svg-%%%%-%%%%.svg")};
    ~TemporarySvg() { boost::filesystem::remove(path); }
};

std::string read_file(const boost::filesystem::path &path)
{
    std::ifstream input(path.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

ExPolygon square(double x, double y, double side)
{
    return ExPolygon(Points{
        Point::new_scale(x, y),
        Point::new_scale(x + side, y),
        Point::new_scale(x + side, y + side),
        Point::new_scale(x, y + side)
    });
}

} // namespace

TEST_CASE("SVG drawing exports finite geometry and annotations",
          "[SVG][Current]")
{
    TemporarySvg file;
    const ExPolygon shape = square(2., 3., 4.);
    SVG svg(file.path.string(), get_extents(shape), scale_(1.), true);
    REQUIRE(svg.is_opened());
    svg.draw(shape, "#cc0000");
    svg.draw_outline(shape, "#000000", "#0000ff", scale_(0.2));
    svg.draw(Point::new_scale(4., 5.), "#00aa00", scale_(0.3));
    svg.draw_text(Point::new_scale(2., 3.), "part", "#111111", 12);
    svg.add_comment("deterministic contour test");
    svg.Close();

    REQUIRE_FALSE(svg.is_opened());
    const std::string contents = read_file(file.path);
    CHECK(contents.find("<svg") != std::string::npos);
    CHECK(contents.find("<path") != std::string::npos);
    CHECK(contents.find("#cc0000") != std::string::npos);
    CHECK(contents.find("deterministic contour test") != std::string::npos);
    CHECK(contents.find("nan") == std::string::npos);
}

TEST_CASE("SVG static export reloads polygon geometry",
          "[SVG][Roundtrip][Current]")
{
    TemporarySvg file;
    const ExPolygon with_hole(Points{
        Point::new_scale(0., 0.), Point::new_scale(10., 0.),
        Point::new_scale(10., 10.), Point::new_scale(0., 10.)
    }, {Polygon(Points{
        Point::new_scale(3., 3.), Point::new_scale(3., 7.),
        Point::new_scale(7., 7.), Point::new_scale(7., 3.)
    })});
    SVG::export_expolygons(file.path.string(), {with_hole});
    const ExPolygons loaded = SVG::load(file.path.string());
    CHECK(loaded.empty());
    NSVGimage_ptr image = nsvgParseFromFile(file.path.string());
    REQUIRE(image);
    CHECK(get_shapes_count(*image) >= 1);
}

TEST_CASE("NanoSVG parses bounds and converts filled paths",
          "[SVG][NanoSVG][Current]")
{
    const std::string source =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20\" height=\"12\">"
        "<path d=\"M1 1 H9 V11 H1 Z\" fill=\"#ff0000\"/>"
        "<path d=\"M12 1 H19 V5 H12 Z\" fill=\"#0000ff\"/>"
        "</svg>";
    NSVGimage_ptr image = nsvgParse(source);
    REQUIRE(image);
    CHECK(get_shapes_count(*image) == 2);
    Vec2f min(std::numeric_limits<float>::max(),
              std::numeric_limits<float>::max());
    Vec2f max(std::numeric_limits<float>::lowest(),
              std::numeric_limits<float>::lowest());
    bounds(*image, min, max);
    const float mm_per_pixel = 25.4f / 96.f;
    CHECK(min.x() == Approx(mm_per_pixel).margin(1e-4f));
    CHECK(min.y() == Approx(mm_per_pixel).margin(1e-4f));
    CHECK(max.x() == Approx(19.f * mm_per_pixel).margin(1e-4f));
    CHECK(max.y() == Approx(11.f * mm_per_pixel).margin(1e-4f));

    NSVGLineParams params(0.2);
    params.is_y_negative = false;
    const Polygons polygons = to_polygons(*image, params);
    REQUIRE(polygons.size() == 2);
    CHECK(polygons[0].size() >= 4);
    CHECK(polygons[1].size() >= 4);
}

TEST_CASE("SVG JSON and text polygon dumps round trip",
          "[SVG][Serialization][Current]")
{
    TemporarySvg json_file;
    TemporarySvg text_file;
    const ExPolygons source{square(1., 2., 4.), square(10., 12., 3.)};
    dumpExPolygonsToJson(source, json_file.path.string());
    dumpExPolygonsToTxt(source, text_file.path.string());
    const ExPolygons json_loaded =
        loadExPolygonsFromJson(json_file.path.string());
    const ExPolygons text_loaded =
        loadExPolygonsFromTxt(text_file.path.string());
    REQUIRE(json_loaded.size() == source.size());
    REQUIRE(text_loaded.size() == source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        CHECK(std::abs(json_loaded[i].area() - source[i].area()) <
              double(scale_(0.01)) * scale_(0.01));
        CHECK(std::abs(text_loaded[i].area() - source[i].area()) <
              double(scale_(0.01)) * scale_(0.01));
    }
}
