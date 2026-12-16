#include <catch2/catch.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Fill/Fill.hpp"
#include "libslic3r/Fill/FillConformal.hpp"
#include "libslic3r/Fill/FillPlanePath.hpp"
#include "libslic3r/Fill/FillRadialZigZag.hpp"
#include "libslic3r/Surface.hpp"

using namespace Slic3r;

namespace {

ExPolygon rectangle(bool with_hole)
{
    ExPolygon shape(Points{
        Point::new_scale(1., 1.), Point::new_scale(25., 1.),
        Point::new_scale(25., 19.), Point::new_scale(1., 19.)
    });
    if (with_hole)
        shape.holes.emplace_back(Points{
            Point::new_scale(8., 6.), Point::new_scale(8., 14.),
            Point::new_scale(18., 14.), Point::new_scale(18., 6.)
        });
    return shape;
}

ExPolygon open_u()
{
    return ExPolygon(Points{
        Point::new_scale(0., 0.), Point::new_scale(24., 0.),
        Point::new_scale(24., 7.), Point::new_scale(8., 7.),
        Point::new_scale(8., 15.), Point::new_scale(24., 15.),
        Point::new_scale(24., 22.), Point::new_scale(0., 22.)
    });
}

ExPolygon ring()
{
    const auto polygon = [](double radius, bool reverse) {
        Polygon out;
        for (int i = 0; i < 64; ++i) {
            const double angle = 2. * PI * double(i) / 64.;
            out.points.push_back(Point::new_scale(
                12. + radius * std::cos(angle),
                12. + radius * std::sin(angle)));
        }
        if (reverse)
            std::reverse(out.points.begin(), out.points.end());
        return out;
    };
    ExPolygon shape;
    shape.contour = polygon(10., false);
    shape.holes.push_back(polygon(3.5, true));
    return shape;
}

std::unique_ptr<Fill> make_fill(InfillPattern pattern, const ExPolygon &shape,
                               double spacing = 0.65, double angle = 0.)
{
    std::unique_ptr<Fill> fill(Fill::new_from_type(pattern));
    fill->spacing = spacing;
    fill->overlap = 0.;
    fill->angle = float(angle);
    fill->bounding_box = get_extents(shape);
    fill->layer_id = 2;
    fill->z = 0.2;
    fill->link_max_length = 0;
    fill->loop_clipping = 0;
    return fill;
}

FillParams fill_params(double density, bool connect = false)
{
    FillParams params;
    params.density = float(density);
    params.dont_adjust = true;
    params.multiline = 1;
    params.anchor_length = connect ? 3.f : 0.f;
    params.anchor_length_max = connect ? 6.f : 0.f;
    return params;
}

double path_length(const Polylines &paths)
{
    double length = 0.;
    for (const Polyline &path : paths)
        length += path.length();
    return unscale<double>(length);
}

void require_finite(const Polylines &paths)
{
    for (const Polyline &path : paths) {
        REQUIRE(path.points.size() >= 2);
        REQUIRE(std::isfinite(path.length()));
        for (const Point &point : path.points) {
            CHECK(std::isfinite(unscale<double>(point.x())));
            CHECK(std::isfinite(unscale<double>(point.y())));
        }
    }
}

void require_contained(const ExPolygon &shape, const Polylines &paths)
{
    REQUIRE_FALSE(paths.empty());
    require_finite(paths);
    const ExPolygons tolerance = offset_ex(shape, scale_(0.002));
    for (const Polyline &path : paths) {
        REQUIRE(std::any_of(tolerance.begin(), tolerance.end(),
                            [&](const ExPolygon &bound) {
                                return bound.contains(path);
                            }));
        for (const Point &point : path.points)
            REQUIRE(std::any_of(tolerance.begin(), tolerance.end(),
                                [&](const ExPolygon &bound) {
                                    return bound.contains(point);
                                }));
    }
}

template<class Filler>
class ExposedPlanePath : public Filler
{
public:
    Points generate_path(coord_t min_x, coord_t min_y, coord_t max_x,
                         coord_t max_y, double resolution) const
    {
        ExposedPlanePath copy(*this);
        InfillPolylineOutput output(1000.);
        copy.generate(min_x, min_y, max_x, max_y, resolution, output);
        return output.result();
    }

    void fill_single(const FillParams &params, const ExPolygon &shape,
                     std::pair<float, Point> direction, Polylines &out)
    {
        this->_fill_surface_single(params, 1, direction, shape, out);
    }
};

void require_reproducible(const ExPolygon &shape, InfillPattern pattern,
                          const FillParams &params, double spacing,
                          double angle)
{
    Surface surface(stInternal, shape);
    auto first_fill = make_fill(pattern, shape, spacing, angle);
    auto second_fill = make_fill(pattern, shape, spacing, angle);
    const Polylines first = first_fill->fill_surface(&surface, params);
    const Polylines second = second_fill->fill_surface(&surface, params);
    REQUIRE(first == second);
    require_contained(shape, first);
}

} // namespace

TEST_CASE("Current plane path generators emit deterministic finite lattice paths",
          "[Fill][PlanePath][Generator][Current]")
{
    ExposedPlanePath<FillArchimedeanChords> archimedean;
    ExposedPlanePath<FillHilbertCurve> hilbert;
    ExposedPlanePath<FillOctagramSpiral> octagram;

    const Points arch_first = archimedean.generate_path(-5, -5, 5, 5, 0.08);
    const Points arch_second = archimedean.generate_path(-5, -5, 5, 5, 0.08);
    const Points hilbert_first = hilbert.generate_path(-2, -3, 4, 4, 1.);
    const Points hilbert_second = hilbert.generate_path(-2, -3, 4, 4, 1.);
    const Points octagram_first = octagram.generate_path(-5, -5, 5, 5, 1.);
    const Points octagram_second = octagram.generate_path(-5, -5, 5, 5, 1.);

    REQUIRE(arch_first == arch_second);
    REQUIRE(hilbert_first == hilbert_second);
    REQUIRE(octagram_first == octagram_second);
    REQUIRE(arch_first.size() > 20);
    REQUIRE(hilbert_first.size() == 64);
    REQUIRE(octagram_first.size() > 20);
    REQUIRE(arch_first.front() == Point(0, 0));
    REQUIRE(arch_first[1] == Point(1000, 0));
    REQUIRE(octagram_first.front() == Point(0, 0));

    for (const Points *path :
         std::array<const Points *, 3>{{
             &arch_first, &hilbert_first, &octagram_first
         }}) {
        for (const Point &point : *path) {
            CHECK(std::isfinite(unscale<double>(point.x())));
            CHECK(std::isfinite(unscale<double>(point.y())));
        }
    }
    for (size_t i = 1; i < hilbert_first.size(); ++i)
        REQUIRE((hilbert_first[i] - hilbert_first[i - 1]).norm() ==
                1000.);

    std::unique_ptr<Fill> clone(archimedean.clone());
    REQUIRE(dynamic_cast<FillArchimedeanChords *>(clone.get()) != nullptr);
    REQUIRE_FALSE(archimedean.is_self_crossing());
}

TEST_CASE("Current plane path factory fills solid holes and open regions",
          "[Fill][PlanePath][Topology][Current]")
{
    const std::array<std::pair<const char *, ExPolygon>, 3> shapes{{
        {"solid", rectangle(false)}, {"hole", rectangle(true)},
        {"open-u", open_u()}
    }};
    const std::array<std::pair<InfillPattern, const char *>, 3> patterns{{
        {ipArchimedeanChords, "archimedean"},
        {ipHilbertCurve, "hilbert"},
        {ipOctagramSpiral, "octagram"}
    }};

    for (const auto &shape : shapes) {
        for (const auto &pattern : patterns) {
            CAPTURE(shape.first, pattern.second);
            require_reproducible(
                shape.second, pattern.first, fill_params(0.35, true), 0.7,
                PI / 9.);
        }
    }
}

TEST_CASE("Current plane path density rotation and direct fill honor geometry",
          "[Fill][PlanePath][Density][Current]")
{
    const ExPolygon shape = rectangle(true);
    Surface surface(stInternal, shape);
    for (const InfillPattern pattern :
         {ipArchimedeanChords, ipHilbertCurve, ipOctagramSpiral}) {
        CAPTURE(pattern);
        auto sparse_fill = make_fill(pattern, shape, 0.6, 0.);
        auto dense_fill = make_fill(pattern, shape, 0.6, 0.);
        FillParams sparse_params = fill_params(0.2, true);
        FillParams dense_params = fill_params(0.55, false);
        const Polylines sparse =
            sparse_fill->fill_surface(&surface, sparse_params);
        const Polylines dense =
            dense_fill->fill_surface(&surface, dense_params);
        require_contained(shape, sparse);
        require_contained(shape, dense);
        CHECK(path_length(dense) > path_length(sparse) * 1.35);
    }

    ExposedPlanePath<FillHilbertCurve> direct;
    direct.spacing = 0.65;
    direct.bounding_box = get_extents(shape);
    for (const double density : {0.2, 1.0}) {
        Polylines paths;
        direct.fill_single(fill_params(density, density < 0.995),
                           shape, {float(PI / 5.), Point(3000, -2000)},
                           paths);
        require_contained(shape, paths);
    }
}

TEST_CASE("Current Archimedean ironing keeps an outward finite clipped spiral",
          "[Fill][PlanePath][Ironing][Current]")
{
    const ExPolygon shape = ring();
    ExposedPlanePath<FillArchimedeanChords> fill;
    fill.spacing = 0.55;
    fill.overlap = 0.;
    fill.bounding_box = get_extents(shape);
    fill.layer_id = 0;
    fill.z = 0.2;
    fill.link_max_length = 0;
    fill.loop_clipping = 0;
    FillParams params = fill_params(1., false);
    params.extrusion_role = erIroning;
    params.resolution = 0.008;
    Polylines paths;
    fill.fill_single(params, shape, {0.f, Point(0, 0)}, paths);

    require_contained(shape, paths);
    const Point center = get_extents(shape).center();
    double previous_start_radius = -1.;
    for (const Polyline &path : paths) {
        const double start_radius =
            (path.first_point() - center).norm();
        CHECK(start_radius >= previous_start_radius - scale_(0.01));
        previous_start_radius = start_radius;
    }
    REQUIRE(path_length(paths) > 20.);

    const ExPolygon solid = rectangle(false);
    ExposedPlanePath<FillArchimedeanChords> solid_fill;
    solid_fill.spacing = 0.55;
    solid_fill.bounding_box = get_extents(solid);
    Polylines solid_paths;
    solid_fill.fill_single(params, solid, {0.f, Point(0, 0)}, solid_paths);
    require_contained(solid, solid_paths);
    const Point solid_center = get_extents(solid).center();
    REQUIRE((solid_paths.front().first_point() - solid_center).norm() <
            scale_(0.05));

    Surface surface(stTop, shape);
    params.extrusion_role = erIroning;
    require_reproducible(shape, ipIroningArchimedeanSpiral, params, 0.55,
                         0.);
}

TEST_CASE("Current conformal entry point remains a valid fill path",
          "[Fill][PlanePath][Conformal][Current]")
{
    const ExPolygon shape = ring();
    FillRadialZigZag::reset_n_lock();
    FillRadialZigZag::pin_scan_counts(
        {{shape}, {shape}}, 2., {0.2, 0.4}, 29);
    FillParams params = fill_params(0.25, false);
    params.pattern = ipZigZag;
    params.conformal = true;
    params.conformal_stagger = ConformalStagger::None;
    params.conformal_hub_radius = -1.f;
    auto fill = make_fill(ipZigZag, shape, 0.6, PI / 7.);
    fill->lock_region_id = 29;
    Surface surface(stInternal, shape);
    Polylines paths;

    REQUIRE(FillConformal::fill_surface(*fill, &surface, params, paths));
    require_contained(shape, paths);
    const double length = path_length(paths);
    CHECK(length > 20.);
    CHECK(length < unscale<double>(std::abs(shape.area())) * 0.8);
    FillRadialZigZag::reset_n_lock();
}
