#include <catch2/catch.hpp>

#include "libslic3r/Model.hpp"
#include "libslic3r/MultiMaterialSegmentation.hpp"
#include "libslic3r/PaintReproject.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include <algorithm>
#include <numeric>

using namespace Slic3r;

namespace {

constexpr float CubeSize = 8.f;

ModelVolume *add_cube_volume(Model &model)
{
    ModelObject *object = model.add_object();
    return object->add_volume(make_cube(CubeSize, CubeSize, CubeSize));
}

void paint_facets(ModelVolume &volume,
                  const std::vector<std::pair<int, EnforcerBlockerType>> &paint)
{
    TriangleSelector selector(volume.mesh());
    for (const auto &[facet, state] : paint)
        selector.set_facet(facet, state);
    REQUIRE(volume.mmu_segmentation_facets.set(selector));
}

void paint_all_facets(ModelVolume &volume, EnforcerBlockerType state)
{
    std::vector<std::pair<int, EnforcerBlockerType>> paint;
    paint.reserve(volume.mesh().its.indices.size());
    for (int facet = 0; facet < int(volume.mesh().its.indices.size()); ++facet)
        paint.emplace_back(facet, state);
    paint_facets(volume, paint);
}

DynamicPrintConfig material_print_config(size_t filaments = 3)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(unsigned(filaments));
    config.set("layer_height", 0.2);
    config.set("initial_layer_print_height", 0.2);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.set("enable_support", false);
    config.option<ConfigOptionFloats>("filament_diameter")->values =
        std::vector<double>(filaments, 1.75);
    config.option<ConfigOptionStrings>("filament_type")->values =
        std::vector<std::string>(filaments, "PLA");
    config.option<ConfigOptionStrings>("filament_colour")->values =
        std::vector<std::string>(filaments, "#00AA00");
    return config;
}

void prepare_print(Model &model, Print &print, double segmented_region_width = 0.,
                   double interlocking_depth = 0.)
{
    DynamicPrintConfig config = material_print_config();
    config.set("mmu_segmented_region_max_width", segmented_region_width);
    config.set("mmu_segmented_region_interlocking_depth", interlocking_depth);
    for (ModelObject *object : model.objects)
        print.auto_assign_extruders(object);
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    REQUIRE_NOTHROW(print.process());
    REQUIRE_FALSE(print.objects().empty());
}

size_t nonempty_regions(const std::vector<std::vector<ExPolygons>> &regions,
                        size_t tool)
{
    size_t count = 0;
    for (const auto &layer : regions)
        if (tool < layer.size() && !layer[tool].empty())
            ++count;
    return count;
}

double region_area(const std::vector<std::vector<ExPolygons>> &regions,
                   size_t tool)
{
    double area = 0.;
    for (const auto &layer : regions)
        if (tool < layer.size())
            for (const ExPolygon &polygon : layer[tool])
                area += std::abs(double(polygon.area()))
                      * SCALING_FACTOR * SCALING_FACTOR;
    return area;
}

} // namespace

TEST_CASE("Current multimaterial TriangleSelector assigns concrete tool IDs",
          "[MultiMaterial][TriangleSelector][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    paint_facets(*volume, {
        { 0, EnforcerBlockerType::Extruder2 },
        { 1, EnforcerBlockerType::Extruder3 },
        { 2, EnforcerBlockerType::Extruder2 }
    });

    TriangleSelector roundtrip(volume->mesh());
    roundtrip.deserialize(volume->mmu_segmentation_facets.get_data(), false);
    REQUIRE(roundtrip.num_facets(EnforcerBlockerType::Extruder2) == 2);
    REQUIRE(roundtrip.num_facets(EnforcerBlockerType::Extruder3) == 1);
    REQUIRE_FALSE(roundtrip.has_facets(EnforcerBlockerType::Extruder4));

    CHECK_FALSE(volume->mmu_segmentation_facets.get_facets(
        *volume, EnforcerBlockerType::Extruder2).indices.empty());
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder3));
    CHECK(model.objects.front()->is_mm_painted());
}

TEST_CASE("Current multimaterial Model and 3MF facet roundtrips preserve paint",
          "[MultiMaterial][Model][Current]")
{
    Model model;
    ModelVolume *source = add_cube_volume(model);
    paint_facets(*source, {
        { 1, EnforcerBlockerType::Extruder1 },
        { 4, EnforcerBlockerType::Extruder3 },
        { 7, EnforcerBlockerType::Extruder2 }
    });

    Model copy(model);
    const ModelVolume &copied = *copy.objects.front()->volumes.front();
    REQUIRE(copied.mmu_segmentation_facets.equals(source->mmu_segmentation_facets));

    Model restored;
    ModelVolume *destination = add_cube_volume(restored);
    destination->mmu_segmentation_facets.reserve(
        int(source->mesh().its.indices.size()));
    for (int facet = 0; facet < int(source->mesh().its.indices.size()); ++facet) {
        destination->mmu_segmentation_facets.set_triangle_from_string(
            facet, source->mmu_segmentation_facets.get_triangle_as_string(facet));
    }
    REQUIRE(destination->mmu_segmentation_facets.equals(
        source->mmu_segmentation_facets));

    source->mmu_segmentation_facets.reset();
    CHECK_FALSE(copied.mmu_segmentation_facets.empty());
    CHECK(copied.mmu_segmentation_facets.has_facets(
        copied, EnforcerBlockerType::Extruder3));
}

TEST_CASE("Current paint reprojection preserves identity tool assignments",
          "[MultiMaterial][PaintReproject][Current]")
{
    Model source_model;
    ModelVolume *source = add_cube_volume(source_model);
    paint_facets(*source, {
        { 0, EnforcerBlockerType::Extruder2 },
        { 5, EnforcerBlockerType::Extruder3 }
    });
    PaintKeepPrepared projected;
    REQUIRE(source->reproject_paint_keep(source->mesh(), projected));

    REQUIRE(projected.mmu.equals(source->mmu_segmentation_facets));
    CHECK(projected.mmu.has_facets(*source, EnforcerBlockerType::Extruder2));
    CHECK(projected.mmu.has_facets(*source, EnforcerBlockerType::Extruder3));
    CHECK(projected.supported.empty());
    CHECK(projected.seam.empty());
    CHECK(projected.fuzzy.empty());
}

TEST_CASE("Current cut paint reprojection honors explicit facet provenance",
          "[MultiMaterial][PaintReproject][Cut][Current]")
{
    Model model;
    ModelVolume *source = add_cube_volume(model);
    paint_facets(*source, {
        { 2, EnforcerBlockerType::Extruder2 },
        { 8, EnforcerBlockerType::Extruder3 }
    });
    ModelVolume *destination =
        model.objects.front()->add_volume(source->mesh());
    std::vector<int> destination_to_source(source->mesh().its.indices.size());
    std::iota(destination_to_source.begin(), destination_to_source.end(), 0);

    REQUIRE(reproject_paint(
        *source, *destination, destination_to_source, Transform3d::Identity()));
    REQUIRE(destination->mmu_segmentation_facets.equals(
        source->mmu_segmentation_facets));
    CHECK(destination->mmu_segmentation_facets.has_facets(
        *destination, EnforcerBlockerType::Extruder2));
    CHECK(destination->mmu_segmentation_facets.has_facets(
        *destination, EnforcerBlockerType::Extruder3));
}

TEST_CASE("Current concatenated volume reprojection copies facets without sampling",
          "[MultiMaterial][PaintReproject][Merge][Current]")
{
    Model model;
    ModelVolume *source = add_cube_volume(model);
    paint_all_facets(*source, EnforcerBlockerType::Extruder3);
    PaintSourceVolume input;
    input.mesh = &source->mesh();
    input.mmu = &source->mmu_segmentation_facets;

    PaintKeepPrepared projected;
    REQUIRE(reproject_paint_from_volumes(
        source->mesh(), { input }, projected.supported, projected.seam,
        projected.mmu, projected.fuzzy, nullptr, nullptr, nullptr, true));
    REQUIRE(projected.mmu.equals(source->mmu_segmentation_facets));
    CHECK(projected.mmu.get_facets(
        *source, EnforcerBlockerType::Extruder3).indices.size()
        == source->mesh().its.indices.size());
}

TEST_CASE("Current paint reprojection handles cancellation and empty meshes",
          "[MultiMaterial][PaintReproject][Degenerate][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    paint_facets(*volume, {
        { 0, EnforcerBlockerType::Extruder2 }
    });
    const auto original = volume->mmu_segmentation_facets.get_data();
    const TriangleMesh original_mesh = volume->mesh();

    TriangleMesh replacement = make_cube(2., 2., 2.);
    REQUIRE_FALSE(volume->set_mesh_keep_paint(
        std::move(replacement), nullptr, [] { return true; }));
    CHECK(volume->mmu_segmentation_facets.get_data() == original);
    CHECK(volume->mesh().its.indices == original_mesh.its.indices);
    CHECK(volume->mesh().its.vertices == original_mesh.its.vertices);

    PaintKeepPrepared empty_result;
    const TriangleMesh empty_mesh;
    REQUIRE(reproject_paint_geometric(
        volume->mesh(), volume->supported_facets, volume->seam_facets,
        volume->mmu_segmentation_facets, volume->fuzzy_skin_facets,
        empty_mesh, Transform3d::Identity(), empty_result.supported,
        empty_result.seam, empty_result.mmu, empty_result.fuzzy));
    CHECK(empty_result.mmu.empty());
}

TEST_CASE("Current multimaterial segmentation produces the painted tool regions",
          "[MultiMaterial][Segmentation][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    paint_all_facets(*volume, EnforcerBlockerType::Extruder2);
    model.objects.front()->add_instance();

    Print print;
    prepare_print(model, print);
    const PrintObject &object = *print.objects().front();
    size_t cancellation_checks = 0;
    const auto regions = multi_material_segmentation_by_painting(
        object, [&] { ++cancellation_checks; });

    REQUIRE(regions.size() == object.layers().size());
    REQUIRE_FALSE(regions.empty());
    for (const auto &layer : regions)
        REQUIRE(layer.size() == 3);
    CHECK(nonempty_regions(regions, 1) > 0);
    CHECK(cancellation_checks >= object.layers().size());
}

TEST_CASE("Current multimaterial segmentation accepts an unpainted control model",
          "[MultiMaterial][Segmentation][Degenerate][Current]")
{
    Model model;
    add_cube_volume(model);
    model.objects.front()->add_instance();

    Print print;
    prepare_print(model, print);
    const PrintObject &object = *print.objects().front();
    const auto regions = multi_material_segmentation_by_painting(object, [] {});

    REQUIRE(regions.size() == object.layers().size());
    for (const auto &layer : regions)
        CHECK(layer.size() == 3);
    CHECK(nonempty_regions(regions, 1) == 0);
    CHECK(nonempty_regions(regions, 2) == 0);
}

TEST_CASE("Current multimaterial direct face colors drive mesh segmentation",
          "[MultiMaterial][Segmentation][Model][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    const size_t facet_count = volume->mesh().its.indices.size();
    REQUIRE(facet_count > 2);
    std::vector<unsigned char> face_colors(facet_count, 2);
    for (size_t facet = 0; facet < facet_count; facet += 2)
        face_colors[facet] = 3;

    REQUIRE(Model::obj_import_face_color_deal(
        face_colors, static_cast<unsigned char>(2), volume));
    CHECK(volume->extruder_id() == 2);
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder2));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder3));

    model.objects.front()->add_instance();
    Print print;
    prepare_print(model, print);
    const auto regions =
        multi_material_segmentation_by_painting(*print.objects().front(), [] {});

    REQUIRE(regions.size() == print.objects().front()->layers().size());
    CHECK(nonempty_regions(regions, 1) > 0);
    CHECK(nonempty_regions(regions, 2) > 0);
}

TEST_CASE("Current multimaterial model color assignment handles invalid inputs",
          "[MultiMaterial][Model][Invalid][Current]")
{
    CHECK_FALSE(Model::obj_import_face_color_deal({}, std::nullopt, nullptr));
    CHECK_FALSE(Model::obj_import_vertex_color_deal({}, std::nullopt, nullptr));

    Model model;
    ModelVolume *volume = add_cube_volume(model);
    CHECK_FALSE(Model::obj_import_face_color_deal(
        std::vector<unsigned char>(2, 2), std::nullopt, volume));
    CHECK_FALSE(Model::obj_import_vertex_color_deal(
        std::vector<unsigned char>(2, 2), std::nullopt, volume));
    CHECK(volume->mmu_segmentation_facets.empty());

    CHECK(Model::obj_import_face_color_deal(
        std::vector<unsigned char>(volume->mesh().its.indices.size(), 1),
        std::nullopt, volume));
    CHECK_FALSE(volume->mmu_segmentation_facets.empty());

    CHECK_FALSE(Model::obj_import_vertex_color_deal(
        {}, static_cast<unsigned char>(3), nullptr));
    CHECK_FALSE(Model::obj_import_vertex_color_deal(
        std::vector<unsigned char>(volume->mesh().its.vertices.size(), 2),
        std::nullopt, nullptr));
}

TEST_CASE("Current multimaterial model dispatch assigns volume and object colors",
          "[MultiMaterial][Model][Color][Current]")
{
    Model model;
    ModelVolume *model_part = add_cube_volume(model);
    ModelVolume *modifier = model.objects.front()->add_volume(
        make_cube(2., 2., 2.), ModelVolumeType::PARAMETER_MODIFIER);
    model_part->mmu_segmentation_facets.reserve(
        int(model_part->mesh().its.indices.size()));

    const std::vector<unsigned char> colors(
        model_part->mesh().its.indices.size(), 3);
    REQUIRE(Model::obj_import_color_deal(
        colors, static_cast<unsigned char>(2), &model,
        [](int) { return false; }));
    CHECK(model.objects.front()->config.option("extruder")->getInt() == 2);
    CHECK(model_part->extruder_id() == 2);
    CHECK(modifier->extruder_id() == 2);
    CHECK(model_part->mmu_segmentation_facets.get_facets(
        *model_part, EnforcerBlockerType::Extruder3).indices.size()
        == model_part->mesh().its.indices.size());
    CHECK(modifier->mmu_segmentation_facets.empty());
    CHECK(model.is_mm_painted());
}

TEST_CASE("Current multimaterial facet remapping honors thresholds and defaults",
          "[MultiMaterial][Model][Threshold][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    paint_facets(*volume, {
        { 0, EnforcerBlockerType::Extruder2 },
        { 1, EnforcerBlockerType::Extruder3 },
        { 2, EnforcerBlockerType::Extruder4 }
    });

    volume->mmu_segmentation_facets.shift_states_above(
        *volume, EnforcerBlockerType::Extruder2, 1);
    CHECK_FALSE(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder2));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder3));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder4));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder5));

    CHECK_FALSE(volume->mmu_segmentation_facets.replace_state(
        *volume, EnforcerBlockerType::Extruder2,
        EnforcerBlockerType::Extruder2));
    REQUIRE(volume->mmu_segmentation_facets.replace_state(
        *volume, EnforcerBlockerType::Extruder5,
        EnforcerBlockerType::Extruder3));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder3));

    volume->mmu_segmentation_facets.set_enforcer_block_type_limit(
        *volume, EnforcerBlockerType::Extruder3);
    CHECK_FALSE(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder4));
    CHECK(volume->mmu_segmentation_facets.has_facets(
        *volume, EnforcerBlockerType::Extruder3));
}

TEST_CASE("Current multimaterial volume extrusion selection respects paint coverage",
          "[MultiMaterial][Model][Volume][Current]")
{
    Model model;
    ModelVolume *volume = add_cube_volume(model);
    volume->config.set("extruder", 2);
    paint_all_facets(*volume, EnforcerBlockerType::Extruder3);
    CHECK(volume->get_extruders({}) == std::vector<int>({ 3 }));

    TriangleSelector partial(volume->mesh());
    partial.set_facet(0, EnforcerBlockerType::Extruder3);
    REQUIRE(volume->mmu_segmentation_facets.set(partial));
    CHECK(volume->get_extruders({}) ==
          std::vector<int>({ 3, 2 }));

    volume->config.set("extruder", 0);
    CHECK(volume->get_extruders({ 2, 3, 4 }) ==
          std::vector<int>({ 3, 1, 2, 4, 3 }));

    volume->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    const std::vector<int> modifier_extruders = volume->get_extruders({});
    CHECK(std::find(modifier_extruders.begin(), modifier_extruders.end(), 1)
          != modifier_extruders.end());
}

TEST_CASE("Current multimaterial segmentation observes width and cancellation paths",
          "[MultiMaterial][Segmentation][Threshold][Current]")
{
    Model full_model;
    ModelVolume *full_volume = add_cube_volume(full_model);
    paint_all_facets(*full_volume, EnforcerBlockerType::Extruder2);
    full_model.objects.front()->add_instance();
    Print full_print;
    prepare_print(full_model, full_print);
    const auto full =
        multi_material_segmentation_by_painting(*full_print.objects().front(), [] {});

    Model narrow_model;
    ModelVolume *narrow_volume = add_cube_volume(narrow_model);
    paint_all_facets(*narrow_volume, EnforcerBlockerType::Extruder2);
    narrow_model.objects.front()->add_instance();
    Print narrow_print;
    prepare_print(narrow_model, narrow_print, 1.0, 0.25);
    const auto narrow =
        multi_material_segmentation_by_painting(
            *narrow_print.objects().front(), [] {});

    CHECK(region_area(full, 1) > 0.);
    CHECK(region_area(narrow, 1) > 0.);
    CHECK(region_area(narrow, 1) < region_area(full, 1));

    CHECK_THROWS_AS(multi_material_segmentation_by_painting(
                        *full_print.objects().front(),
                        [] { throw std::runtime_error("cancelled"); }),
                    std::runtime_error);
}
