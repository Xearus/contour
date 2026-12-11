#include <catch2/catch.hpp>

#include "libslic3r/BuildVolume.hpp"
#include "libslic3r/Format/3mf.hpp"
#include "libslic3r/Model.hpp"

#include <boost/filesystem.hpp>

using namespace Slic3r;

namespace {

void require_vector(const Vec3d &actual, const Vec3d &expected,
                    double margin = 1e-5)
{
    REQUIRE(actual.x() == Approx(expected.x()).margin(margin));
    REQUIRE(actual.y() == Approx(expected.y()).margin(margin));
    REQUIRE(actual.z() == Approx(expected.z()).margin(margin));
}

void require_size(const BoundingBoxf3 &box, const Vec3d &expected,
                  double margin = 1e-5)
{
    require_vector(box.size(), expected, margin);
}

ModelObject *add_cube(Model &model, double size = 10.0)
{
    ModelObject *object =
        model.add_object("cube", "models/source.stl",
                         make_cube(size, size, size));
    object->add_instance();
    return object;
}

struct CurrentPath
{
    boost::filesystem::path value{
        boost::filesystem::current_path() / "current_model_roundtrip.3mf"
    };

    CurrentPath() { boost::filesystem::remove(value); }
    ~CurrentPath() { boost::filesystem::remove(value); }
};

} // namespace

TEST_CASE("Current model objects preserve identity copy and clone contracts",
          "[Model][Lifecycle][Current]")
{
    Model source;
    ModelObject *object = add_cube(source);
    object->module_name = "module";
    object->printable = false;
    ModelVolume *volume = object->volumes.front();
    volume->name = "solid";
    volume->config.set("extruder", 2);
    ModelInstance *instance = object->instances.front();
    instance->set_offset(Vec3d(7.0, -3.0, 2.0));

    Model copied(source);
    REQUIRE(copied.id() == source.id());
    REQUIRE(copied.objects.size() == 1);
    REQUIRE(copied.objects.front()->id() == object->id());
    REQUIRE(copied.objects.front()->volumes.front()->id() == volume->id());
    REQUIRE(copied.objects.front()->instances.front()->id() == instance->id());
    REQUIRE(copied.objects.front()->module_name == "module");
    CHECK_FALSE(copied.objects.front()->printable);
    require_vector(copied.objects.front()->instances.front()->get_offset(),
                   Vec3d(7.0, -3.0, 2.0));

    Model clone = source.make_clone(source);
    REQUIRE(clone.id() != source.id());
    REQUIRE(clone.objects.front()->id() != object->id());
    REQUIRE(clone.objects.front()->config.id() != object->config.id());
    REQUIRE(clone.objects.front()->volumes.front()->id() != volume->id());
    REQUIRE(clone.objects.front()->volumes.front()->config.id() !=
            volume->config.id());
    REQUIRE(clone.objects.front()->instances.front()->id() != instance->id());
    REQUIRE(clone.objects.front()->get_model() == &clone);
    REQUIRE(clone.objects.front()->volumes.front()->get_object() ==
            clone.objects.front());
    REQUIRE(clone.objects.front()->instances.front()->get_object() ==
            clone.objects.front());

    copied.objects.front()->name = "copied";
    copied.objects.front()->instances.front()->set_offset(Vec3d::Zero());
    CHECK(source.objects.front()->name == "cube");
    require_vector(instance->get_offset(), Vec3d(7.0, -3.0, 2.0));
}

TEST_CASE("Current model volume APIs keep materials geometry and types coherent",
          "[Model][Volume][Material][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    ModelVolume *part =
        object->add_volume(make_cube(10.0, 20.0, 30.0));
    part->name = "part";
    require_size(part->mesh().bounding_box(), Vec3d(10.0, 20.0, 30.0));
    require_vector(part->get_offset(), Vec3d(5.0, 10.0, 15.0));
    require_vector(part->source.mesh_offset, Vec3d(5.0, 10.0, 15.0));
    CHECK(part->mesh().its.indices.size() == 12);
    CHECK(part->is_model_part());
    CHECK(part->is_the_only_one_part());

    ModelMaterial *material = model.add_material("pla");
    material->attributes = {
        {"color", "#ff0000"},
        {"display", "Red PLA"}
    };
    material->config.set("extruder", 3);
    REQUIRE(model.add_material("pla") == material);
    part->set_material_id("pla");
    REQUIRE(part->material() == material);
    CHECK(part->material_id() == "pla");
    CHECK(material->config.extruder() == 3);
    CHECK(part->extruder_id() == 1);
    part->config.set("extruder", 3);
    CHECK(part->extruder_id() == 3);

    ModelVolume *modifier =
        object->add_volume(make_cube(2.0, 2.0, 2.0),
                           ModelVolumeType::PARAMETER_MODIFIER);
    ModelVolume *blocker =
        object->add_volume(make_cube(2.0, 2.0, 2.0),
                           ModelVolumeType::SUPPORT_BLOCKER);
    CHECK(modifier->is_modifier());
    CHECK(blocker->is_support_blocker());
    CHECK(blocker->is_support_modifier());
    CHECK(object->parts_count() == 1);
    CHECK(object->facets_count() == 12);
    CHECK(object->materials_count() == 2);

    object->sort_volumes(true);
    CHECK(object->volumes[0] == part);
    CHECK(object->volumes[1] == modifier);
    CHECK(object->volumes[2] == blocker);
    for (const ModelVolumeType type : {
             ModelVolumeType::MODEL_PART, ModelVolumeType::NEGATIVE_VOLUME,
             ModelVolumeType::PARAMETER_MODIFIER,
             ModelVolumeType::SUPPORT_BLOCKER,
             ModelVolumeType::SUPPORT_ENFORCER}) {
        CHECK(ModelVolume::type_from_string(ModelVolume::type_to_string(type)) ==
              type);
    }

    blocker->set_material("abs", *material);
    REQUIRE(model.get_material("abs") != nullptr);
    CHECK(model.get_material("abs")->attributes ==
          material->attributes);
    model.delete_material("abs");
    CHECK(model.get_material("abs") == nullptr);
    CHECK(blocker->material_id() == "abs");
}

TEST_CASE("Current model instance transforms drive placement mesh and bed bounds",
          "[Model][Instance][Placement][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    ModelVolume *volume =
        object->add_volume(make_cube(10.0, 20.0, 30.0));
    ModelInstance *inside = object->add_instance();
    inside->set_offset(Vec3d(20.0, 30.0, -4.0));
    inside->set_scaling_factor(Vec3d(2.0, 1.0, 0.5));
    require_size(object->instance_bounding_box(size_t(0)),
                 Vec3d(20.0, 20.0, 15.0));
    CHECK(object->get_instance_min_z(0) == Approx(-4.0).margin(1e-5));
    CHECK(object->get_instance_max_z(0) == Approx(11.0).margin(1e-5));

    TriangleMesh transformed = volume->mesh();
    transformed.transform(volume->get_matrix());
    inside->transform_mesh(&transformed);
    require_size(transformed.bounding_box(), Vec3d(20.0, 20.0, 15.0));
    require_vector(transformed.bounding_box().min,
                   object->instance_bounding_box(0).min);

    object->ensure_on_bed();
    CHECK(object->get_min_z() == Approx(0.0).margin(1e-5));
    require_vector(inside->get_offset(), Vec3d(20.0, 30.0, 0.0));

    ModelInstance *outside = object->add_instance();
    outside->set_offset(Vec3d(200.0, 200.0, 0.0));
    const BuildVolume bed({{0.0, 0.0}, {100.0, 0.0},
                           {100.0, 100.0}, {0.0, 100.0}},
                          50.0, {}, {});
    REQUIRE(bed.valid());
    REQUIRE(model.update_print_volume_state(bed) == 1);
    CHECK(inside->print_volume_state == ModelInstancePVS_Inside);
    CHECK(outside->print_volume_state == ModelInstancePVS_Fully_Outside);
    CHECK(inside->is_printable());
    CHECK_FALSE(outside->is_printable());

    REQUIRE(model.center_instances_around_point(Vec2d(50.0, 50.0)));
    const Vec3d shifted_inside = inside->get_offset();
    CHECK(model.bounding_box().center().x() == Approx(50.0).margin(1e-4));
    require_vector(inside->get_offset(), shifted_inside);
    CHECK_FALSE(model.center_instances_around_point(Vec2d(50.0, 50.0)));

    Model flattened = model.make_clone(model);
    ModelObject *flat_object = flattened.objects.front();
    TriangleMesh combined = flat_object->mesh();
    CHECK(combined.its.indices.size() == 24);
    CHECK(flattened.mesh().its.indices.size() == 24);
}

TEST_CASE("Current model deletion collapses single-volume transforms predictably",
          "[Model][Deletion][Transform][Current]")
{
    Model model;
    ModelObject *object = model.add_object();
    ModelVolume *discard =
        object->add_volume(make_cube(2.0, 3.0, 4.0));
    ModelVolume *kept =
        object->add_volume(make_cube(6.0, 8.0, 10.0));
    kept->set_offset(Vec3d(3.0, 4.0, 5.0));
    kept->set_rotation(Vec3d(0.0, 0.0, 0.0));
    ModelInstance *instance = object->add_instance();
    instance->set_offset(Vec3d(10.0, 20.0, 30.0));

    const BoundingBoxf3 kept_before =
        kept->mesh().transformed_bounding_box(
            instance->get_matrix() * kept->get_matrix());
    object->delete_volume(0);
    REQUIRE(object->volumes.size() == 1);
    CHECK(object->volumes.front() == kept);
    require_vector(kept->get_offset(), Vec3d::Zero());
    require_vector(instance->get_offset(),
                   Vec3d(13.0, 24.0, 35.0));
    require_vector(object->instance_bounding_box(0).min, kept_before.min);
    require_size(object->instance_bounding_box(0), kept_before.size());

    const ObjectID id = kept->id();
    object->delete_last_instance();
    CHECK(object->instances.empty());
    object->add_instance();
    object->clear_volumes();
    CHECK(object->volumes.empty());
    CHECK(model.delete_object(id) == false);
}

TEST_CASE("Current model lifecycle supports named lookup delete and material cleanup",
          "[Model][Lifecycle][Current]")
{
    Model model;
    ModelObject *first = add_cube(model, 4.0);
    ModelObject *second = add_cube(model, 8.0);
    first->name = "first";
    second->name = "second";
    second->volumes.front()->set_material_id("shared");
    REQUIRE(model.objects.size() == 2);
    REQUIRE(model.materials.size() == 1);

    ModelObject *cloned = model.add_object(*second);
    REQUIRE(model.objects.size() == 3);
    CHECK(cloned->id() != second->id());
    CHECK(cloned->volumes.front()->id() != second->volumes.front()->id());
    CHECK(cloned->volumes.front()->mesh_ptr() == second->volumes.front()->mesh_ptr());
    CHECK(cloned->volumes.front()->material_id() == "shared");

    const ObjectID first_id = first->id();
    REQUIRE(model.delete_object(first_id));
    REQUIRE_FALSE(model.delete_object(first_id));
    REQUIRE(model.delete_object(second));
    CHECK(model.objects.size() == 1);
    CHECK(model.objects.front() == cloned);
    model.clear_objects();
    CHECK(model.objects.empty());
    model.clear_materials();
    CHECK(model.materials.empty());
}

TEST_CASE("Current model duplicate merge and unit conversion paths are stateful",
          "[Model][Geometry][Units][Current]")
{
    Model inches;
    ModelObject *inch_object = add_cube(inches, 1.0);
    REQUIRE(inches.looks_like_imperial_units());
    inches.convert_from_imperial_units(true);
    CHECK_FALSE(inches.looks_like_imperial_units());
    require_size(inch_object->bounding_box(), Vec3d(25.4, 25.4, 25.4), 1e-4);
    CHECK(inch_object->volumes.front()->source.is_converted_from_inches);
    CHECK_FALSE(inch_object->volumes.front()->source.is_converted_from_meters);

    Model meters;
    ModelObject *meter_object = add_cube(meters, 0.001);
    REQUIRE(meters.looks_like_saved_in_meters());
    meters.convert_from_meters(true);
    CHECK_FALSE(meters.looks_like_saved_in_meters());
    require_size(meter_object->bounding_box(), Vec3d(1.0, 1.0, 1.0), 1e-4);
    CHECK(meter_object->volumes.front()->source.is_converted_from_meters);

    Model multipart;
    ModelObject *lower = add_cube(multipart, 4.0);
    lower->instances.front()->set_offset(Vec3d(0.0, 0.0, 0.0));
    ModelObject *upper = add_cube(multipart, 3.0);
    upper->instances.front()->set_offset(Vec3d(8.0, 0.0, 5.0));
    REQUIRE(multipart.looks_like_multipart_object());
    multipart.convert_multipart_object(3);
    REQUIRE(multipart.objects.size() == 1);
    REQUIRE(multipart.objects.front()->volumes.size() == 2);
    CHECK(multipart.objects.front()->instances.empty());
    require_size(multipart.objects.front()->raw_mesh_bounding_box(),
                 Vec3d(11.0, 4.0, 8.0), 1e-4);
    CHECK(multipart.objects.front()->parts_count() == 2);

    multipart.duplicate_objects_grid(2, 2, 6.0);
    REQUIRE(multipart.objects.front()->instances.size() == 4);
    CHECK(multipart.objects.front()->instances[0]->get_offset().isZero());
    require_vector(multipart.objects.front()->instances[1]->get_offset(),
                   Vec3d(0.0, 6.0, 0.0));
    require_vector(multipart.objects.front()->instances[2]->get_offset(),
                   Vec3d(6.0, 0.0, 0.0));
}

TEST_CASE("Current model removes empty objects and adjusts all instances to bed",
          "[Model][Cleanup][Bed][Current]")
{
    Model model;
    ModelObject *empty = model.add_object();
    empty->add_volume(TriangleMesh());
    empty->add_instance();
    ModelObject *solid = add_cube(model, 5.0);
    solid->instances.front()->set_offset(Vec3d(0.0, 0.0, -3.0));

    CHECK(model.removed_objects_with_zero_volume() == 1);
    REQUIRE(model.objects.size() == 1);
    CHECK(model.objects.front() == solid);
    CHECK(model.bounding_box().min.z() == Approx(-3.0).margin(1e-5));
    model.adjust_min_z();
    CHECK(model.bounding_box().min.z() == Approx(0.0).margin(1e-5));
    CHECK(solid->get_min_z() == Approx(0.0).margin(1e-5));
}

TEST_CASE("Current model standard 3MF round trip restores public state",
          "[Model][Serialization][Current]")
{
    CurrentPath output;
    Model source;
    ModelObject *object = add_cube(source, 9.0);
    object->name = "round trip";
    object->instances.front()->set_offset(Vec3d(12.0, -7.0, 3.0));
    object->volumes.front()->set_material_id("pla");
    source.set_assembly_tree_json_str("{\"tree\":true}");

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    ConfigSubstitutionContext substitutions(
        ForwardCompatibilitySubstitutionRule::Disable);
    REQUIRE(Slic3r::store_3mf(output.value.string().c_str(), &source, &config,
                              false, nullptr, true));
    REQUIRE(boost::filesystem::is_regular_file(output.value));

    Model restored;
    REQUIRE(Slic3r::load_3mf(output.value.string().c_str(), config,
                             substitutions, &restored, false));
    REQUIRE(restored.objects.size() == 1);
    ModelObject *restored_object = restored.objects.front();
    REQUIRE(restored_object->volumes.size() == 1);
    REQUIRE(restored_object->instances.size() == 1);
    CHECK(restored_object->name == "round trip");
    require_size(restored_object->bounding_box(),
                 Vec3d(9.0, 9.0, 9.0), 1e-4);
    require_vector(restored_object->instances.front()->get_offset(),
                   Vec3d(12.0, -7.0, 3.0));
    CHECK(restored_object->volumes.front()->mesh().its.indices.size() == 12);
}
