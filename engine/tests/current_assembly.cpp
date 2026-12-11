#include <catch2/catch.hpp>

#include "libslic3r/Format/AssemblyStepsJson.hpp"
#include "libslic3r/Format/AssemblyTreeJson.hpp"
#include "libslic3r/Model.hpp"
#include "nlohmann/json.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace Slic3r;
using nlohmann::json;

namespace {

void require_vec(const Vec3d &actual, const Vec3d &expected,
                 double margin = 1e-6)
{
    REQUIRE(actual.x() == Approx(expected.x()).margin(margin));
    REQUIRE(actual.y() == Approx(expected.y()).margin(margin));
    REQUIRE(actual.z() == Approx(expected.z()).margin(margin));
}

Geometry::Transformation translated(const Vec3d &offset)
{
    Geometry::Transformation transformation;
    transformation.set_offset(offset);
    return transformation;
}

ModelObject *add_part(Model &model, const std::string &object_name,
                      const std::string &volume_name,
                      const std::string &part_guid)
{
    ModelObject *object = model.add_object();
    object->name = object_name;
    ModelVolume *volume = object->add_volume(make_cube(8.0, 6.0, 4.0));
    volume->name = volume_name;
    volume->set_part_guid(part_guid);
    object->add_instance();
    return object;
}

std::shared_ptr<AssembleSub> make_step(int id, int kind,
                                       std::initializer_list<int> children)
{
    auto step = std::make_shared<AssembleSub>();
    step->id = id;
    step->step = id;
    step->name = "step-" + std::to_string(id);
    step->is_final_assembly = kind;
    for (int object_idx : children) {
        auto single = std::make_shared<AssembleSingleInfo>();
        single->name = "object-" + std::to_string(object_idx);
        single->object_idx = object_idx;
        step->children.push_back(std::move(single));
    }
    return step;
}

} // namespace

TEST_CASE("AssemblyStepJson round trips nested public data semantically",
          "[Assembly][Steps][Current]")
{
    auto step = std::make_shared<AssembleSub>();
    step->id = 12;
    step->step = 3;
    step->name = "Install cover";
    step->is_final_assembly = AssemblyStepKind::FinalAssembly;
    step->inherited_from_step_id = 7;
    step->inherited_object_ids = {901, 902};
    step->assembly_tree_checked =
        std::unordered_map<std::string, bool>{{"o0-v0", true}, {"o1-v0", false}};

    auto single = std::make_shared<AssembleSingleInfo>();
    single->name = "Cover";
    single->object_idx = 1;
    single->object_id = 902;
    KeyFrame frame;
    frame.id = 2;
    frame.name = "attach";
    frame.is_camera_define = true;
    frame.camera_user_defined = true;
    frame.camera_target = Vec3d(1.0, 2.0, 3.0);
    frame.camera_zoom = 2.5;
    frame.camera_margin_factor = 1.75;
    frame.labels_show_type = LabelsShowType::OnlyModelVolume;
    frame.object_transformations[1] = translated(Vec3d(4.0, 5.0, 6.0));
    frame.volume_transformations[{1, 0}] = translated(Vec3d(7.0, 8.0, 9.0));
    frame.volume_names[{1, 0}] = "cover-volume";
    frame.volume_guids[{1, 0}] = "cover-guid";
    PartNumberLabel label;
    label.object_idx = 1;
    label.volume_idx = 0;
    label.part_name = "cover-volume";
    label.part_guid = "cover-guid";
    label.arrow_start_offset = Vec2d(1.0, 2.0);
    label.arrow_end_offset = Vec2d(3.0, 4.0);
    label.visible = false;
    label.in_explosion_state = true;
    frame.assembly_note.part_number_labels.push_back(label);
    frame.assembly_note.show_part_labels = false;
    single->keyframes.push_back(frame);
    step->children.push_back(single);

    AssemblyStepJson source;
    AssemblyStepJson::PdfExportParams pdf;
    pdf.title = "Deterministic assembly";
    source.set_pdf_export_params(pdf);
    source.set_assembly_part_number_label_font_size(13.25f);
    source.set_camera_ref_viewport(1280, 720);
    source.set_items({step});

    const std::string encoded = source.to_json_string();
    const json document = json::parse(encoded);
    REQUIRE(document.at("version").get<double>() == Approx(1.2));
    CHECK(document.at("pdf_export").at("title") ==
          "Deterministic assembly");
    CHECK(document.at("camera_ref_viewport_w") == 1280);
    REQUIRE(document.at("items").size() == 1);
    const json &step_json = document.at("items").at(0);
    CHECK(step_json.at("is_final_assembly") ==
          AssemblyStepKind::FinalAssembly);
    CHECK(step_json.at("inherited_from_step_id") == 7);
    CHECK(step_json.at("inherited_object_ids") ==
          json::array({901, 902}));
    REQUIRE(step_json.at("children").size() == 1);
    CHECK(step_json.at("children").at(0).at("object_id") == 902);
    const json &frame_json =
        step_json.at("children").at(0).at("keyframes").at(0);
    CHECK(frame_json.at("volume_transformations").at(0).at("uuid") ==
          "cover-guid");
    CHECK(frame_json.at("assembly_note")
              .at("part_number_labels")
              .at(0)
              .at("visible") == false);

    AssemblyStepJson restored;
    REQUIRE(restored.load_from_string(encoded));
    CHECK(restored.get_pdf_export_params().title ==
          "Deterministic assembly");
    CHECK(restored.get_assembly_part_number_label_font_size() ==
          Approx(13.25f));
    CHECK(restored.get_camera_ref_viewport_w() == 1280);
    REQUIRE(restored.get_items().size() == 1);
    const auto *restored_step =
        dynamic_cast<const AssembleSub *>(restored.get_items().front().get());
    REQUIRE(restored_step != nullptr);
    CHECK(restored_step->inherited_object_ids ==
          std::vector<size_t>{901, 902});
    REQUIRE(restored_step->children.size() == 1);
    const auto *restored_single = dynamic_cast<const AssembleSingleInfo *>(
        restored_step->children.front().get());
    REQUIRE(restored_single != nullptr);
    REQUIRE(restored_single->keyframes.size() == 1);
    const KeyFrame &restored_frame = restored_single->keyframes.front();
    CHECK(restored_frame.labels_show_type ==
          LabelsShowType::OnlyModelVolume);
    require_vec(restored_frame.camera_target, Vec3d(1.0, 2.0, 3.0));
    require_vec(restored_frame.volume_transformations.at({1, 0}).get_offset(),
                Vec3d(7.0, 8.0, 9.0));
    CHECK(restored_frame.volume_guids.at({1, 0}) == "cover-guid");
    REQUIRE(restored_frame.assembly_note.part_number_labels.size() == 1);
    CHECK_FALSE(restored_frame.assembly_note.part_number_labels.front().visible);
    CHECK(restored_frame.assembly_note.part_number_labels.front()
              .in_explosion_state);
}

TEST_CASE("Assembly steps public parsers distinguish invalid and empty inputs",
          "[Assembly][Steps][Invalid][Current]")
{
    AssemblyStepJson parsed;
    CHECK_FALSE(parsed.load_from_string(""));
    CHECK_FALSE(parsed.load_from_string("{not-json"));
    REQUIRE(parsed.load_from_string("{}"));
    CHECK(parsed.get_items().empty());
    REQUIRE(parsed.load_from_string(
        R"({"items":[null,{"type":"unknown"},{"type":"single","name":"loose"}]})"));
    REQUIRE(parsed.get_items().size() == 1);
    CHECK(parsed.get_items().front()->get_type() == "single");

    const std::string malformed = R"({"items":[)";
    CHECK_FALSE(assembly_steps_json_last_step_is_final_assembly(malformed));
    CHECK(assembly_steps_json_mark_last_step_final_assembly(malformed) ==
          malformed);
    CHECK(assembly_steps_json_with_qualified_assembly(malformed, true) ==
          malformed);
    CHECK(assembly_steps_json_with_version(malformed, 9.0) == malformed);
    CHECK(assembly_steps_json_file_meta("").version == 0.0);

    AssemblyStepJson multi;
    auto first = make_step(1, AssemblyStepKind::FinalAssembly, {0});
    auto second = make_step(2, AssemblyStepKind::Normal, {1});
    auto preview = make_step(3, AssemblyStepKind::OverallPreview, {0, 1});
    multi.set_items({first, second, preview});
    const std::string multi_json = multi.to_json_string();
    CHECK_FALSE(assembly_steps_json_last_step_is_final_assembly(multi_json));
    const std::string marked =
        assembly_steps_json_mark_last_step_final_assembly(multi_json);
    CHECK(assembly_steps_json_last_step_is_final_assembly(marked));
    const json marked_doc = json::parse(marked);
    CHECK(marked_doc.at("items").at(0).at("is_final_assembly") ==
          AssemblyStepKind::FinalAssembly);
    CHECK(marked_doc.at("items").at(1).at("is_final_assembly") ==
          AssemblyStepKind::FinalAssembly);
    CHECK(marked_doc.at("items").at(2).at("is_final_assembly") ==
          AssemblyStepKind::OverallPreview);

    const AssemblyStepsFileMeta meta =
        assembly_steps_json_file_meta(
            R"({"version":1.2,"qualified_assembly":"true"})");
    CHECK(meta.version == Approx(1.2));
    CHECK(meta.has_qualified);
    CHECK(meta.qualified);
    CHECK(assembly_steps_version_needs_recompute(1.1));
    CHECK_FALSE(assembly_steps_version_needs_recompute(1.2));
    const json qualified =
        json::parse(qualified_assembly_result_json(true, false));
    CHECK(qualified.at("qualified_assembly") == "true");
    CHECK(qualified.at("need_rewrite_3mf") == "false");
    const json upgraded =
        json::parse(assembly_steps_json_with_version(multi_json, 1.3));
    CHECK(upgraded.at("version").get<double>() == Approx(1.3));
}

TEST_CASE("AssemblyStepsTreeData resolves multiple model objects and round trips",
          "[Assembly][StepsTree][Current]")
{
    Model model;
    ModelObject *left = add_part(model, "Left", "left-shell", "left-guid");
    ModelObject *right = add_part(model, "Right", "right-pin", "right-guid");

    AssemblyStepsTreeData source;
    source.camera_ref_viewport_w = 900;
    source.camera_ref_viewport_h = 500;
    source.nodes.resize(4);
    AssemblyStepsTreeNode &folder = source.nodes[0];
    folder.type = AssemblyStepsTreeNode::Type::Folder;
    folder.id = 4;
    folder.step = 1;
    folder.name = "Join";
    folder.is_final_assembly = AssemblyStepKind::FinalAssembly;
    folder.children = {1, 2};
    source.roots = {0, 3};
    for (int oi = 0; oi < 2; ++oi) {
        AssemblyStepsTreeNode &node = source.nodes[static_cast<size_t>(oi + 1)];
        ModelObject *object = oi == 0 ? left : right;
        node.type = AssemblyStepsTreeNode::Type::Object;
        node.name = object->name;
        node.object_idx = oi;
        node.object_id = object->id().id;
        node.kf_data.node_idx = oi + 1;
        node.kf_data.object_idx = oi;
        KeyFrameEntry entry;
        entry.data.id = 1;
        entry.data.name = "start";
        entry.data.volume_transformations[{oi, 0}] =
            translated(Vec3d(oi + 1.0, 2.0, 3.0));
        entry.data.volume_names[{oi, 0}] =
            object->volumes.front()->name;
        entry.data.volume_guids[{oi, 0}] =
            object->volumes.front()->part_guid();
        node.kf_data.entries.push_back(entry);
    }
    AssemblyStepsTreeNode &preview = source.nodes[3];
    preview.type = AssemblyStepsTreeNode::Type::Folder;
    preview.id = 5;
    preview.name = "Preview";
    preview.is_final_assembly = AssemblyStepKind::OverallPreview;

    const std::string encoded = source.to_json_string();
    const json document = json::parse(encoded);
    REQUIRE(document.at("items").size() == 1);
    CHECK(document.at("items").at(0).at("children").size() == 2);
    CHECK(document.at("camera_ref_viewport_w") == 900);

    AssemblyStepsTreeData restored;
    float font_size = 0.0f;
    std::string error;
    REQUIRE(AssemblyStepsTreeData::from_json_string(
        encoded, restored, model, &error, &font_size));
    REQUIRE(restored.nodes.size() == 3);
    REQUIRE(restored.roots.size() == 1);
    CHECK(restored.camera_ref_viewport_w == 900);
    CHECK(restored.camera_ref_viewport_h == 500);
    const AssemblyStepsTreeNode &folder_out =
        restored.nodes[restored.roots.front()];
    CHECK(folder_out.name == "Join");
    CHECK(folder_out.id == 4);
    CHECK(folder_out.children.size() == 2);
    const AssemblyStepsTreeNode &left_node =
        restored.nodes[folder_out.children[0]];
    const AssemblyStepsTreeNode &right_node =
        restored.nodes[folder_out.children[1]];
    CHECK(left_node.name == "Left");
    CHECK(left_node.object_idx == 0);
    CHECK(left_node.object_id == left->id().id);
    CHECK(right_node.name == "Right");
    CHECK(right_node.object_idx == 1);
    CHECK(right_node.object_id == right->id().id);
    CHECK(left_node.kf_data.entries.front()
              .data.volume_guids.at({0, 0}) == "left-guid");
    CHECK(right_node.kf_data.entries.front()
              .data.volume_guids.at({1, 0}) == "right-guid");
    CHECK(restored.has_loaded_recorded_baseline);
    CHECK(restored.loaded_recorded_volumes ==
          std::set<std::string>{"left-guid", "right-guid"});

    CHECK_FALSE(AssemblyStepsTreeData::from_json_string(
        "", restored, model, &error));
    CHECK(error == "empty JSON string");
    CHECK_FALSE(AssemblyStepsTreeData::from_json_string(
        "{bad", restored, model, &error));
    REQUIRE(AssemblyStepsTreeData::from_json_string(
        R"({"items":[]})", restored, model, &error));
    CHECK(restored.empty());
}

TEST_CASE("AssemblyTreeData serializes multiple nodes and tolerates document gaps",
          "[Assembly][Tree][Current]")
{
    AssemblyTreeData source;
    source.nodes.resize(3);
    source.nodes[0] =
        AssemblyTreeNodeData{10, -1, -1, -1, true, "root", "Assembly", {11, 12}};
    source.nodes[1] =
        AssemblyTreeNodeData{11, 10, 0, 0, true, "part-a", "Part A", {}};
    source.nodes[2] =
        AssemblyTreeNodeData{12, 10, 1, 0, false, "part-b", "Part B", {}};
    source.roots = {0};
    source.checked_node_indices = {11};

    const std::string encoded = source.to_json_string();
    const json document = json::parse(encoded);
    CHECK(document.at("version") == 1);
    CHECK(document.at("roots") == json::array({0}));
    CHECK(document.at("checked_node_indices") == json::array({11}));
    CHECK(document.at("nodes").at(2).at("selectable") == false);
    CHECK(document.at("nodes").at(2).at("uid") == "part-b");

    AssemblyTreeData restored;
    std::string error;
    REQUIRE(AssemblyTreeData::from_json_string(encoded, restored, &error));
    REQUIRE(restored.nodes.size() == 3);
    CHECK(restored.roots == std::vector<int>{0});
    CHECK(restored.checked_node_indices == std::vector<int>{11});
    CHECK(restored.nodes[2].label == "Part B");
    CHECK_FALSE(restored.nodes[2].selectable);

    CHECK_FALSE(AssemblyTreeData::from_json_string("", restored, &error));
    CHECK_FALSE(AssemblyTreeData::from_json_string("[1]", restored, &error));
    REQUIRE(AssemblyTreeData::from_json_string("{}", restored, &error));
    CHECK(restored.empty());
    REQUIRE(AssemblyTreeData::from_json_string(
        R"({"nodes":[{"id":8},{"id":9}]})", restored, &error));
    CHECK(restored.nodes.size() == 2);
    CHECK(restored.checked_node_indices == std::vector<int>{8, 9});
}

TEST_CASE("Assembly model JSON rebinds multiple volumes to source parts",
          "[Assembly][Model][Current]")
{
    Model mesh_source;
    ModelObject *source_left =
        add_part(mesh_source, "source-left", "source-left-volume",
                 "guid-left");
    ModelObject *source_right =
        add_part(mesh_source, "source-right", "source-right-volume",
                 "guid-right");

    Model assembly;
    ModelObject *joined = assembly.add_object();
    joined->name = "joined";
    ModelVolume *left_volume =
        joined->add_volume(*source_left->volumes.front());
    left_volume->name = "left-mounted";
    left_volume->set_assembly_src_guid("guid-left");
    left_volume->set_assemble_offset(Vec3d(10.0, 0.0, 0.0));
    ModelVolume *right_volume =
        joined->add_volume(*source_right->volumes.front());
    right_volume->name = "right-mounted";
    right_volume->set_assembly_src_guid("guid-right");
    right_volume->set_assemble_offset(Vec3d(-3.0, 4.0, 5.0));
    ModelInstance *joined_instance = joined->add_instance();
    joined_instance->set_assemble_offset(Vec3d(1.0, 2.0, 3.0));
    joined_instance->set_offset_to_assembly(Vec3d(6.0, 7.0, 8.0));

    ModelObject *loose = assembly.add_object();
    loose->name = "loose";
    ModelVolume *loose_volume =
        loose->add_volume(*source_right->volumes.front());
    loose_volume->name = "loose-volume";
    loose_volume->set_assembly_src_guid("guid-right");
    loose->add_instance();
    loose->add_instance();

    const std::string encoded = assembly_model_to_json_string(assembly);
    const json document = json::parse(encoded);
    REQUIRE(document.at("nodes").size() == 2);
    REQUIRE(document.at("nodes").at(0).at("nodes").size() == 2);
    CHECK(document.at("nodes").at(0).at("nodes").at(0).at("volume") ==
          "guid-left");
    CHECK(document.at("nodes").at(0).at("offset_to_assembly") ==
          json::array({6.0, 7.0, 8.0}));
    CHECK(document.at("nodes").at(1).at("instances").size() == 2);

    Model restored;
    std::string error;
    REQUIRE(assembly_model_from_json_string(
        encoded, restored, mesh_source, &error));
    REQUIRE(restored.objects.size() == 2);
    ModelObject *restored_joined = restored.objects[0];
    CHECK(restored_joined->name == "joined");
    REQUIRE(restored_joined->volumes.size() == 2);
    CHECK(restored_joined->volumes[0]->name == "left-mounted");
    CHECK(restored_joined->volumes[0]->assembly_src_guid() == "guid-left");
    CHECK(restored_joined->volumes[0]->mesh().its.indices ==
          source_left->volumes.front()->mesh().its.indices);
    require_vec(restored_joined->volumes[0]
                    ->get_assemble_transformation()
                    .get_offset(),
                Vec3d(10.0, 0.0, 0.0));
    require_vec(restored_joined->volumes[1]
                    ->get_assemble_transformation()
                    .get_offset(),
                Vec3d(-3.0, 4.0, 5.0));
    REQUIRE(restored_joined->instances.size() == 1);
    require_vec(restored_joined->instances.front()->get_assemble_offset(),
                Vec3d(1.0, 2.0, 3.0));
    require_vec(restored_joined->instances.front()->get_offset_to_assembly(),
                Vec3d(6.0, 7.0, 8.0));
    CHECK(restored.objects[1]->instances.size() == 2);

    CHECK_FALSE(assembly_model_from_json_string(
        "", restored, mesh_source, &error));
    CHECK_FALSE(assembly_model_from_json_string(
        "{broken", restored, mesh_source, &error));
    CHECK_FALSE(assembly_model_from_json_string(
        R"({"version":1})", restored, mesh_source, &error));
    REQUIRE(assembly_model_from_json_string(
        R"({"version":1,"nodes":[]})", restored, mesh_source, &error));
    CHECK(restored.objects.empty());

    const std::string absent_guid =
        R"({"version":1,"nodes":[{"name":"partial","nodes":[{"name":"gone","volume":"missing"}]}]})";
    REQUIRE(assembly_model_from_json_string(
        absent_guid, restored, mesh_source, &error));
    REQUIRE(restored.objects.size() == 1);
    CHECK(restored.objects.front()->volumes.empty());
    REQUIRE(restored.objects.front()->instances.size() == 1);
}

TEST_CASE("Assembly step coverage follows public model parts and inherited steps",
          "[Assembly][Coverage][Current]")
{
    Model model;
    ModelObject *left = add_part(model, "Left", "left", "left-guid");
    ModelObject *right = add_part(model, "Right", "right", "right-guid");
    auto first = make_step(1, AssemblyStepKind::Normal, {0});
    auto last = make_step(2, AssemblyStepKind::Normal, {1});
    last->inherited_from_step_id = 1;
    AssemblyStepJson document;
    document.set_items({first, last});
    const std::string encoded = document.to_json_string();

    CHECK(assembly_steps_json_last_step_covers_model(encoded, model));
    CHECK(assembly_steps_json_last_step_covers_model(
        encoded, model, assembly_model_to_json_string(model)));
    CHECK_FALSE(assembly_steps_json_last_step_covers_model(
        "", model));
    Model empty;
    CHECK_FALSE(assembly_steps_json_last_step_covers_model(encoded, empty));

    auto unrelated = make_step(2, AssemblyStepKind::Normal, {0});
    AssemblyStepJson incomplete;
    incomplete.set_items({unrelated});
    CHECK_FALSE(assembly_steps_json_last_step_covers_model(
        incomplete.to_json_string(), model));
    CHECK(left->volumes.front()->part_guid() == "left-guid");
    CHECK(right->volumes.front()->part_guid() == "right-guid");
}
