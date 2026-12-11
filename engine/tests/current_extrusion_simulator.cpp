#include <catch2/catch.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionSimulator.hpp"

using namespace Slic3r;

namespace {

struct Raster
{
    const unsigned char *rgba;
    std::size_t width;
    std::size_t height;

    std::size_t size_bytes() const { return width * height * 4; }

    const unsigned char &operator()(std::size_t x, std::size_t y,
                                    std::size_t channel) const
    {
        return rgba[(y * width + x) * 4 + channel];
    }
};

struct RasterStats
{
    std::size_t pixels = 0;
    double x = 0.;
    double y = 0.;
};

ExtrusionPath make_path()
{
    ExtrusionPath path(erPerimeter, 0.16, 0.4f, 0.2f);
    path.polyline = Polyline({
        Point::new_scale(4., 5.),
        Point::new_scale(8., 5.),
        Point::new_scale(12., 8.),
        Point::new_scale(16., 8.)
    });
    return path;
}

void configure(ExtrusionSimulator &simulator, const Point &image_size =
                   Point(80, 60),
               const BoundingBox &viewport =
                   BoundingBox(Point(8, 6), Point(72, 54)))
{
    simulator.set_image_size(image_size);
    simulator.set_viewport(viewport);
    simulator.set_bounding_box(BoundingBox(
        Point::new_scale(0., 0.), Point::new_scale(20., 15.)));
    REQUIRE_NOTHROW(simulator.reset_accumulator());
}

RasterStats viewport_stats(const Raster &raster, const BoundingBox &viewport)
{
    RasterStats stats;
    for (coord_t y = viewport.min.y(); y < viewport.max.y(); ++y) {
        for (coord_t x = viewport.min.x(); x < viewport.max.x(); ++x) {
            if (raster(static_cast<std::size_t>(x),
                       static_cast<std::size_t>(y), 3) != 0) {
                ++stats.pixels;
                stats.x += static_cast<double>(x);
                stats.y += static_cast<double>(y);
            }
        }
    }
    if (stats.pixels != 0) {
        stats.x /= static_cast<double>(stats.pixels);
        stats.y /= static_cast<double>(stats.pixels);
    }
    return stats;
}

std::vector<unsigned char> render(ExtrusionSimulationType type,
                                  const Point &shift = Point::Zero())
{
    ExtrusionSimulator simulator;
    const BoundingBox viewport(Point(8, 6), Point(72, 54));
    configure(simulator, Point(80, 60), viewport);
    simulator.extrude_to_accumulator(make_path(), shift, type);
    simulator.evaluate_accumulator(type);

    const auto *image =
        static_cast<const unsigned char *>(simulator.image_ptr());
    REQUIRE(image != nullptr);
    return std::vector<unsigned char>(image, image + 80u * 60u * 4u);
}

void require_positive_viewport(const std::vector<unsigned char> &image,
                               const BoundingBox &viewport)
{
    const Raster raster{image.data(), 80, 60};
    const RasterStats stats = viewport_stats(raster, viewport);
    REQUIRE(stats.pixels > 0);
    REQUIRE(std::isfinite(stats.x));
    REQUIRE(std::isfinite(stats.y));
    REQUIRE(stats.x > static_cast<double>(viewport.min.x()));
    REQUIRE(stats.x < static_cast<double>(viewport.max.x()));
    REQUIRE(stats.y > static_cast<double>(viewport.min.y()));
    REQUIRE(stats.y < static_cast<double>(viewport.max.y()));
}

} // namespace

TEST_CASE("Extrusion simulator owns an RGBA raster of the requested dimensions",
          "[ExtrusionSimulator][Current]")
{
    ExtrusionSimulator simulator;
    REQUIRE(simulator.image_ptr() == nullptr);

    const std::size_t width = 37;
    const std::size_t height = 29;
    simulator.set_image_size(Point(static_cast<coord_t>(width),
                                   static_cast<coord_t>(height)));
    const Raster raster{
        static_cast<const unsigned char *>(simulator.image_ptr()),
        width, height
    };
    REQUIRE(raster.rgba != nullptr);
    REQUIRE(raster.size_bytes() == width * height * 4);

    std::size_t initialized_pixels = 0;
    for (std::size_t y = 0; y < raster.height; ++y)
        for (std::size_t x = 0; x < raster.width; ++x)
            initialized_pixels += raster(x, y, 3) != 0;
    REQUIRE(initialized_pixels > 0);
    REQUIRE(initialized_pixels < width * height);
}

TEST_CASE("Extrusion simulator accumulates public paths and reset clears state",
          "[ExtrusionSimulator][Current]")
{
    ExtrusionSimulator simulator;
    const BoundingBox viewport(Point(8, 6), Point(72, 54));
    configure(simulator, Point(80, 60), viewport);

    ExtrusionPath path = make_path();
    const ExtrusionEntity &entity = path;
    REQUIRE(entity.role() == erPerimeter);
    REQUIRE(entity.as_polyline().points.size() == path.polyline.points.size());
    REQUIRE(entity.length() > 0.);

    REQUIRE_NOTHROW(simulator.reset_accumulator());
    REQUIRE_NOTHROW(simulator.extrude_to_accumulator(
        path, Point::Zero(), ExtrusionSimulationSimple));
    REQUIRE_NOTHROW(
        simulator.evaluate_accumulator(ExtrusionSimulationSimple));
    Raster raster{
        static_cast<const unsigned char *>(simulator.image_ptr()), 80, 60
    };
    REQUIRE(viewport_stats(raster, viewport).pixels > 0);

    REQUIRE_NOTHROW(simulator.reset_accumulator());
    REQUIRE_NOTHROW(
        simulator.evaluate_accumulator(ExtrusionSimulationSimple));
    REQUIRE(viewport_stats(raster, viewport).pixels == 0);
}

TEST_CASE("Extrusion simulator maps public point shifts into raster geometry",
          "[ExtrusionSimulator][Current]")
{
    const BoundingBox viewport(Point(8, 6), Point(72, 54));
    const std::vector<unsigned char> left =
        render(ExtrusionSimulationSimple, Point::new_scale(-1.5, 0.));
    const std::vector<unsigned char> right =
        render(ExtrusionSimulationSimple, Point::new_scale(1.5, 0.));
    const RasterStats left_stats =
        viewport_stats(Raster{left.data(), 80, 60}, viewport);
    const RasterStats right_stats =
        viewport_stats(Raster{right.data(), 80, 60}, viewport);

    REQUIRE(left_stats.pixels > 0);
    REQUIRE(right_stats.pixels > 0);
    REQUIRE(right_stats.x > left_stats.x);
    REQUIRE(std::isfinite(left_stats.y));
    REQUIRE(std::isfinite(right_stats.y));
}

TEST_CASE("Extrusion simulator renders all supported spread variants",
          "[ExtrusionSimulator][Current]")
{
    const BoundingBox viewport(Point(8, 6), Point(72, 54));
    const std::array<ExtrusionSimulationType, 5> variants{{
        ExtrusionSimulationSimple,
        ExtrusionSimulationDontSpread,
        ExtrisopmSimulationSpreadNotOverfilled,
        ExtrusionSimulationSpreadFull,
        ExtrusionSimulationSpreadExcess
    }};

    std::vector<unsigned char> simple;
    std::vector<unsigned char> dont_spread;
    for (std::size_t i = 0; i < variants.size(); ++i) {
        const std::vector<unsigned char> image = render(variants[i]);
        require_positive_viewport(image, viewport);
        if (i == 0)
            simple = image;
        if (i == 1)
            dont_spread = image;
    }
    REQUIRE(simple == dont_spread);
}

TEST_CASE("Extrusion simulator rejects invalid accumulator dimensions",
          "[ExtrusionSimulator][Current]")
{
    ExtrusionSimulator simulator;
    const BoundingBox reversed(Point(9, 9), Point(3, 3));
    REQUIRE_THROWS(simulator.set_viewport(reversed));

    const BoundingBox viewport(Point(2, 2), Point(42, 32));
    configure(simulator, Point(48, 40), viewport);
    REQUIRE_NOTHROW(simulator.reset_accumulator());
}
