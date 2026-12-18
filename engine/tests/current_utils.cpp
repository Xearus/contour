#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

#include <chrono>
#include <fstream>
#include <string>
#include <vector>

#include "libslic3r/Utils.hpp"

using namespace Slic3r;

namespace {

struct TemporaryUtilityTree
{
    boost::filesystem::path root{
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-utils-%%%%-%%%%")};
    std::string old_var = var_dir();
    std::string old_data = data_dir();
    std::string old_local = localization_dir();
    std::string old_shapes = sys_shapes_dir();
    std::string old_temporary = temporary_dir();

    TemporaryUtilityTree()
    {
        boost::filesystem::create_directories(root);
    }

    ~TemporaryUtilityTree()
    {
        set_var_dir(old_var);
        set_data_dir(old_data);
        set_local_dir(old_local);
        set_sys_shapes_dir(old_shapes);
        set_temporary_dir(old_temporary);
        boost::filesystem::remove_all(root);
    }

    boost::filesystem::path write(
        const std::string &relative, const std::string &value)
    {
        const boost::filesystem::path path = root / relative;
        boost::filesystem::create_directories(path.parent_path());
        std::ofstream output(path.string(), std::ios::binary);
        output << value;
        return path;
    }
};

std::string load_file(const boost::filesystem::path &path)
{
    std::ifstream input(path.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("Current utility paths and copy operations preserve file content",
          "[Utils][Filesystem][Current]")
{
    TemporaryUtilityTree tree;
    set_var_dir((tree.root / "var").string());
    set_data_dir(tree.root.string());
    set_local_dir((tree.root / "locale").string());
    set_sys_shapes_dir((tree.root / "system-shapes").string());
    set_temporary_dir((tree.root / "tmp").string());

    CHECK(var_dir() == (tree.root / "var").string());
    CHECK(localization_dir() == (tree.root / "locale").string());
    CHECK(sys_shapes_dir() == (tree.root / "system-shapes").string());
    CHECK(temporary_dir() == (tree.root / "tmp").string());
    CHECK(custom_shapes_dir() == (tree.root / "shapes").string());
    REQUIRE(makedir((tree.root / "var").string()));
    REQUIRE(makedir((tree.root / "var").string()));

    const boost::filesystem::path source = tree.write("var/model.txt", "abc");
    CHECK(var("model.txt") == source.string());
    CHECK(var(source.string()) == source.string());

    const boost::filesystem::path renamed = tree.root / "renamed.txt";
    CHECK_FALSE(rename_file(source.string(), renamed.string()));
    CHECK(load_file(renamed) == "abc");

    const boost::filesystem::path copied = tree.root / "copied.txt";
    std::string error;
    CHECK(copy_file(renamed.string(), copied.string(), error) == SUCCESS);
    CHECK(check_copy(renamed.string(), copied.string()) == SUCCESS);
    CHECK(load_file(copied) == "abc");
    CHECK(copy_file(renamed.string(), copied.string(), error, true) ==
          SUCCESS);
    CHECK(copy_file_inner(renamed.string(), copied.string(), error) ==
          SUCCESS);
    CHECK(check_copy((tree.root / "missing").string(),
                     copied.string()) == FAIL_CHECK_ORIGIN_NOT_OPENED);

    tree.write("different.txt", "xyz");
    CHECK(check_copy(renamed.string(),
                     (tree.root / "different.txt").string()) ==
          FAIL_FILES_DIFFERENT);

    CHECK(debug_out_path("sub/output-%d.svg", 7) ==
          (tree.root / "SVG/sub/output-7.svg").string());
}

TEST_CASE("Current utility classifiers and strings handle real file kinds",
          "[Utils][String][FileType][Current]")
{
    TemporaryUtilityTree tree;
    set_data_dir(tree.root.string());
    const boost::filesystem::path plain = tree.write("plain.txt", "x");
    tree.write(".hidden", "x");
    tree.write("settings.ini", "x");
    tree.write("index.idx", "x");
    tree.write("part.GCODE", "x");
    tree.write("photo.JPEG", "x");
    tree.write("gallery-cover.png", "x");
    tree.write("project.JSON", "x");
    tree.write("Gallery", "x");

    CHECK(is_plain_file(boost::filesystem::directory_entry(plain)));
    CHECK(is_plain_file(
        boost::filesystem::directory_entry(tree.root / ".hidden")));
    CHECK(is_ini_file(boost::filesystem::directory_entry(
        tree.root / "settings.ini")));
    CHECK(is_idx_file(boost::filesystem::directory_entry(
        tree.root / "index.idx")));
    CHECK(is_gcode_file("part.GCODE"));
    CHECK(is_img_file("photo.SVG"));
    CHECK(is_img_file("photo.PNG"));
    CHECK(is_gallery_file("gallery-cover.png", ".png"));
    CHECK(is_json_file("project.JSON"));
    CHECK_FALSE(is_json_file("part.GCODE"));
    CHECK(is_shapes_dir((tree.root / "shapes").string()));

    CHECK(encode_path("caf\xc3\xa9") == "caf\xc3\xa9");
    CHECK(decode_path("caf\xc3\xa9") == "caf\xc3\xa9");
    CHECK(normalize_utf8_nfc("plain") == "plain");
    CHECK(normalize_utf8_nfd("e\xcc\x81") == "e\xcc\x81");
    CHECK(split_string("a;;c;", ';') ==
          (std::vector<std::string>{"a", "", "c"}));
    CHECK(string_printf("%s-%d", "value", 7) == "value-7");
    CHECK(xml_escape("<&>\"'", false) ==
          "&lt;&amp;&gt;&quot;&apos;");
    CHECK(xml_escape_double_quotes_attribute_value("\"<&") ==
          "&quot;&lt;&amp;");
    CHECK(xml_unescape("&lt;&amp;&gt;&quot;&apos;") ==
          "<&>&quot;&apos;");
}

TEST_CASE("Current utility time arithmetic and metadata are finite",
          "[Utils][Time][Metadata][Current]")
{
    CHECK(next_highest_power_of_2(std::uint16_t(17)) == 32);
    CHECK(next_highest_power_of_2(std::uint32_t(1)) == 1);
    CHECK(next_highest_power_of_2(std::uint64_t(0)) == 1);
    CHECK(prev_idx_modulo<std::size_t>(0, 4) == 3);
    CHECK(next_idx_modulo<std::size_t>(3, 4) == 0);
    CHECK(short_time("12m 34s") == "12m34s");
    CHECK_FALSE(get_time_hms(3661.f).empty());
    CHECK_FALSE(get_time_dhm(90061.f).empty());
    CHECK_FALSE(get_bbl_time_dhms(90061.f).empty());
    CHECK_FALSE(get_timezone_utc_hm(3600).empty());
    CHECK(get_local_utc_offset_seconds(std::time_t(0)) >= -24 * 3600);
    CHECK(get_current_pid() > 0);
    CHECK(total_physical_memory() > 0);
    CHECK(get_peak_rss_mb() >= 0.);
    CHECK_FALSE(format_memsize_MB(1024).empty());
}

TEST_CASE("Current utility files expose md5 and checked string IO",
          "[Utils][File][MD5][Current]")
{
    TemporaryUtilityTree tree;
    const boost::filesystem::path path = tree.root / "payload.txt";
    save_string_file(path, "hello");
    std::string loaded;
    load_string_file(path, loaded);
    CHECK(loaded == "hello");

    std::string md5;
    std::string filename = path.string();
    CHECK(bbl_calc_md5(filename, md5));
    CHECK(md5 == "5D41402ABC4B2A76B9719D911017C592");

    filename = (tree.root / "missing").string();
    CHECK_THROWS(bbl_calc_md5(filename, md5));
}
