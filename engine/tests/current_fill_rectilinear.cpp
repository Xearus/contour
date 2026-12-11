#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Fill/Fill.hpp"
#include "libslic3r/Fill/FillRectilinear.hpp"
#include "libslic3r/Surface.hpp"

using namespace Slic3r;

namespace {

ExPolygon rectangle_with_hole(bool with_hole)
{
    ExPolygon shape(Points{
        Point::new_scale(0., 0.), Point::new_scale(24., 0.),
        Point::new_scale(24., 18.), Point::new_scale(0., 18.)
    });
    if (with_hole)
        shape.holes.emplace_back(Points{
            Point::new_scale(8., 6.), Point::new_scale(8., 12.),
            Point::new_scale(16., 12.), Point::new_scale(16., 6.)
        });
    return shape;
}

ExPolygon open_u()
{
    // A closed C/U shaped region with an opening through its right side.
    return ExPolygon(Points{
        Point::new_scale(0., 0.), Point::new_scale(22., 0.),
        Point::new_scale(22., 6.), Point::new_scale(7., 6.),
        Point::new_scale(7., 14.), Point::new_scale(22., 14.),
        Point::new_scale(22., 20.), Point::new_scale(0., 20.)
    });
}

FillParams params(double density)
{
    FillParams out;
    out.density = float(density);
    out.multiline = 1;
    out.dont_adjust = true;
    out.anchor_length = 0.f;
    out.anchor_length_max = 0.f;
    return out;
}

std::unique_ptr<Fill> filler(InfillPattern pattern, const ExPolygon &shape,
                             double angle = 0., size_t layer = 0)
{
    std::unique_ptr<Fill> out(Fill::new_from_type(pattern));
    out->spacing = 0.65;
    out->overlap = 0.;
    out->angle = float(angle);
    out->bounding_box = get_extents(shape);
    out->layer_id = layer;
    out->z = 0.2;
    out->link_max_length = 0.;
    out->loop_clipping = 0;
    return out;
}

double path_length(const Polylines &paths)
{
    double length = 0.;
    for (const Polyline &path : paths) {
        CHECK(std::isfinite(path.length()));
        length += path.length();
    }
    return length;
}

void require_valid_paths(const ExPolygon &shape, const Polylines &paths)
{
    REQUIRE_FALSE(paths.empty());
    for (const Polyline &path : paths) {
        REQUIRE(path.points.size() >= 2);
        REQUIRE(shape.contains(path));
        for (const Point &point : path.points) {
            CHECK(std::isfinite(unscale<double>(point.x())));
            CHECK(std::isfinite(unscale<double>(point.y())));
            CHECK(shape.contains(point));
        }
    }
    REQUIRE(std::isfinite(path_length(paths)));
    REQUIRE(path_length(paths) > 0.);
}

double angular_distance(double a, double b)
{
    const double delta = std::fmod(std::abs(a - b), PI);
    return std::min(delta, PI - delta);
}

double length_at_directions(const Polylines &paths,
                            const std::vector<double> &directions,
                            double tolerance = 0.025)
{
    double all = 0.;
    double matched = 0.;
    for (const Polyline &path : paths) {
        for (size_t i = 1; i < path.points.size(); ++i) {
            const double dx = unscale<double>(path.points[i].x() -
                                              path.points[i - 1].x());
            const double dy = unscale<double>(path.points[i].y() -
                                              path.points[i - 1].y());
            const double length = std::hypot(dx, dy);
            all += length;
            const double direction = std::atan2(dy, dx);
            if (std::any_of(directions.begin(), directions.end(),
                            [&](double expected) {
                                return angular_distance(direction, expected) <
                                       tolerance;
                            }))
                matched += length;
        }
    }
    return all == 0. ? 0. : matched / all;
}

class ExposedRectilinear : public FillRectilinear
{
public:
    bool lines(const Surface &surface, const FillParams &fill_params,
               float angle, float shift, Polylines &paths)
    {
        return fill_surface_by_lines(&surface, fill_params, angle, shift, paths);
    }

    bool grid_sweeps(const Surface &surface, FillParams fill_params,
                     Polylines &paths)
    {
        return fill_surface_by_multilines(
            &surface, fill_params,
            {{0.f, 0.f}, {float(PI / 2.), 0.f}}, paths);
    }
};

void configure(ExposedRectilinear &fill, const ExPolygon &shape, double angle)
{
    fill.spacing = 0.65;
    fill.overlap = 0.;
    fill.angle = float(angle);
    fill.bounding_box = get_extents(shape);
    fill.layer_id = 2;
    fill.z = 0.2;
    fill.link_max_length = 0.;
    fill.loop_clipping = 0;
}

} // namespace

TEST_CASE("Current factory rectilinear variants support solid holes and open regions",
          "[Fill][Rectilinear][Current]")
{
    const std::vector<std::pair<InfillPattern, std::string>> patterns{
        {ipRectilinear, "rectilinear"},
        {ipAlignedRectilinear, "aligned"},
        {ipMonotonic, "monotonic"},
        {ipGrid, "grid"},
        {ipTriangles, "triangles"},
        {ipStars, "stars"},
        {ipCubic, "cubic"},
        {ipZigZag, "zigzag"},
        {ipCrossZag, "crosszag"},
        {ip2DLattice, "2d-lattice"},
        {ipSupportBase, "support-base"}
    };
    const std::vector<std::pair<std::string, ExPolygon>> shapes{
        {"solid", rectangle_with_hole(false)},
        {"hole", rectangle_with_hole(true)},
        {"open-u", open_u()}
    };

    for (const auto &shape : shapes) {
        for (const auto &pattern : patterns) {
            CAPTURE(shape.first, pattern.second);
            auto fill = filler(pattern.first, shape.second, PI / 12., 1);
            FillParams fill_params = params(0.32);
            fill_params.pattern = pattern.first;
            Surface surface(stInternal, shape.second);
            const Polylines paths = fill->fill_surface(&surface, fill_params);
            require_valid_paths(shape.second, paths);
        }
    }
}

TEST_CASE("Current rectilinear density and orientation are deterministic",
          "[Fill][Rectilinear][Density][Current]")
{
    const ExPolygon shape = rectangle_with_hole(true);
    Surface surface(stInternal, shape);
    const std::vector<std::pair<InfillPattern, std::vector<double>>> patterns{
        {ipRectilinear, {0.}},
        {ipGrid, {0., PI / 2.}},
        {ipTriangles, {0., PI / 3., 2. * PI / 3.}}
    };

    for (const auto &pattern : patterns) {
        auto sparse_fill = filler(pattern.first, shape, 0., 0);
        auto dense_fill = filler(pattern.first, shape, 0., 0);
        FillParams sparse_params = params(0.2);
        FillParams dense_params = params(0.5);
        sparse_params.pattern = dense_params.pattern = pattern.first;

        const Polylines sparse = sparse_fill->fill_surface(&surface, sparse_params);
        const Polylines dense = dense_fill->fill_surface(&surface, dense_params);
        require_valid_paths(shape, sparse);
        require_valid_paths(shape, dense);
        CAPTURE(pattern.first);
        CHECK(path_length(dense) > path_length(sparse) * 1.4);
    }

    for (const double angle : {0., PI / 6., PI / 2.}) {
        auto fill = filler(ipRectilinear, shape, angle, 0);
        const Polylines paths =
            fill->fill_surface(&surface, params(0.3));
        require_valid_paths(shape, paths);
        CHECK(length_at_directions(paths, {angle}) > 0.995);
    }
}

TEST_CASE("Current direct line and multiline branches honor topology and bounds",
          "[Fill][Rectilinear][Direct][Current]")
{
    const std::vector<ExPolygon> shapes{
        rectangle_with_hole(false), rectangle_with_hole(true), open_u()
    };

    for (const ExPolygon &shape : shapes) {
        Surface surface(stInternal, shape);
        ExposedRectilinear fill;
        configure(fill, shape, PI / 9.);
        Polylines lines;
        FillParams line_params = params(0.25);
        REQUIRE(fill.lines(surface, line_params, 0.f, scale_(0.13), lines));
        require_valid_paths(shape, lines);
        CHECK(length_at_directions(lines, {PI / 9.}) > 0.99);

        Polylines multiple;
        FillParams multi_params = params(0.4);
        multi_params.multiline = 2;
        REQUIRE(fill.grid_sweeps(surface, multi_params, multiple));
        require_valid_paths(shape, multiple);
        CHECK(length_at_directions(
            multiple, {PI / 9., PI / 9. + PI / 2.}) > 0.99);
    }

    const ExPolygon shape = rectangle_with_hole(true);
    Surface surface(stInternal, shape);
    ExposedRectilinear fill;
    configure(fill, shape, 0.);
    Polylines full;
    REQUIRE(fill.lines(surface, params(1.), 0.f, 0.f, full));
    require_valid_paths(shape, full);
    CHECK(length_at_directions(full, {0.}) > 0.995);
}

TEST_CASE("Current concentric contrast remains inside solid holes and open regions",
          "[Fill][Concentric][Current]")
{
    for (const ExPolygon &shape :
         std::vector<ExPolygon>{rectangle_with_hole(false),
                                rectangle_with_hole(true), open_u()}) {
        auto fill = filler(ipConcentric, shape, PI / 7., 3);
        FillParams fill_params = params(0.3);
        fill_params.pattern = ipConcentric;
        Surface surface(stInternal, shape);
        const Polylines paths = fill->fill_surface(&surface, fill_params);
        require_valid_paths(shape, paths);
    }
}
