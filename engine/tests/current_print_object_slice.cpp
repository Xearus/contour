#include <catch2/catch.hpp>

#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleMeshSlicer.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig slicing_config(double layer_height = 0.2,
                                 double first_layer_height = 0.2)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(1);
    config.set("layer_height", layer_height);
    config.set("initial_layer_print_height", first_layer_height);
    config.set("skirt_loops", 0);
    config.set("brim_width", 0.);
    config.set("enable_support", false);
    config.option<ConfigOptionFloats>("nozzle_diameter")->values = { 0.4 };
    config.option<ConfigOptionFloats>("min_layer_height")->values = { 0.1 };
    config.option<ConfigOptionFloats>("max_layer_height")->values = { 0.3 };
    return config;
}

ModelObject *add_object(Model &model, const TriangleMesh &mesh)
{
    ModelObject *object = model.add_object();
    object->add_volume(mesh);
    object->add_instance();
    object->ensure_on_bed();
    return object;
}

SlicingParameters slicing_parameters(double object_height)
{
    SlicingParameters params;
    params.valid = true;
    params.layer_height = 0.2;
    params.first_print_layer_height = 0.2;
    params.first_object_layer_height = 0.2;
    params.min_layer_height = 0.1;
    params.max_layer_height = 0.3;
    params.object_print_z_min = 0.;
    params.object_print_z_max = object_height;
    return params;
}

double expolygon_area_mm2(const ExPolygon &polygon)
{
    return std::abs(double(polygon.area()) * SCALING_FACTOR * SCALING_FACTOR);
}

double layer_area_mm2(const Layer &layer)
{
    double area = 0.;
    for (const ExPolygon &polygon : layer.lslices)
        area += expolygon_area_mm2(polygon);
    return area;
}

void require_valid_profile(const SlicingParameters &params,
                           const std::vector<double> &profile)
{
    REQUIRE(profile.size() % 2 == 0);
    REQUIRE(profile.size() >= 2);
    CHECK(profile.front() == Approx(0.));
    CHECK(profile[profile.size() - 2] ==
          Approx(params.object_print_z_height()).margin(1.e-6));
    for (size_t i = 0; i < profile.size(); i += 2) {
        CHECK(profile[i + 1] >= params.min_layer_height - EPSILON);
        CHECK(profile[i + 1] <= params.max_layer_height + EPSILON);
        if (i != 0)
            CHECK(profile[i] >= profile[i - 2]);
    }
}

PrintObject *slice_object(Print &print, Model &model,
                          const DynamicPrintConfig &config)
{
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    PrintObject *object = print.get_object(0);
    REQUIRE(object != nullptr);
    object->slice();
    return object;
}

} // namespace

TEST_CASE("Current mesh slicing returns deterministic contours and empty outside slabs",
          "[PrintObjectSlice][TriangleMeshSlicer][Current]")
{
    const indexed_triangle_set cube = make_cube(10., 8., 4.).its;
    const std::vector<float> zs = { -1.f, 0.2f, 2.f, 3.8f, 5.f };
    const std::vector<ExPolygons> slices = slice_mesh_ex(cube, zs);

    REQUIRE(slices.size() == zs.size());
    CHECK(slices[0].empty());
    CHECK(slices[4].empty());
    for (size_t i = 1; i <= 3; ++i) {
        REQUIRE(slices[i].size() == 1);
        CHECK(slices[i][0].contour.size() == 4);
        CHECK(expolygon_area_mm2(slices[i][0]) == Approx(80.).margin(0.01));
    }

    const std::vector<ExPolygons> empty =
        slice_mesh_ex(indexed_triangle_set(), { 0.5f, 1.5f });
    REQUIRE(empty.size() == 2);
    CHECK(empty[0].empty());
    CHECK(empty[1].empty());
}

TEST_CASE("Current mesh slicing tracks pyramid taper and a tilted solid",
          "[PrintObjectSlice][Contours][Current]")
{
    const indexed_triangle_set pyramid = make_pyramid(8., 4.).its;
    const std::vector<ExPolygons> slices =
        slice_mesh_ex(pyramid, { 0.5f, 2.f, 3.5f });
    REQUIRE(slices.size() == 3);
    REQUIRE(std::all_of(slices.begin(), slices.end(), [](const ExPolygons &s) {
        return s.size() == 1 && s.front().contour.size() >= 4;
    }));
    const double lower = expolygon_area_mm2(slices[0][0]);
    const double middle = expolygon_area_mm2(slices[1][0]);
    const double upper = expolygon_area_mm2(slices[2][0]);
    CHECK(lower > middle + 5.);
    CHECK(middle > upper + 5.);

    TriangleMesh tilted = make_cube(8., 8., 4.);
    tilted.rotate_x(float(M_PI / 6.));
    MeshSlicingParamsEx params;
    const auto tilted_slices =
        slice_mesh_ex(tilted.its, { -100.f, 0.f, 1.f, 3.f, 100.f }, params);
    REQUIRE(tilted_slices.size() == 5);
    CHECK(tilted_slices.front().empty());
    CHECK(tilted_slices.back().empty());
    REQUIRE_FALSE(tilted_slices[2].empty());
    CHECK(expolygon_area_mm2(tilted_slices[2].front()) > 15.);
}

TEST_CASE("Current slicing generates fixed, ranged, and precise layer grids",
          "[PrintObjectSlice][Slicing][Current]")
{
    const SlicingParameters params = slicing_parameters(1.);
    const std::vector<coordf_t> fixed_profile =
        layer_height_profile_from_ranges(params, {});
    REQUIRE(fixed_profile == std::vector<coordf_t>({ 0., 0.2, 1., 0.2 }));
    CHECK(check_object_layers_fixed(params, fixed_profile));
    const std::vector<coordf_t> fixed =
        generate_object_layers(params, fixed_profile, false);
    REQUIRE(fixed.size() == 10);
    for (size_t i = 0; i < fixed.size(); i += 2) {
        CHECK(fixed[i] == Approx(i == 0 ? 0. : fixed[i - 1]));
        CHECK(fixed[i + 1] - fixed[i] == Approx(0.2));
        CHECK(fixed[i + 1] <= params.object_print_z_height() + EPSILON);
    }

    t_layer_config_ranges ranges;
    ModelConfig fine;
    fine.set("layer_height", 0.1);
    ranges[{ 0.2, 0.6 }] = fine;
    const std::vector<coordf_t> ranged_profile =
        layer_height_profile_from_ranges(params, ranges);
    CHECK_FALSE(check_object_layers_fixed(params, ranged_profile));
    const auto ranged_layers =
        generate_object_layers(params, ranged_profile, false);
    CHECK(ranged_layers.size() > fixed.size());
    CHECK(std::any_of(ranged_layers.begin() + 1, ranged_layers.end(),
                      [](coordf_t top) { return is_approx(top, 0.3); }));
    CHECK(custom_layer_heights_within_limits(params, ranged_profile, ranges));

    ModelConfig too_coarse;
    too_coarse.set("layer_height", 0.4);
    ranges[{ 0.6, 1. }] = too_coarse;
    CHECK_FALSE(custom_layer_heights_within_limits(params, {}, ranges));

    SlicingParameters long_params = params;
    long_params.object_print_z_max = 1.6;
    const auto precise =
        generate_object_layers(long_params,
            layer_height_profile_from_ranges(long_params, {}), true);
    REQUIRE(precise.size() >= 12);
    CHECK(precise.back() == Approx(long_params.object_print_z_max).margin(1.e-5));

    const auto edited = [&] {
        auto profile = fixed_profile;
        adjust_layer_height_profile(params, profile, 0.5, 0.05, 0.4,
                                    LAYER_HEIGHT_EDIT_ACTION_INCREASE);
        return profile;
    }();
    CHECK_FALSE(edited == fixed_profile);
    for (size_t i = 1; i < edited.size(); i += 2)
        CHECK(edited[i] >= params.min_layer_height - EPSILON);
}

TEST_CASE("Current adaptive profiles stay bounded on vertical and sloped geometry",
          "[PrintObjectSlice][Adaptive][Current]")
{
    Model cube_model;
    add_object(cube_model, make_cube(8., 8., 1.6));
    Model pyramid_model;
    add_object(pyramid_model, make_pyramid(8., 1.6));

    for (ModelObject *object :
         { cube_model.objects.front(), pyramid_model.objects.front() }) {
        const SlicingParameters params = slicing_parameters(1.6);
        const std::vector<double> adaptive =
            layer_height_profile_adaptive(params, *object, 0.2f);
        require_valid_profile(params, adaptive);
        const auto smoothed = smooth_height_profile(
            adaptive, params, HeightProfileSmoothingParams(2, true));
        require_valid_profile(params, smoothed);
        for (size_t i = 1; i < smoothed.size(); i += 2)
            CHECK(smoothed[i] <= adaptive[i] + EPSILON);
        const auto layers = generate_object_layers(params, adaptive, true);
        REQUIRE_FALSE(layers.empty());
        CHECK(layers.size() % 2 == 0);
        CHECK(layers.back() ==
              Approx(params.object_print_z_max).margin(1.e-5));
        for (size_t i = 0; i < layers.size(); i += 2)
            CHECK(layers[i + 1] > layers[i]);
    }
}

TEST_CASE("Current PrintObject slice exposes layer z and volume contours",
          "[PrintObjectSlice][PrintObject][Current]")
{
    DynamicPrintConfig config = slicing_config();
    Model model;
    add_object(model, make_cube(8., 6., 0.8));
    Print print;
    const PrintObject *object = slice_object(print, model, config);

    REQUIRE(object->layer_count() == 4);
    for (size_t i = 0; i < object->layer_count(); ++i) {
        const Layer &layer = *object->get_layer(int(i));
        CHECK(layer.height == Approx(0.2));
        CHECK(layer.print_z == Approx(0.2 * double(i + 1)));
        CHECK(layer.slice_z == Approx(layer.print_z - 0.1));
        CHECK_FALSE(layer.slicing_errors);
        REQUIRE(layer.lslices.size() == 1);
        CHECK(layer.lslices.front().contour.size() == 4);
        CHECK(layer_area_mm2(layer) == Approx(48.).margin(0.05));
    }
    REQUIRE(object->firstLayerObjSlice().size() == 1);
    CHECK(object->firstLayerObjSlice().front().slices.size() == 4);
    CHECK_FALSE(object->firstLayerObjSlice().front().slices.front().empty());

    std::vector<coordf_t> profile;
    bool reset = true;
    CHECK(PrintObject::update_layer_height_profile(
        *model.objects.front(), object->slicing_parameters(), profile, reset));
    REQUIRE(profile.size() == 4);
    CHECK(profile[0] == Approx(0.));
    CHECK(profile[1] == Approx(0.2));
    CHECK(profile[2] == Approx(0.8));
    CHECK(profile[3] == Approx(0.2));
    CHECK_FALSE(reset);

    model.objects.front()->layer_height_profile.set({ 0., 0.5, 0.8, 0.5 });
    profile.clear();
    reset = false;
    CHECK(PrintObject::update_layer_height_profile(
        *model.objects.front(), object->slicing_parameters(), profile, reset));
    CHECK(reset);
    REQUIRE(profile.size() == 4);
    CHECK(profile[1] == Approx(0.2));
    CHECK(profile[3] == Approx(0.2));
}

TEST_CASE("Current PrintObject slicing rejects an unprintably thin model",
          "[PrintObjectSlice][SlicingError][Current]")
{
    DynamicPrintConfig config = slicing_config(0.5, 0.5);
    Model model;
    add_object(model, make_cube(8., 8., 0.05));
    Print print;
    print.apply(model, config);
    print.set_status_silent();
    print.set_no_check_flag(true);
    CHECK_THROWS_AS(print.process(), Slic3r::SlicingError);
}

