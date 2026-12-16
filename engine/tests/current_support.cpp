#include <catch2/catch.hpp>

#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Brim.hpp"
#include "libslic3r/BrimEarsPoint.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <utility>

using namespace Slic3r;

namespace Slic3r {

bool compSecondMoment(Polygon poly, Vec2d &sm);
bool compSecondMoment(const ExPolygons &expolys, double &sm_x, double &sm_y);
Polygons tryExPolygonOffset(
    const ExPolygons island_area, const Print &print, const Flow &flow);

} // namespace Slic3r

namespace {

DynamicPrintConfig support_defaults()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    return config;
}

void add_bridge(Model &model, double offset_x = 0.)
{
    ModelObject *object = model.add_object();
    TriangleMesh pillar = make_cube(4., 4., 10.);
    pillar.translate(Vec3f(8., 0., 0.));
    TriangleMesh beam = make_cube(20., 4., 2.);
    beam.translate(Vec3f(0., 0., 10.));
    object->add_volume(pillar);
    object->add_volume(beam);
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(offset_x, 0., 0.));
}

void add_perforated_overhang(Model &model)
{
    ModelObject *object = model.add_object();

    TriangleMesh floor = make_cube(20., 20., 2.);
    TriangleMesh roof = make_cube(20., 20., 2.);
    roof.translate(Vec3f(0., 0., 12.));
    object->add_volume(floor);
    object->add_volume(roof);

    for (const Vec3f &offset : {
             Vec3f(0., 0., 2.), Vec3f(16., 0., 2.),
             Vec3f(0., 16., 2.), Vec3f(16., 16., 2.) }) {
        TriangleMesh pillar = make_cube(4., 4., 10.);
        pillar.translate(offset);
        object->add_volume(pillar);
    }
    object->add_instance();
}

void add_bridge_with_enforcer(Model &model)
{
    add_bridge(model);
    ModelObject *object = model.objects.front();
    TriangleMesh enforcer = make_cube(12., 3., 4.);
    enforcer.translate(Vec3f(4., 0.5, 8.));
    object->add_volume(std::move(enforcer), ModelVolumeType::SUPPORT_ENFORCER);
}

void set_support_filaments(
    ModelObject &object, int model_filament, int support_filament,
    int support_interface_filament)
{
    object.config.set("extruder", model_filament);
    object.config.set("enable_support", true);
    object.config.set("enforce_support_layers", 20);
    object.config.set("support_filament", support_filament);
    object.config.set("support_interface_filament", support_interface_filament);
}

void process_bridge(Print &print, double initial_layer_height)
{
    Model model;
    add_bridge(model);

    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set("initial_layer_print_height", initial_layer_height);

    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();
}

DynamicPrintConfig wipe_tower_config()
{
    DynamicPrintConfig config = support_defaults();
    config.set_num_filaments(2);
    config.set("enable_prime_tower", true);
    config.set("enable_support", true);
    config.set("single_extruder_multi_material", true);
    config.set_deserialize_strict("timelapse_type", "1");
    config.option<ConfigOptionFloats>("filament_diameter")->values = { 1.75, 1.75 };
    config.option<ConfigOptionStrings>("filament_colour")->values =
        { "#FF0000", "#00FF00" };
    config.option<ConfigOptionStrings>("filament_type")->values = { "PLA", "PLA" };
    return config;
}

void prepare_wipe_tower_model(Model &model, unsigned object_count)
{
    for (unsigned i = 0; i < object_count; ++i)
        add_bridge(model, 30. * i);
}

void apply_model(Print &print, Model &model, const DynamicPrintConfig &config)
{
    for (ModelObject *object : model.objects) {
        object->ensure_on_bed();
        print.auto_assign_extruders(object);
    }
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
}

void require_generated_support(const PrintObject &object)
{
    ConstSupportLayerPtrsAdaptor layers = object.support_layers();
    REQUIRE_FALSE(layers.empty());
    REQUIRE(std::all_of(layers.begin(), layers.end(), [](const SupportLayer *layer) {
        return !layer->support_fills.empty()
            && layer->support_fills.total_volume() > 0.;
    }));
}

void process_print(Print &print, Model &model, DynamicPrintConfig &config)
{
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();
}

struct DirectBrimResult
{
    Polylines paths;
    Polygons  islands;
    size_t    collections = 0;
};

class TestBrimPrint : public Print
{
public:
    using Print::make_try_cancel;
};

ExPolygon brim_rectangle(double min_x, double min_y, double max_x, double max_y)
{
    return ExPolygon(Polygon({
        Point(scale_(min_x), scale_(min_y)),
        Point(scale_(max_x), scale_(min_y)),
        Point(scale_(max_x), scale_(max_y)),
        Point(scale_(min_x), scale_(max_y)),
    }));
}

DirectBrimResult direct_brim(
    const char *brim_type, double width, double gap,
    const ExPolygons &bottom_slices, const BrimPoints &brim_points = {})
{
    DynamicPrintConfig config = support_defaults();
    config.set_deserialize_strict("brim_type", brim_type);
    config.set("brim_width", width);
    config.set("brim_object_gap", gap);
    config.set("skirt_loops", 0);
    config.set("enable_support", false);

    Model model;
    ModelObject *model_object = model.add_object();
    ModelVolume *volume = model_object->add_volume(make_cube(10., 10., 1.));
    model_object->add_instance();
    model_object->brim_points = brim_points;

    TestBrimPrint print;
    apply_model(print, model, config);
    PrintObject &object = *print.get_object(0);
    object.clear_layers();
    object.firstLayerObjGroupsMod().clear();

    Layer *layer = object.add_layer(0, 0.2, 0.2, 0.1);
    LayerRegion *region = layer->add_region(&object.printing_region(0));
    region->slices.append(bottom_slices, stInternal);
    layer->lslices = bottom_slices;
    object.firstLayerObjGroupsMod().push_back(groupedVolumeSlices{});
    object.firstLayerObjGroupsMod().back().volume_ids.push_back(volume->id());
    object.firstLayerObjGroupsMod().back().slices = bottom_slices;

    std::map<ObjectID, ExtrusionEntityCollection> brim_map;
    std::map<ObjectID, ExtrusionEntityCollection> support_brim_map;
    std::vector<std::pair<ObjectID, unsigned int>> object_print_vector{
        { object.id(), 1 }
    };
    std::vector<unsigned int> print_extruders{0};
    DirectBrimResult result;
    make_brim(print, print.make_try_cancel(), result.islands, brim_map,
              support_brim_map, object_print_vector, print_extruders);
    result.collections = brim_map.size() + support_brim_map.size();
    for (const auto &entry : brim_map)
        entry.second.collect_polylines(result.paths);
    for (const auto &entry : support_brim_map)
        entry.second.collect_polylines(result.paths);
    return result;
}

double total_path_length(const Polylines &paths)
{
    return std::accumulate(paths.begin(), paths.end(), 0.,
        [](double length, const Polyline &path) { return length + path.length(); });
}

bool has_support_role(const SupportLayer &layer, ExtrusionRole role)
{
    const ExtrusionEntityCollection flattened = layer.support_fills.flatten();
    return std::any_of(flattened.entities.begin(), flattened.entities.end(),
        [role](const ExtrusionEntity *entity) { return entity->role() == role; });
}

bool has_support_role(const PrintObject &object, ExtrusionRole role)
{
    ConstSupportLayerPtrsAdaptor layers = object.support_layers();
    return std::any_of(layers.begin(), layers.end(),
        [role](const SupportLayer *layer) { return has_support_role(*layer, role); });
}

double total_support_volume(const PrintObject &object)
{
    double volume = 0.;
    for (const SupportLayer *layer : object.support_layers())
        volume += layer->support_fills.total_volume();
    return volume;
}

Points support_path_points(const PrintObject &object, ExtrusionRole role)
{
    Points points;
    for (const SupportLayer *layer : object.support_layers()) {
        const ExtrusionEntityCollection flattened = layer->support_fills.flatten();
        for (const ExtrusionEntity *entity : flattened.entities)
            if (entity->role() == role)
                entity->collect_points(points);
    }
    return points;
}

void require_valid_support(const Print &print)
{
    REQUIRE_FALSE(print.objects().empty());
    const PrintObject &object = *print.objects().front();
    ConstSupportLayerPtrsAdaptor layers = object.support_layers();
    REQUIRE_FALSE(layers.empty());
    REQUIRE(total_support_volume(object) > 0.);
    for (size_t i = 0; i < layers.size(); ++i) {
        const SupportLayer &layer = *layers[i];
        REQUIRE(std::isfinite(layer.print_z));
        REQUIRE(std::isfinite(layer.height));
        REQUIRE(layer.print_z > 0.);
        REQUIRE(layer.height > 0.);
        if (!layer.support_fills.empty()) {
            REQUIRE(std::isfinite(layer.support_fills.total_volume()));
            REQUIRE(layer.support_fills.total_volume() > 0.);
        }
        if (i > 0)
            REQUIRE(layer.print_z > layers[i - 1]->print_z);
    }
}

struct SupportGeometrySnapshot
{
    std::vector<double> layer_z;
    std::vector<double> layer_height;
    std::vector<double> volume;
    Points              path_points;
};

SupportGeometrySnapshot support_geometry_snapshot(const PrintObject &object)
{
    SupportGeometrySnapshot snapshot;
    for (const SupportLayer *layer : object.support_layers()) {
        snapshot.layer_z.push_back(layer->print_z);
        snapshot.layer_height.push_back(layer->height);
        snapshot.volume.push_back(layer->support_fills.total_volume());
        const ExtrusionEntityCollection flattened = layer->support_fills.flatten();
        for (const ExtrusionEntity *entity : flattened.entities)
            entity->collect_points(snapshot.path_points);
    }
    return snapshot;
}

} // namespace

TEST_CASE("Current support creates deterministic three-layer raft extrusion geometry",
          "[Support][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(20., 20., 20.));
    object->add_instance();

    DynamicPrintConfig config = support_defaults();
    config.set("raft_layers", 3);

    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();

    ConstSupportLayerPtrsAdaptor layers = print.objects().front()->support_layers();
    REQUIRE(layers.size() == 3);
    REQUIRE(layers[0]->print_z == Approx(0.2));
    REQUIRE(layers[1]->print_z == Approx(0.5));
    REQUIRE(layers[2]->print_z == Approx(0.8));
    for (const SupportLayer *layer : layers) {
        REQUIRE_FALSE(layer->support_fills.empty());
        REQUIRE(layer->support_fills.total_volume() > 0.);
    }
}

TEST_CASE("Current support honors bridge first layer and layer-height bounds",
          "[Support][Current]")
{
    Print print;
    process_bridge(print, 0.4);

    ConstSupportLayerPtrsAdaptor layers = print.objects().front()->support_layers();
    REQUIRE_FALSE(layers.empty());
    REQUIRE(layers.front()->print_z == Approx(0.4));
    for (size_t i = 1; i < layers.size(); ++i) {
        const double delta = layers[i]->print_z - layers[i - 1]->print_z;
        REQUIRE(delta >= 0.1 - EPSILON);
        REQUIRE(delta <= 0.4 + EPSILON);
    }
    require_generated_support(*print.objects().front());
}

TEST_CASE("Current support interface uses the wipe tower and generates support",
          "[Support][WipeTower][Current]")
{
    DynamicPrintConfig config = wipe_tower_config();
    auto *is_support = config.option<ConfigOptionBools>("filament_is_support", true);
    is_support->get_at(1) = true;

    Print print;
    Model model;
    prepare_wipe_tower_model(model, 1);
    set_support_filaments(*model.objects.front(), 1, 0, 2);
    apply_model(print, model, config);

    REQUIRE(print.has_wipe_tower());
    REQUIRE(print.support_material_on_wipe_tower());
    print.process();

    require_generated_support(*print.objects().front());
    REQUIRE(print.wipe_tower_data().number_of_toolchanges > 0);
}

TEST_CASE("Current cross-filament support generates tower and all object supports",
          "[Support][WipeTower][Current]")
{
    DynamicPrintConfig config = wipe_tower_config();
    Print print;
    Model model;
    prepare_wipe_tower_model(model, 2);
    set_support_filaments(*model.objects[0], 1, 0, 2);
    set_support_filaments(*model.objects[1], 2, 0, 1);
    apply_model(print, model, config);

    REQUIRE(print.support_material_on_wipe_tower());
    print.process();

    REQUIRE(print.objects().size() == 2);
    for (const PrintObject *object : print.objects())
        require_generated_support(*object);
    REQUIRE(print.wipe_tower_data().number_of_toolchanges > 0);
}

TEST_CASE("Current support disabled leaves a perforated overhang unsupported",
          "[Support][Current]")
{
    Model model;
    add_perforated_overhang(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", false);
    config.set("raft_layers", 0);

    Print print;
    process_print(print, model, config);

    REQUIRE_FALSE(print.objects().empty());
    REQUIRE(print.objects().front()->support_layers().empty());
    REQUIRE(total_support_volume(*print.objects().front()) == 0.);
}

TEST_CASE("Current normal support generates perforated overhang interfaces",
          "[Support][Current]")
{
    Model model;
    add_perforated_overhang(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set_deserialize_strict("support_type", "normal(auto)");
    config.set_deserialize_strict("support_style", "grid");
    config.set_deserialize_strict("support_base_pattern", "rectilinear-grid");
    config.set("support_base_pattern_spacing", 1.5);
    config.set_deserialize_strict("support_interface_pattern", "rectilinear_interlaced");
    config.set("support_interface_spacing", 0.1);
    config.set("support_interface_top_layers", 2);
    config.set("support_interface_bottom_layers", 1);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterial));
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterialInterface));
}

TEST_CASE("Current manual normal support respects support enforcer volume",
          "[Support][Current]")
{
    Model model;
    add_bridge_with_enforcer(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set_deserialize_strict("support_type", "normal(manual)");
    config.set_deserialize_strict("support_style", "snug");
    config.set_deserialize_strict("support_base_pattern", "rectilinear");
    config.set_deserialize_strict("support_interface_pattern", "concentric");
    config.set("support_interface_top_layers", 1);
    config.set("support_interface_spacing", 0.);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterial));
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterialInterface));
}

TEST_CASE("Current manual tree support generates from an enforcer",
          "[Support][Current]")
{
    Model model;
    add_bridge_with_enforcer(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set_deserialize_strict("support_type", "tree(manual)");
    config.set_deserialize_strict("support_style", "tree_strong");
    config.set_deserialize_strict("support_interface_pattern", "rectilinear");
    config.set("support_interface_top_layers", 2);
    config.set("support_interface_spacing", 0.15);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterial));
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterialInterface));
}

TEST_CASE("Current automatic tree support honors differing layer heights",
          "[Support][Current]")
{
    Model model;
    add_perforated_overhang(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set("layer_height", 0.15);
    config.set("initial_layer_print_height", 0.3);
    config.set("independent_support_layer_height", true);
    config.set_deserialize_strict("support_type", "tree(auto)");
    config.set_deserialize_strict("support_style", "tree_hybrid");
    config.set_deserialize_strict("support_base_pattern", "rectilinear-grid");
    config.set_deserialize_strict("support_interface_pattern", "grid");
    config.set("support_interface_spacing", 0.25);
    config.set("support_interface_top_layers", 3);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    const PrintObject &object = *print.objects().front();
    REQUIRE(object.support_layers().front()->print_z == Approx(0.3));
    REQUIRE(std::any_of(object.support_layers().begin(), object.support_layers().end(),
        [](const SupportLayer *layer) {
            return std::abs(layer->height - 0.15) > EPSILON;
        }));
    REQUIRE(has_support_role(object, erSupportMaterialInterface));
}

TEST_CASE("Current organic tree support generates sparse nonempty geometry",
          "[Support][Current]")
{
    Model model;
    add_bridge(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set_deserialize_strict("support_type", "tree(auto)");
    config.set_deserialize_strict("support_style", "tree_organic");
    config.set_deserialize_strict("support_base_pattern", "lightning");
    config.set("support_base_pattern_spacing", 3.0);
    config.set_deserialize_strict("support_interface_pattern", "concentric");
    config.set("support_interface_top_layers", 1);
    config.set("support_interface_spacing", 0.2);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterial));
}

TEST_CASE("Current support with zero interface layers emits base fill only",
          "[Support][Current]")
{
    Model model;
    add_bridge(model);
    DynamicPrintConfig config = support_defaults();
    config.set("enable_support", true);
    config.set_deserialize_strict("support_type", "normal(auto)");
    config.set_deserialize_strict("support_base_pattern", "honeycomb");
    config.set("support_base_pattern_spacing", 1.0);
    config.set("support_interface_top_layers", 0);
    config.set("support_interface_bottom_layers", 0);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    const PrintObject &object = *print.objects().front();
    REQUIRE(has_support_role(object, erSupportMaterial));
    REQUIRE_FALSE(has_support_role(object, erSupportMaterialInterface));
}

TEST_CASE("Current support builds a five-layer raft above the model layer grid",
          "[Support][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(20., 20., 4.));
    object->add_instance();
    DynamicPrintConfig config = support_defaults();
    config.set("layer_height", 0.12);
    config.set("initial_layer_print_height", 0.3);
    config.set("raft_layers", 5);
    config.set_deserialize_strict("support_interface_pattern", "auto");
    config.set("support_interface_spacing", 0.3);

    Print print;
    process_print(print, model, config);

    require_valid_support(print);
    ConstSupportLayerPtrsAdaptor layers = print.objects().front()->support_layers();
    REQUIRE(layers.size() == 5);
    REQUIRE(layers.front()->print_z == Approx(0.3));
    REQUIRE(layers.back()->print_z > layers.front()->print_z + 1.);
    REQUIRE(has_support_role(*print.objects().front(), erSupportMaterial));
}

TEST_CASE("Current normal support base patterns produce distinct printable geometry",
          "[Support][BasePattern][Geometry][Current]")
{
    Model grid_model;
    add_perforated_overhang(grid_model);
    DynamicPrintConfig grid_config = support_defaults();
    grid_config.set("enable_support", true);
    grid_config.set_deserialize_strict("support_type", "normal(auto)");
    grid_config.set_deserialize_strict("support_base_pattern", "rectilinear-grid");
    grid_config.set("support_base_pattern_spacing", 1.0);
    Print grid_print;
    process_print(grid_print, grid_model, grid_config);

    Model honeycomb_model;
    add_perforated_overhang(honeycomb_model);
    DynamicPrintConfig honeycomb_config = grid_config;
    honeycomb_config.set_deserialize_strict("support_base_pattern", "honeycomb");
    honeycomb_config.set("support_base_pattern_spacing", 3.0);
    Print honeycomb_print;
    process_print(honeycomb_print, honeycomb_model, honeycomb_config);

    require_valid_support(grid_print);
    require_valid_support(honeycomb_print);
    const PrintObject &grid_object = *grid_print.objects().front();
    const PrintObject &honeycomb_object = *honeycomb_print.objects().front();
    REQUIRE(has_support_role(grid_object, erSupportMaterial));
    REQUIRE(has_support_role(honeycomb_object, erSupportMaterial));
    REQUIRE(total_support_volume(grid_object) > 0.);
    REQUIRE(total_support_volume(honeycomb_object) > 0.);
    const auto grid_layers = grid_object.support_layers();
    const auto honeycomb_layers = honeycomb_object.support_layers();
    REQUIRE(grid_layers.front()->print_z > 0.);
    REQUIRE(grid_layers.back()->print_z > grid_layers.front()->print_z);
    REQUIRE(honeycomb_layers.front()->print_z > 0.);
    REQUIRE(honeycomb_layers.back()->print_z >
            honeycomb_layers.front()->print_z);
    const Points grid_points =
        support_path_points(grid_object, erSupportMaterial);
    const Points honeycomb_points =
        support_path_points(honeycomb_object, erSupportMaterial);
    REQUIRE_FALSE(grid_points.empty());
    REQUIRE_FALSE(honeycomb_points.empty());
    const bool paths_equal =
        grid_points.size() == honeycomb_points.size()
        && std::equal(grid_points.begin(), grid_points.end(),
                      honeycomb_points.begin());
    CHECK_FALSE(paths_equal);
    CHECK(total_support_volume(grid_object) !=
          Approx(total_support_volume(honeycomb_object)));
}

TEST_CASE("Current support interface patterns retain fill at dense and loose spacing",
          "[Support][Interface][Geometry][Current]")
{
    Model dense_model;
    add_perforated_overhang(dense_model);
    DynamicPrintConfig dense_config = support_defaults();
    dense_config.set("enable_support", true);
    dense_config.set_deserialize_strict("support_type", "normal(auto)");
    dense_config.set_deserialize_strict("support_interface_pattern",
                                        "rectilinear_interlaced");
    dense_config.set("support_interface_spacing", 0.1);
    dense_config.set("support_interface_top_layers", 3);
    dense_config.set("support_interface_bottom_layers", 2);
    Print dense_print;
    process_print(dense_print, dense_model, dense_config);

    Model loose_model;
    add_perforated_overhang(loose_model);
    DynamicPrintConfig loose_config = dense_config;
    loose_config.set_deserialize_strict("support_interface_pattern", "concentric");
    loose_config.set("support_interface_spacing", 0.5);
    Print loose_print;
    process_print(loose_print, loose_model, loose_config);

    require_valid_support(dense_print);
    require_valid_support(loose_print);
    const PrintObject &dense_object = *dense_print.objects().front();
    const PrintObject &loose_object = *loose_print.objects().front();
    REQUIRE(has_support_role(dense_object, erSupportMaterialInterface));
    REQUIRE(has_support_role(loose_object, erSupportMaterialInterface));
    CHECK(total_support_volume(dense_object) >
          total_support_volume(loose_object));
}

TEST_CASE("Current tree support parameters change branch and interface geometry",
          "[Support][TreeSupport3D][Geometry][Current]")
{
    Model slim_model;
    add_perforated_overhang(slim_model);
    DynamicPrintConfig slim_config = support_defaults();
    slim_config.set("enable_support", true);
    slim_config.set_deserialize_strict("support_type", "tree(auto)");
    slim_config.set_deserialize_strict("support_style", "tree_strong");
    slim_config.set("tree_support_branch_angle", 55.);
    slim_config.set("tree_support_branch_distance", 2.);
    slim_config.set("tree_support_branch_diameter", 1.5);
    slim_config.set("tree_support_tip_diameter", 0.3);
    slim_config.set("support_interface_top_layers", 2);
    Print slim_print;
    process_print(slim_print, slim_model, slim_config);

    Model stout_model;
    add_perforated_overhang(stout_model);
    DynamicPrintConfig stout_config = slim_config;
    stout_config.set("tree_support_branch_angle", 20.);
    stout_config.set("tree_support_branch_distance", 6.);
    stout_config.set("tree_support_branch_diameter", 8.);
    stout_config.set("tree_support_tip_diameter", 2.);
    Print stout_print;
    process_print(stout_print, stout_model, stout_config);

    require_valid_support(slim_print);
    require_valid_support(stout_print);
    const PrintObject &slim_object = *slim_print.objects().front();
    const PrintObject &stout_object = *stout_print.objects().front();
    REQUIRE(has_support_role(slim_object, erSupportMaterial));
    REQUIRE(has_support_role(stout_object, erSupportMaterial));
    REQUIRE(has_support_role(slim_object, erSupportMaterialInterface));
    REQUIRE(has_support_role(stout_object, erSupportMaterialInterface));
    const Points slim_points =
        support_path_points(slim_object, erSupportMaterial);
    const Points stout_points =
        support_path_points(stout_object, erSupportMaterial);
    CHECK_FALSE(slim_points.empty());
    CHECK_FALSE(stout_points.empty());
    const bool points_equal = slim_points.size() == stout_points.size()
        && std::equal(slim_points.begin(), slim_points.end(),
                      stout_points.begin());
    CHECK_FALSE(points_equal);
    CHECK(total_support_volume(slim_object) !=
          Approx(total_support_volume(stout_object)));
}

TEST_CASE("Current tree support bounded parameter matrix emits finite printable geometry",
          "[Support][TreeSupport][TreeSupport3D][Matrix][Current]")
{
    enum class ModelKind { perforated, bridge, enforcer };
    struct Case
    {
        const char *name;
        ModelKind model;
        const char *support_type;
        const char *style;
        int threshold_angle;
        double branch_angle;
        int wall_loops;
        int top_layers;
        int bottom_layers;
        double layer_height;
        double top_z;
        double bottom_z;
        bool on_build_plate_only;
        bool critical_regions_only;
        double tip_diameter;
        double base_angle;
        const char *base_pattern;
    };

    const std::array<Case, 6> cases{{
        { "strong-perforated-tight", ModelKind::perforated, "tree(auto)",
          "tree_strong", 18, 20., 0, 2, 1, 0.12, 0.12, 0.08, false, false,
          0.3, 0., "rectilinear-grid" },
        { "strong-perforated-wide", ModelKind::perforated, "tree(auto)",
          "tree_strong", 65, 55., 2, 1, 0, 0.24, 0.3, 0.2, true, false,
          1.8, 45., "honeycomb" },
        { "hybrid-bridge-lean", ModelKind::bridge, "tree(auto)",
          "tree_hybrid", 25, 25., 1, 2, 0, 0.16, 0.16, 0.16, false, false,
          0.5, 30., "rectilinear" },
        { "hybrid-bridge-wide", ModelKind::bridge, "tree(auto)",
          "tree_hybrid", 70, 50., 2, 1, 2, 0.28, 0.28, 0.12, true, true,
          1.5, 75., "rectilinear-grid" },
        { "organic-enforcer-dense", ModelKind::enforcer, "tree(manual)",
          "tree_organic", 30, 30., 1, 3, 0, 0.14, 0.14, 0.1, false, false,
          0.4, 90., "lightning" },
        { "organic-enforcer-releasing", ModelKind::enforcer, "tree(manual)",
          "tree_organic", 80, 50., 0, 1, 1, 0.2, 0.4, 0.3, true, false,
          2., 15., "rectilinear" },
    }};

    for (const Case &tree_case : cases) {
        INFO("matrix case: " << tree_case.name);
        Model model;
        switch (tree_case.model) {
        case ModelKind::perforated:
            add_perforated_overhang(model);
            break;
        case ModelKind::bridge:
            add_bridge(model);
            break;
        case ModelKind::enforcer:
            add_bridge_with_enforcer(model);
            break;
        }

        DynamicPrintConfig config = support_defaults();
        config.set("enable_support", true);
        config.set_deserialize_strict("support_type", tree_case.support_type);
        config.set_deserialize_strict("support_style", tree_case.style);
        config.set("support_threshold_angle", tree_case.threshold_angle);
        config.set("tree_support_branch_angle", tree_case.branch_angle);
        config.set("tree_support_branch_distance", 2.5);
        config.set("tree_support_branch_diameter", 4.);
        config.set("tree_support_tip_diameter", tree_case.tip_diameter);
        config.set("tree_support_wall_count", tree_case.wall_loops);
        config.set("support_interface_top_layers", tree_case.top_layers);
        config.set("support_interface_bottom_layers", tree_case.bottom_layers);
        config.set("support_top_z_distance", tree_case.top_z);
        config.set("support_bottom_z_distance", tree_case.bottom_z);
        config.set("support_on_build_plate_only", tree_case.on_build_plate_only);
        config.set("support_critical_regions_only",
                   tree_case.critical_regions_only);
        config.set("support_remove_small_overhang", false);
        config.set("layer_height", tree_case.layer_height);
        config.set("initial_layer_print_height", tree_case.layer_height);
        config.set("independent_support_layer_height", false);
        config.set("support_angle", tree_case.base_angle);
        config.set_deserialize_strict("support_base_pattern",
                                     tree_case.base_pattern);
        config.set("support_base_pattern_spacing", 1.8);
        config.set_deserialize_strict("support_interface_pattern", "rectilinear");
        config.set("support_interface_spacing", 0.2);

        Print print;
        process_print(print, model, config);

        require_valid_support(print);
        const PrintObject &object = *print.objects().front();
        REQUIRE(has_support_role(object, erSupportMaterial));
        if (tree_case.top_layers > 0 || tree_case.bottom_layers > 0)
            REQUIRE(has_support_role(object, erSupportMaterialInterface));
        const SupportGeometrySnapshot snapshot =
            support_geometry_snapshot(object);
        REQUIRE_FALSE(snapshot.path_points.empty());
    }
}

TEST_CASE("Current tree support geometry is deterministic across repeated prints",
          "[Support][TreeSupport][Determinism][Current]")
{
    auto process = [](Print &print) {
        Model model;
        add_perforated_overhang(model);
        DynamicPrintConfig config = support_defaults();
        config.set("enable_support", true);
        config.set_deserialize_strict("support_type", "tree(auto)");
        config.set_deserialize_strict("support_style", "tree_hybrid");
        config.set("support_threshold_angle", 45);
        config.set("tree_support_branch_angle", 35.);
        config.set("tree_support_wall_count", 2);
        config.set("support_interface_top_layers", 2);
        config.set("support_interface_bottom_layers", 1);
        config.set("support_on_build_plate_only", true);
        config.set("support_angle", 45.);
        config.set_deserialize_strict("support_base_pattern", "rectilinear-grid");
        process_print(print, model, config);
    };

    Print first;
    Print second;
    process(first);
    process(second);

    require_valid_support(first);
    require_valid_support(second);
    const SupportGeometrySnapshot first_snapshot =
        support_geometry_snapshot(*first.objects().front());
    const SupportGeometrySnapshot second_snapshot =
        support_geometry_snapshot(*second.objects().front());
    REQUIRE(first_snapshot.layer_z == second_snapshot.layer_z);
    REQUIRE(first_snapshot.layer_height == second_snapshot.layer_height);
    REQUIRE(first_snapshot.volume.size() == second_snapshot.volume.size());
    for (size_t i = 0; i < first_snapshot.volume.size(); ++i)
        REQUIRE(first_snapshot.volume[i] ==
                Approx(second_snapshot.volume[i]).margin(0.01));
    REQUIRE(first_snapshot.path_points == second_snapshot.path_points);
}

TEST_CASE("Current manual overhang enforcer is bounded by the selected support style",
          "[Support][OverhangEnforcer][Geometry][Current]")
{
    Model grid_model;
    add_bridge_with_enforcer(grid_model);
    DynamicPrintConfig grid_config = support_defaults();
    grid_config.set("enable_support", true);
    grid_config.set("max_bridge_length", 0.);
    grid_config.set_deserialize_strict("support_type", "normal(manual)");
    grid_config.set_deserialize_strict("support_style", "grid");
    grid_config.set_deserialize_strict("support_base_pattern", "rectilinear-grid");
    grid_config.set("support_interface_top_layers", 1);
    Print grid_print;
    process_print(grid_print, grid_model, grid_config);

    Model snug_model;
    add_bridge_with_enforcer(snug_model);
    DynamicPrintConfig snug_config = grid_config;
    snug_config.set_deserialize_strict("support_style", "snug");
    snug_config.set_deserialize_strict("support_base_pattern", "rectilinear");
    Print snug_print;
    process_print(snug_print, snug_model, snug_config);

    require_valid_support(grid_print);
    require_valid_support(snug_print);
    const PrintObject &grid_object = *grid_print.objects().front();
    const PrintObject &snug_object = *snug_print.objects().front();
    REQUIRE(grid_object.support_layers().front()->print_z ==
            snug_object.support_layers().front()->print_z);
    CHECK(total_support_volume(grid_object) !=
          Approx(total_support_volume(snug_object)));
    REQUIRE(has_support_role(grid_object, erSupportMaterialInterface));
    REQUIRE(has_support_role(snug_object, erSupportMaterialInterface));
}

TEST_CASE("Current brim types select outer and inner extrusion geometry",
          "[Brim][Current]")
{
    ExPolygon ring = brim_rectangle(0., 0., 12., 12.);
    Polygon hole = brim_rectangle(4., 4., 8., 8.).contour;
    hole.make_clockwise();
    ring.holes.push_back(std::move(hole));
    const ExPolygons bottom{ring};

    const DirectBrimResult outer =
        direct_brim("outer_only", 2.4, 0., bottom);
    const DirectBrimResult inner =
        direct_brim("inner_only", 2.4, 0., bottom);
    const DirectBrimResult both =
        direct_brim("outer_and_inner", 2.4, 0., bottom);
    const DirectBrimResult none =
        direct_brim("no_brim", 2.4, 0., bottom);

    REQUIRE_FALSE(outer.paths.empty());
    REQUIRE_FALSE(inner.paths.empty());
    REQUIRE_FALSE(both.paths.empty());
    CHECK(total_path_length(both.paths) >
          std::max(total_path_length(outer.paths),
                   total_path_length(inner.paths)));
    CHECK(none.paths.empty());
    CHECK(none.collections == 0);
}

TEST_CASE("Current brim width gap and disconnected islands affect public output",
          "[Brim][Geometry][Current]")
{
    const ExPolygons two_islands{
        brim_rectangle(0., 0., 6., 6.),
        brim_rectangle(14., 0., 20., 6.)
    };
    const DirectBrimResult narrow =
        direct_brim("outer_only", 1.2, 0., two_islands);
    const DirectBrimResult wide =
        direct_brim("outer_only", 4., 0., two_islands);
    const DirectBrimResult gapped =
        direct_brim("outer_only", 2., 1.2, two_islands);

    REQUIRE_FALSE(narrow.paths.empty());
    REQUIRE_FALSE(wide.paths.empty());
    REQUIRE_FALSE(gapped.paths.empty());
    CHECK(total_path_length(wide.paths) > total_path_length(narrow.paths));
    CHECK(get_extents(gapped.paths).size().x() >
          get_extents(narrow.paths).size().x());
    CHECK(narrow.islands.size() >= 2);
    CHECK(wide.islands.size() >= 2);
}

TEST_CASE("Current brim ears and shape helpers cover valid stale and empty data",
          "[Brim][BrimEars][Geometry][Current]")
{
    const ExPolygons bottom{brim_rectangle(-5., -5., 5., 5.)};
    BrimPoints points{
        BrimPoint(0.f, 0.f, -0.1f, 8.f, 0),
        BrimPoint(10.f, 10.f, -0.1f, 8.f, 0),
        BrimPoint(10.f, 10.f, -0.1f, 8.f, 999),
    };
    DynamicPrintConfig ear_config = support_defaults();
    ear_config.set_deserialize_strict("brim_type", "brim_ears");
    ear_config.set("brim_object_gap", 0.15);
    ear_config.set("skirt_loops", 0);
    Model ear_model;
    ModelObject *ear_object = ear_model.add_object();
    ear_object->add_volume(make_cube(10., 10., 1.));
    ear_object->add_instance();
    ear_object->brim_points = points;
    Print ear_print;
    process_print(ear_print, ear_model, ear_config);
    REQUIRE(ear_print.has_brim());
    REQUIRE(ear_print.objects().front()->model_object()->brim_points.size() ==
            points.size());
    Polylines ear_paths;
    for (const auto &entry : ear_print.get_brimMap())
        entry.second.collect_polylines(ear_paths);
    CHECK(std::all_of(ear_paths.begin(), ear_paths.end(),
                      [](const Polyline &path) { return path.size() >= 2; }));

    Vec2d square_moment;
    REQUIRE(compSecondMoment(bottom.front().contour, square_moment));
    CHECK(square_moment.x() > 0.);
    CHECK(square_moment.y() > 0.);

    double moment_x = 0.;
    double moment_y = 0.;
    REQUIRE(compSecondMoment(ExPolygons{bottom.front(),
                                      brim_rectangle(30., 0., 40., 10.)},
                             moment_x, moment_y));
    CHECK(moment_x > square_moment.x());
    CHECK(moment_y > square_moment.y());
    CHECK_FALSE(compSecondMoment(ExPolygons{}, moment_x, moment_y));
    CHECK_FALSE(compSecondMoment(Polygon{}, square_moment));
}

TEST_CASE("Current brim offset helper terminates on empty and thin areas",
          "[Brim][Geometry][Current]")
{
    DynamicPrintConfig config = support_defaults();
    Print print;
    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(10., 10., 1.));
    object->add_instance();
    apply_model(print, model, config);
    const Flow flow = print.brim_flow();

    CHECK(tryExPolygonOffset({}, print, flow).empty());
    const ExPolygons thin{
        brim_rectangle(0., 0., 0.3, 0.3)
    };
    const Polygons loops = tryExPolygonOffset(thin, print, flow);
    CHECK(std::all_of(loops.begin(), loops.end(),
                      [](const Polygon &loop) { return loop.size() >= 3; }));
}

TEST_CASE("Current brim config rejects invalid public values",
          "[Brim][Config][Current]")
{
    DynamicPrintConfig config = support_defaults();
    REQUIRE_THROWS_AS(config.set_deserialize_strict("brim_type",
                                                     "definitely_not_a_brim"),
                      BadOptionValueException);
    REQUIRE_THROWS_AS(config.set_deserialize_strict("brim_width", "wide"),
                      BadOptionValueException);
}
