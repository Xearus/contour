#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

#include <fstream>
#include <string>

#include "libslic3r/Format/ResourcePathUtils.hpp"

using namespace Slic3r;

namespace {

struct TemporaryResourceTree
{
    boost::filesystem::path root{
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-resources-%%%%-%%%%")};

    TemporaryResourceTree()
    {
        boost::filesystem::create_directories(root / "Textures");
    }

    ~TemporaryResourceTree()
    {
        boost::filesystem::remove_all(root);
    }

    void write(const boost::filesystem::path &relative)
    {
        boost::filesystem::create_directories((root / relative).parent_path());
        std::ofstream output((root / relative).string());
        output << relative.string();
    }
};

} // namespace

TEST_CASE("Current resource paths normalize URIs and percent-encoded bytes",
          "[ResourcePath][URI][Current]")
{
    CHECK(resource_path::ascii_lower_copy("FiLe.PNG") == "file.png");
    CHECK(resource_path::hex_digit_value('0') == 0);
    CHECK(resource_path::hex_digit_value('f') == 15);
    CHECK(resource_path::hex_digit_value('X') == -1);
    CHECK(resource_path::percent_decode_copy("a%20b%2F%C3%A9") ==
          std::string("a b/\xc3\xa9"));
    CHECK(resource_path::percent_decode_copy("%zz%2") == "%zz%2");

    CHECK(resource_path::strip_file_uri_prefix_copy(
              "file:///tmp/Texture.png") == "/tmp/Texture.png");
    CHECK(resource_path::strip_file_uri_prefix_copy(
              "FILE://localhost/tmp/Texture.png") == "/tmp/Texture.png");
    CHECK(resource_path::strip_file_uri_prefix_copy(
              "file:///C:/Textures/a.png") == "C:/Textures/a.png");
    CHECK(resource_path::strip_file_uri_prefix_copy(
              "file://server/share/a.png") == "//server/share/a.png");
    CHECK(resource_path::strip_file_uri_prefix_copy(
              "textures/a.png") == "textures/a.png");

    CHECK(resource_path::file_uri_has_remote_authority(
        "file://server/share/a.png"));
    CHECK_FALSE(resource_path::file_uri_has_remote_authority(
        "file://localhost/tmp/a.png"));
    CHECK_FALSE(resource_path::file_uri_has_remote_authority(
        "file:///tmp/a.png"));
    CHECK_FALSE(resource_path::file_uri_has_remote_authority("https://x"));

    CHECK(resource_path::looks_like_windows_absolute_path(
        boost::filesystem::path("C:\\Textures\\a.png")));
    CHECK_FALSE(resource_path::looks_like_windows_absolute_path(
        boost::filesystem::path("textures/a.png")));
    CHECK(resource_path::filename_from_portable_path(
              boost::filesystem::path("textures\\a.png")) == "a.png");
}

TEST_CASE("Current resource paths resolve case and basename fallbacks",
          "[ResourcePath][Filesystem][Current]")
{
    TemporaryResourceTree tree;
    tree.write("Textures/Color.PNG");
    tree.write("Other/Mask.png");
    tree.write("Mask.png");

    CHECK(resource_path::resolve_existing_path_case_insensitive(
              tree.root / "textures" / "color.png") ==
          tree.root / "Textures" / "Color.PNG");
    CHECK(resource_path::resolve_existing_relative_path_case_insensitive(
              tree.root, "other/mask.PNG") ==
          tree.root / "Other" / "Mask.png");
    CHECK(resource_path::resolve_existing_path_case_insensitive(
              tree.root / "missing.png").empty());
    CHECK(resource_path::find_child_case_insensitive(
              tree.root / "missing", "anything", "test").empty());

    CHECK(resource_path::resolve_external_resource_path(
              tree.root, "textures/Color%2EPNG") ==
          tree.root / "Textures" / "Color.PNG");
    CHECK(resource_path::resolve_external_resource_path(
              tree.root, "elsewhere/Mask.png") ==
          tree.root / "Mask.png");
    CHECK(resource_path::resolve_external_resource_path(
              tree.root, "elsewhere/Mask.png", "test", false).empty());
    CHECK(resource_path::resolve_external_resource_path(
              tree.root, "file://server/share/Color.PNG").empty());
    CHECK(resource_path::resolve_external_resource_path(
              tree.root, "").empty());
}
