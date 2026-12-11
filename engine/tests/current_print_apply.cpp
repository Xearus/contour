#include <catch2/catch.hpp>

#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <string>
#include <vector>

using namespace Slic3r;

namespace {

DynamicPrintConfig current_config(unsigned int filaments = 1)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_num_filaments(filaments);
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
    config.option<ConfigOptionStrings>("filament_start_gcode")->values =
        std::vector<std::string>(filaments);
    config.option<ConfigOptionStrings>("filament_end_gcode")->values =
        std::vector<std::string>(filaments);
    return config;
}

ModelObject *add_cube(Model &model, double x = 0., double z = 4.)
{
    ModelObject *object = model.add_object();
    object->name = "apply-cube-" + std::to_string(model.objects.size());
    object->add_volume(make_cube(8., 8., z));
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(x, 0., 0.));
    object->ensure_on_bed();
    return object;
}

void require_valid_state(const Print &print)
{
    REQUIRE(print.objects().size() == 1);
    const PrintObject &object = *print.objects().front();
    CHECK(object.step_state_with_timestamp(posSlice).state ==
          PrintStateBase::DONE);
    CHECK(object.step_state_with_timestamp(posPerimeters).state ==
          PrintStateBase::DONE);
    CHECK(object.step_state_with_timestamp(posInfill).state ==
          PrintStateBase::DONE);
}

const PrintObject *find_print_object(const Print &print, ObjectID model_object_id)
{
    for (const PrintObject *object : print.objects())
        if (object->model_object()->id() == model_object_id)
            return object;
    return nullptr;
}

} // namespace

TEST_CASE("Current PrintApply synchronizes model identity and remains stable",
          "[PrintApply][Lifecycle][Current]")
{
    Model model;
    ModelObject *source = add_cube(model);
    const ObjectID object_id = source->id();
    const ObjectID volume_id = source->volumes.front()->id();
    const ObjectID instance_id = source->instances.front()->id();
    DynamicPrintConfig config = current_config();
    Print print;

    REQUIRE(print.empty());
    const PrintBase::ApplyStatus first = print.apply(model, config);
    CHECK((first == PrintBase::APPLY_STATUS_CHANGED ||
           first == PrintBase::APPLY_STATUS_INVALIDATED));
    REQUIRE(print.objects().size() == 1);
    const ModelObject *backend = print.objects().front()->model_object();
    CHECK(backend != source);
    CHECK(backend->id() == object_id);
    CHECK(backend->volumes.front()->id() == volume_id);
    CHECK(backend->instances.front()->id() == instance_id);
    CHECK(print.model().objects.front() == backend);
    CHECK(print.num_print_regions() == 1);
    CHECK(print.objects().front()->all_regions().size() == 1);

    const PrintObject *print_object = print.objects().front();
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    CHECK(print.objects().front() == print_object);
    source->name = "renamed-at-the-model-level";
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    CHECK(backend->name == "renamed-at-the-model-level");
}

TEST_CASE("Current PrintApply invalidates only the selected current state",
          "[PrintApply][Invalidation][State][Current]")
{
    Model model;
    ModelObject *source = add_cube(model);
    DynamicPrintConfig config = current_config();
    Print print;
    REQUIRE(print.apply(model, config) != PrintBase::APPLY_STATUS_UNCHANGED);
    print.set_status_silent();
    print.set_no_check_flag(true);
    print.process();
    require_valid_state(print);

    const PrintObject *object = print.objects().front();
    const PrintStateBase::TimeStamp slice_before =
        object->step_state_with_timestamp(posSlice).timestamp;
    config.option<ConfigOptionPercent>("sparse_infill_density")->value = 25.;
    REQUIRE(print.apply(model, config) == PrintBase::APPLY_STATUS_INVALIDATED);
    CHECK(object->step_state_with_timestamp(posSlice).state ==
          PrintStateBase::DONE);
    CHECK(object->step_state_with_timestamp(posSlice).timestamp == slice_before);
    CHECK(object->step_state_with_timestamp(posInfill).state ==
          PrintStateBase::INVALID);
    CHECK(object->step_state_with_timestamp(posPerimeters).state ==
          PrintStateBase::DONE);
    CHECK(print.step_state_with_timestamp(psGCodeExport).state ==
          PrintStateBase::INVALID);
    REQUIRE(object->all_regions().size() == 1);
    CHECK(object->all_regions().front().get().config().sparse_infill_density.value ==
          Approx(25.));

    print.process();
    require_valid_state(print);
    source->config.set("brim_width", 3.);
    REQUIRE(print.apply(model, config) == PrintBase::APPLY_STATUS_INVALIDATED);
    CHECK(object->config().brim_width.value == Approx(3.));
    CHECK(object->step_state_with_timestamp(posSlice).state ==
          PrintStateBase::DONE);
    CHECK(object->step_state_with_timestamp(posSupportMaterial).state ==
          PrintStateBase::INVALID);
    CHECK(print.model().objects.front()->config.has("brim_width"));
}

TEST_CASE("Current PrintApply applies volume material and extruder configuration",
          "[PrintApply][Region][Extruder][Material][Current]")
{
    Model model;
    ModelObject *source = add_cube(model);
    ModelMaterial *material = model.add_material("second-filament");
    material->config.set("extruder", 2);
    source->volumes.front()->set_material_id("second-filament");
    DynamicPrintConfig config = current_config(2);
    Print print;
    REQUIRE(print.apply(model, config) != PrintBase::APPLY_STATUS_UNCHANGED);
    REQUIRE(print.objects().size() == 1);
    const PrintObject &object = *print.objects().front();
    REQUIRE(object.all_regions().size() == 1);
    const PrintRegion &initial_region = object.all_regions().front().get();
    CHECK(initial_region.config().wall_filament.value == 2);
    CHECK(initial_region.config().sparse_infill_filament.value == 2);
    CHECK(initial_region.config().solid_infill_filament.value == 2);
    CHECK(object.model_object()->volumes.front()->material_id() ==
          "second-filament");

    ModelMaterial *new_material =
        print.model().materials.at("second-filament");
    CHECK(new_material != material);
    CHECK(new_material->config.extruder() == 2);
    config.option<ConfigOptionStrings>("filament_type")->values =
        { "PLA", "PETG" };
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    CHECK(print.config().filament_type.get_at(1) == "PETG");
    CHECK(object.all_regions().front().get().config().wall_filament.value == 2);

    source->volumes.front()->config.set("wall_filament", 2);
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    CHECK(object.all_regions().front().get().config().wall_filament.value == 2);
    CHECK(object.all_regions().front().get().config().sparse_infill_filament.value ==
          2);
    CHECK(object.model_object()->volumes.front()->config.opt_int("wall_filament") ==
          2);
}

TEST_CASE("Current PrintApply tracks object and support-volume membership changes",
          "[PrintApply][ModelObjects][Support][Current]")
{
    Model model;
    ModelObject *first = add_cube(model, 0.);
    DynamicPrintConfig config = current_config();
    Print print;
    print.apply(model, config);
    REQUIRE(print.objects().size() == 1);
    const PrintObject *first_print_object = print.objects().front();

    ModelObject *second = add_cube(model, 30.);
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    REQUIRE(print.objects().size() == 2);
    CHECK(find_print_object(print, first->id()) == first_print_object);
    CHECK(find_print_object(print, second->id()) != nullptr);

    ModelVolume *support =
        second->add_volume(make_cube(4., 4., 2.),
                           ModelVolumeType::SUPPORT_ENFORCER);
    const ObjectID support_id = support->id();
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    REQUIRE(find_print_object(print, second->id())
                ->model_object()
                ->volumes.size() == 2);
    CHECK(find_print_object(print, second->id())
              ->model_object()
              ->volumes.back()
              ->id() ==
          support_id);
    CHECK(find_print_object(print, second->id())
              ->model_object()
              ->volumes.back()
              ->type() == ModelVolumeType::SUPPORT_ENFORCER);

    model.delete_object(second->id());
    CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_CHANGED);
    REQUIRE(print.objects().size() == 1);
    CHECK(find_print_object(print, first->id()) == first_print_object);
    CHECK(print.model().objects.size() == 1);
}

TEST_CASE("Current PrintApply exposes semantic validation errors after apply",
          "[PrintApply][Validate][Errors][Current]")
{
    Model model;
    add_cube(model, 0.);
    add_cube(model, 30.);
    DynamicPrintConfig config = current_config();
    config.set_deserialize_strict("print_sequence", "by object");
    config.set_deserialize_strict("timelapse_type", "1");
    Print print;
    CHECK(print.apply(model, config) != PrintBase::APPLY_STATUS_UNCHANGED);

    const StringObjectException error = print.validate();
    REQUIRE_FALSE(error.string.empty());
    CHECK(error.string.find("Smooth") != std::string::npos);
    CHECK(error.string.find("by object") != std::string::npos);

    config.option<ConfigOptionEnum<PrintSequence>>("print_sequence")->value =
        PrintSequence::ByLayer;
    config.set("spiral_mode", true);
    print.apply(model, config);
    const StringObjectException spiral_error = print.validate();
    REQUIRE_FALSE(spiral_error.string.empty());
    CHECK(spiral_error.string.find("multiple objects") != std::string::npos);
    CHECK(spiral_error.opt_key == "spiral_mode");
}
