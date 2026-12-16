#include <catch2/catch.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "libslic3r/Arachne/WallToolPaths.hpp"
#include "libslic3r/BridgeDetector.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/PerimeterGenerator.hpp"

using namespace Slic3r;

namespace {

constexpr double layer_height = 0.2;
constexpr double nozzle_diameter = 0.4;
constexpr double line_width = 0.42;

ExPolygon rectangle_with_hole()
{
    ExPolygon shape(Points{
        Point::new_scale(1., 1.), Point::new_scale(21., 1.),
        Point::new_scale(21., 17.), Point::new_scale(1., 17.)
    });
    shape.holes.emplace_back(Points{
        Point::new_scale(8., 5.), Point::new_scale(8., 13.),
        Point::new_scale(14., 13.), Point::new_scale(14., 5.)
    });
    return shape;
}

ExPolygon rectangle(double width, double length)
{
    return ExPolygon(Points{
        Point::new_scale(0., 0.), Point::new_scale(width, 0.),
        Point::new_scale(width, length), Point::new_scale(0., length)
    });
}

struct PerimeterResult
{
    ExtrusionEntityCollection loops;
    ExtrusionEntityCollection gap_fill;
    SurfaceCollection fill_surfaces;
    ExPolygons fill_no_overlap;
    std::vector<LoopNode> loop_nodes;
};

PerimeterResult generate_perimeters(const ExPolygon &shape, bool arachne,
                                    bool fuzzy, int wall_loops,
                                    bool detect_thin_wall)
{
    PrintRegionConfig region;
    region.wall_loops.value = wall_loops;
    region.detect_thin_wall.value = detect_thin_wall;
    region.detect_overhang_wall.value = false;
    region.gap_infill_speed.values = { 30. };
    region.wall_sequence.value = WallSequence::InnerOuter;
    region.precise_outer_wall.value = false;
    region.alternate_extra_wall.value = false;
    region.fuzzy_skin.value = fuzzy ? FuzzySkinType::External :
                                      FuzzySkinType::None;
    region.fuzzy_skin_thickness.value = 0.18;
    region.fuzzy_skin_point_distance.value = 0.45;
    region.fuzzy_skin_noise_type.value = NoiseType::Perlin;
    region.fuzzy_skin_first_layer.value = true;
    region.wall_filament.value = 1;

    PrintObjectConfig object;
    object.top_one_wall_type.value = TopOneWallType::None;
    object.only_one_wall_first_layer.value = false;
    object.raft_layers.value = 0;

    PrintConfig print;
    print.nozzle_diameter.values = { nozzle_diameter };
    print.resolution.value = 0.01;
    print.enable_arc_fitting.value = false;
    print.z_direction_outwall_speed_continuous.value = false;

    SurfaceCollection slices;
    slices.surfaces.emplace_back(stInternal, shape);
    const PerimeterRegions regions;
    Flow flow(line_width, layer_height, nozzle_diameter);
    PerimeterResult result;

    PerimeterGenerator generator(
        &slices, layer_height, flow, &region, &object, &print,
        nozzle_diameter, false, false, &result.loops, &result.gap_fill,
        &result.fill_surfaces, &result.fill_no_overlap, &result.loop_nodes);
    generator.layer_id = 2;
    generator.slice_z = 0.4;
    generator.ext_perimeter_flow = flow;
    generator.overhang_flow = flow;
    generator.solid_infill_flow = flow;
    generator.perimeter_regions = &regions;

    if (arachne)
        generator.process_arachne();
    else
        generator.process_classic();
    return result;
}

ExtrusionEntityCollection flattened(const PerimeterResult &result)
{
    return result.loops.flatten();
}

void require_finite_positive_extrusions(const ExtrusionEntityCollection &loops)
{
    REQUIRE_FALSE(loops.empty());
    for (const ExtrusionEntity *entity : loops.entities) {
        REQUIRE(entity != nullptr);
        REQUIRE(std::isfinite(entity->length()));
        REQUIRE(entity->length() > 0.);
        REQUIRE(is_perimeter(entity->role()));

        Points points;
        entity->collect_points(points);
        REQUIRE(points.size() >= 2);
        for (const Point &point : points) {
            REQUIRE(std::isfinite(unscale<double>(point.x())));
            REQUIRE(std::isfinite(unscale<double>(point.y())));
        }
    }
}

void require_loops_inside(const ExPolygon &shape,
                          const ExtrusionEntityCollection &loops)
{
    size_t closed_loops = 0;
    for (const ExtrusionEntity *entity : loops.entities) {
        if (!entity->is_loop())
            continue;
        ++closed_loops;
        Points points;
        entity->collect_points(points);
        REQUIRE(points.size() >= 4);
        for (const Point &point : points)
            REQUIRE(shape.contains(point));
    }
    REQUIRE(closed_loops > 0);
}

void require_points_inside(const ExPolygon &shape,
                           const ExtrusionEntityCollection &loops)
{
    for (const ExtrusionEntity *entity : loops.entities) {
        Points points;
        entity->collect_points(points);
        for (const Point &point : points)
            REQUIRE(shape.contains(point));
    }
}

} // namespace

TEST_CASE("Current classic and Arachne generators preserve perimeter topology",
          "[Perimeter][Classic][Arachne][Current]")
{
    const ExPolygon shape = rectangle_with_hole();
    for (const bool arachne : { false, true }) {
        DYNAMIC_SECTION((arachne ? "Arachne" : "Classic"))
        {
            const PerimeterResult result =
                generate_perimeters(shape, arachne, false, 3, false);
            const ExtrusionEntityCollection loops = flattened(result);

            require_finite_positive_extrusions(loops);
            require_loops_inside(shape, loops);
            std::set<ExtrusionRole> roles;
            for (const ExtrusionEntity *entity : loops.entities)
                roles.insert(entity->role());
            REQUIRE(roles.count(erExternalPerimeter) == 1);
            REQUIRE(roles.count(erPerimeter) == 1);
            REQUIRE(std::all_of(roles.begin(), roles.end(),
                                [](ExtrusionRole role) {
                                    return role == erExternalPerimeter ||
                                           role == erPerimeter;
                                }));
            REQUIRE_FALSE(result.fill_surfaces.empty());
            REQUIRE_FALSE(result.fill_no_overlap.empty());
        }
    }
}

TEST_CASE("Current bridge detector resolves anchors coverage and unsupported edges",
          "[Bridge][Perimeter][Current]")
{
    const ExPolygon bridge = rectangle(20., 10.);
    ExPolygons lower;
    ExPolygon left = rectangle(6., 14.);
    left.translate(Point::new_scale(-2., -2.));
    lower.push_back(std::move(left));
    ExPolygon right = rectangle(6., 14.);
    right.translate(Point::new_scale(16., -2.));
    lower.push_back(std::move(right));
    const ExPolygons regions{bridge};

    for (const bool use_owned_polygon : {false, true}) {
        DYNAMIC_SECTION(
            (use_owned_polygon ? "owned polygon" : "borrowed regions"))
        {
            BridgeDetector detector = use_owned_polygon ?
                BridgeDetector(bridge, lower, scale_(line_width)) :
                BridgeDetector(regions, lower, scale_(line_width));

            REQUIRE(detector.detect_angle());
            REQUIRE(std::isfinite(detector.angle));
            REQUIRE(detector.angle >= 0.);
            REQUIRE(detector.angle < PI);
            REQUIRE_FALSE(detector.coverage().empty());
            REQUIRE_FALSE(detector.coverage(detector.angle, true).empty());

            detector.unsupported_edges(detector.angle);
            REQUIRE(detector.detect_angle(0.));
            REQUIRE(detector.detect_angle(1e-6));
            REQUIRE(detector.detect_angle(PI));
            detector.unsupported_edges(PI / 2.);
            detector.coverage(-1., false);
        }
    }

    BridgeDetector airborne(bridge, ExPolygons{},
                            scale_(line_width));
    REQUIRE_FALSE(airborne.detect_angle());
    REQUIRE(airborne.coverage().empty());
    REQUIRE(airborne.unsupported_edges().empty());
}

TEST_CASE("Current generators and reachable Arachne API handle thin walls",
          "[Perimeter][ThinWall][Arachne][Current]")
{
    const ExPolygon narrow = rectangle(0.72, 12.);
    for (const bool arachne : { false, true }) {
        DYNAMIC_SECTION((arachne ? "Arachne" : "Classic"))
        {
            const PerimeterResult result =
                generate_perimeters(narrow, arachne, false, 1, true);
            const ExtrusionEntityCollection loops = flattened(result);
            require_finite_positive_extrusions(loops);
            require_points_inside(narrow, loops);
        }
    }

    const ExPolygon direct_thin = rectangle(6., 12.);
    const Polygons outline = to_polygons(direct_thin);
    const Arachne::WallToolPathsParams params{
        0.10f, 0.10f, 0.80f, 30.f, 0.02f, 2
    };
    Arachne::WallToolPaths paths(outline, scaled<coord_t>(line_width),
                                scaled<coord_t>(line_width), 2, 0,
                                layer_height, params);
    const std::vector<Arachne::VariableWidthLines> &walls =
        paths.getToolPaths();
    REQUIRE_FALSE(walls.empty());
    std::vector<Arachne::VariableWidthLines> nonempty_walls = walls;
    REQUIRE_FALSE(Arachne::WallToolPaths::removeEmptyToolPaths(
                      nonempty_walls));
    for (const Arachne::VariableWidthLines &group : nonempty_walls) {
        for (const Arachne::ExtrusionLine &wall : group) {
            REQUIRE(wall.junctions.size() >= 2);
            REQUIRE(std::isfinite(unscale<double>(wall.getLength())));
            REQUIRE(wall.getLength() > 0);
            for (const Arachne::ExtrusionJunction &junction : wall.junctions) {
                REQUIRE(junction.w > 0);
                REQUIRE(std::isfinite(unscale<double>(junction.w)));
                REQUIRE(direct_thin.contains(junction.p));
            }
        }
    }
}

TEST_CASE("Current normal and fuzzy perimeters emit valid finite paths",
          "[Perimeter][Fuzzy][Current]")
{
    const ExPolygon shape = rectangle(16., 12.);
    for (const bool arachne : { false, true }) {
        for (const bool fuzzy : { false, true }) {
            DYNAMIC_SECTION((arachne ? "Arachne " : "Classic ") +
                            std::string(fuzzy ? "fuzzy" : "normal"))
            {
                const PerimeterResult result =
                    generate_perimeters(shape, arachne, fuzzy, 2, false);
                const ExtrusionEntityCollection loops = flattened(result);
                require_finite_positive_extrusions(loops);
                if (!fuzzy)
                    require_loops_inside(shape, loops);
                REQUIRE(std::all_of(
                    loops.entities.begin(), loops.entities.end(),
                    [](const ExtrusionEntity *entity) {
                        return entity->is_loop();
                    }));
            }
        }
    }
}
