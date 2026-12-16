#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Fill/Fill.hpp"
#include "libslic3r/Fill/FillAdaptive.hpp"
#include "libslic3r/Fill/FillConformal.hpp"
#include "libslic3r/Fill/FillRadialZigZag.hpp"
#include "libslic3r/Surface.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;

namespace {

ExPolygon square_with_optional_hole(bool hole)
{
    ExPolygon ex(Points{
        Point::new_scale(1., 1.), Point::new_scale(19., 1.),
        Point::new_scale(19., 19.), Point::new_scale(1., 19.)
    });
    if (hole) {
        Polygon inner(Points{
            Point::new_scale(6., 6.), Point::new_scale(6., 14.),
            Point::new_scale(14., 14.), Point::new_scale(14., 6.)
        });
        ex.holes.push_back(std::move(inner));
    }
    return ex;
}

ExPolygon ring(double outer_radius, double inner_radius)
{
    ExPolygon ex;
    auto regular = [](double radius) {
        Polygon polygon;
        polygon.points.reserve(48);
        for (int i = 0; i < 48; ++i) {
            const double a = 2. * PI * double(i) / 48.;
            polygon.points.push_back(Point::new_scale(
                10. + radius * std::cos(a),
                10. + radius * std::sin(a)));
        }
        return polygon;
    };
    ex.contour = regular(outer_radius);
    ex.holes.push_back(regular(inner_radius));
    std::reverse(ex.holes.front().points.begin(),
                 ex.holes.front().points.end());
    return ex;
}

double path_length(const Polylines &paths)
{
    double length = 0.;
    for (const Polyline &path : paths)
        length += path.length();
    return length;
}

void require_paths_inside(const ExPolygon &shape, const Polylines &paths,
                          double tolerance_mm = 0.)
{
    REQUIRE_FALSE(paths.empty());
    const ExPolygons bounds = tolerance_mm > 0. ?
        offset_ex(shape, float(scale_(tolerance_mm))) : ExPolygons{shape};
    for (const Polyline &path : paths) {
        REQUIRE(path.points.size() >= 2);
        for (const Point &point : path.points) {
            const bool contained = std::any_of(
                bounds.begin(), bounds.end(),
                [&](const ExPolygon &bound) { return bound.contains(point); });
            REQUIRE(contained);
        }
    }
}

std::unique_ptr<Fill> make_filler(InfillPattern pattern, const ExPolygon &shape,
                                  double spacing, double angle, size_t layer,
                                  double z)
{
    std::unique_ptr<Fill> filler(Fill::new_from_type(pattern));
    filler->spacing = spacing;
    filler->overlap = 0.;
    filler->angle = float(angle);
    filler->bounding_box = get_extents(shape);
    filler->layer_id = layer;
    filler->z = z;
    filler->link_max_length = 0;
    filler->loop_clipping = 0;
    return filler;
}

FillParams make_params(double density)
{
    FillParams params;
    params.density = float(density);
    params.dont_adjust = true;
    params.anchor_length = 0.f;
    params.anchor_length_max = 0.f;
    return params;
}

} // namespace

TEST_CASE("Current adaptive cubic API fills solid and holed islands",
          "[Fill][Adaptive][Current]")
{
    indexed_triangle_set mesh = its_make_cube(20., 20., 12.);
    const Eigen::Matrix<double, 3, 3, Eigen::DontAlign> to_octree =
        FillAdaptive::transform_to_octree().toRotationMatrix();
    its_transform(mesh, to_octree, true);
    const FillAdaptive::OctreePtr octree =
        FillAdaptive::build_octree(mesh, {}, 0.8, false);
    REQUIRE(octree);

    for (const bool holed : {false, true}) {
        const ExPolygon shape = square_with_optional_hole(holed);
        for (const double angle : {0., PI / 4., PI / 2.}) {
            auto filler = make_filler(ipAdaptiveCubic, shape, 0.8, angle, 3, 5.);
            filler->adapt_fill_octree = octree.get();
            FillParams params = make_params(holed ? 0.25 : 0.4);
            params.multiline = holed ? 1 : 2;
            Surface surface(stInternal, shape);

            const Polylines paths = filler->fill_surface(&surface, params);
            require_paths_inside(shape, paths);

            const double coverage = path_length(paths) * scale_(filler->spacing);
            const double shape_area = std::abs(shape.area());
            REQUIRE(coverage > 0.);
            REQUIRE(coverage <= shape_area * 2.5);
        }
    }
}

TEST_CASE("Current radial zigzag API respects topology density and angle",
          "[Fill][Radial][Current]")
{
    for (const ExPolygon &shape :
         {square_with_optional_hole(false), ring(9., 3.5)}) {
        double previous_coverage = 0.;
        for (const auto &sample :
             std::vector<std::pair<double, double>>{{0.15, 0.}, {0.3, PI / 4.}}) {
            auto filler = make_filler(ipZigZag, shape, 0.6,
                                      sample.second, 0, 0.2);
            FillParams params = make_params(sample.first);
            params.pattern = ipZigZag;
            Polylines paths;

            REQUIRE(FillRadialZigZag::fill_region(
                shape, *filler, params, paths));
            require_paths_inside(shape, paths, 0.02);
            const double coverage = path_length(paths) * scale_(filler->spacing);
            REQUIRE(coverage > 0.);
            REQUIRE(coverage <= std::abs(shape.area()) * 1.5);
            if (previous_coverage > 0.)
                REQUIRE(coverage > previous_coverage * 1.25);
            previous_coverage = coverage;
        }
    }
}

TEST_CASE("Current three-dimensional infills stay inside topology across layers",
          "[Fill][3DInfill][Current]")
{
    for (const InfillPattern pattern : {ip3DHoneycomb, ipCrossHatch}) {
        for (const ExPolygon &shape :
             {square_with_optional_hole(false), ring(9., 3.5)}) {
            for (const double density : {0.2, 0.35, 0.65}) {
                for (const double angle : {0., PI / 4.}) {
                    for (const size_t layer : {size_t{0}, size_t{1},
                                               size_t{2}, size_t{7}}) {
                        auto filler = make_filler(
                            pattern, shape, 0.6, angle, layer,
                            0.2 * double(layer + 1));
                        FillParams params = make_params(density);
                        params.pattern = pattern;
                        Surface surface(stInternal, shape);

                        const Polylines paths =
                            filler->fill_surface(&surface, params);
                        require_paths_inside(shape, paths, 0.02);
                        const double coverage =
                            path_length(paths) * scale_(filler->spacing);
                        REQUIRE(coverage > 0.);
                        REQUIRE(coverage <= std::abs(shape.area()) * 2.5);
                    }
                }
            }
        }
    }
}

TEST_CASE("Current conformal API keeps neighboring layers locked together",
          "[Fill][Conformal][Current]")
{
    const ExPolygon shape = ring(9., 3.25);
    FillRadialZigZag::reset_n_lock();
    FillRadialZigZag::pin_scan_counts(
        {{shape}, {shape}, {shape}}, 2., {0.2, 0.4, 0.6}, 17);
    FillRadialZigZag::debug_clear();
    FillRadialZigZag::debug_enable(true);

    std::vector<double> coverages;
    for (size_t layer = 0; layer < 3; ++layer) {
        auto filler = make_filler(ipZigZag, shape, 0.6,
                                  layer % 2 ? PI / 2. : 0.,
                                  layer, 0.2 + 0.2 * double(layer));
        filler->lock_region_id = 17;
        FillParams params = make_params(0.2f);
        params.pattern = ipZigZag;
        params.conformal = true;
        params.conformal_stagger = ConformalStagger::None;
        params.conformal_hub_radius = -1.f;
        Surface surface(stInternal, shape);
        Polylines paths;

        REQUIRE(FillConformal::fill_surface(*filler, &surface, params, paths));
        require_paths_inside(shape, paths);
        const double coverage = path_length(paths) * scale_(filler->spacing);
        REQUIRE(coverage >= std::abs(shape.area()) * 0.04);
        REQUIRE(coverage <= std::abs(shape.area()) * 1.25);
        coverages.push_back(coverage);
    }

    FillRadialZigZag::debug_enable(false);
    const std::vector<FillRadialZigZag::LayerDiag> diagnostics =
        FillRadialZigZag::debug_snapshot();
    REQUIRE(diagnostics.size() == 3);
    REQUIRE(std::all_of(diagnostics.begin(), diagnostics.end(),
                        [&](const FillRadialZigZag::LayerDiag &diag) {
                            return diag.success &&
                                   diag.n_scan == diagnostics.front().n_scan &&
                                   diag.n_lock == diagnostics.front().n_lock;
                        }));
    for (double coverage : coverages)
        REQUIRE(std::abs(coverage - coverages.front()) <=
                coverages.front() * 0.35);
    FillRadialZigZag::reset_n_lock();
}
