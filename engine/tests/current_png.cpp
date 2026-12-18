#include <catch2/catch.hpp>

#include <boost/filesystem.hpp>

#include <fstream>
#include <string>
#include <vector>

#include "libslic3r/PNGReadWrite.hpp"

using namespace Slic3r;

namespace {

struct TemporaryPng
{
    boost::filesystem::path path{
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-png-%%%%-%%%%.png")};
    ~TemporaryPng() { boost::filesystem::remove(path); }
};

std::vector<std::uint8_t> read_file(
    const boost::filesystem::path &path)
{
    std::ifstream input(path.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("Current PNG writers round trip color and grayscale pixels",
          "[PNG][Write][Current]")
{
    const std::vector<std::uint8_t> rgb{
        255, 0, 0, 0, 255, 0, 0, 0, 255,
        10, 20, 30, 40, 50, 60, 70, 80, 90};
    TemporaryPng color_file;
    REQUIRE(png::write_rgb_to_file(
        color_file.path.string(), 3, 2, rgb));

    const std::vector<std::uint8_t> encoded = read_file(color_file.path);
    const png::ReadBuf color_buffer{
        encoded.data(), encoded.size()};
    REQUIRE(png::is_png(color_buffer));
    png::ImageColorscale color;
    REQUIRE(png::decode_colored_png(color_buffer, color));
    CHECK(color.rows == 2);
    CHECK(color.cols == 3);
    CHECK(color.bytes_per_pixel == 3);
    CHECK(color.buf ==
          (std::vector<std::uint8_t>{
              10, 20, 30, 40, 50, 60, 70, 80, 90,
              255, 0, 0, 0, 255, 0, 0, 0, 255}));

    png::ReadBufStream stream(color_buffer);
    std::uint8_t signature[8]{};
    CHECK(stream.read(signature, sizeof(signature)) ==
          sizeof(signature));
    CHECK(stream.is_ok());
    CHECK_FALSE(stream.read(signature, encoded.size()));

    const std::vector<std::uint8_t> gray{
        0, 64, 128, 192, 255, 32};
    TemporaryPng gray_file;
    REQUIRE(png::write_gray_to_file(
        gray_file.path.string(), 2, 3, gray));
    const std::vector<std::uint8_t> gray_encoded =
        read_file(gray_file.path);
    const png::ReadBuf gray_buffer{
        gray_encoded.data(), gray_encoded.size()};
    png::ImageGreyscale gray_image;
    REQUIRE(png::decode_png(gray_buffer, gray_image));
    CHECK(gray_image.rows == 3);
    CHECK(gray_image.cols == 2);
    CHECK(gray_image.buf == gray);
}

TEST_CASE("Current PNG overloads scale and reject invalid destinations",
          "[PNG][Write][Scaled][Current]")
{
    const std::vector<std::uint8_t> rgb{255, 0, 0, 0, 0, 255};
    TemporaryPng scaled_color;
    REQUIRE(png::write_rgb_to_file_scaled(
        scaled_color.path.string(), 2, 1, rgb, 2));
    const std::vector<std::uint8_t> color_bytes =
        read_file(scaled_color.path);
    png::ImageColorscale color;
    REQUIRE(png::decode_colored_png(
        png::ReadBuf{color_bytes.data(), color_bytes.size()}, color));
    CHECK(color.rows == 2);
    CHECK(color.cols == 4);

    const std::vector<std::uint8_t> gray{0, 255};
    TemporaryPng scaled_gray;
    REQUIRE(png::write_gray_to_file_scaled(
        scaled_gray.path.string(), 2, 1, gray, 3));
    const std::vector<std::uint8_t> gray_bytes =
        read_file(scaled_gray.path);
    png::ImageGreyscale gray_image;
    REQUIRE(png::decode_png(
        png::ReadBuf{gray_bytes.data(), gray_bytes.size()}, gray_image));
    CHECK(gray_image.rows == 3);
    CHECK(gray_image.cols == 6);

    const std::vector<std::uint8_t> rgba{
        255, 0, 0, 255, 0, 255, 0, 128};
    TemporaryPng rgba_file;
    REQUIRE(png::write_gl_rgba_to_file(
        rgba_file.path.string().c_str(), 2, 1, rgba.data()));

    const boost::filesystem::path missing_directory =
        boost::filesystem::temp_directory_path() /
        boost::filesystem::unique_path("contour-missing-%%%%") /
        "image.png";
    CHECK_FALSE(png::write_rgb_to_file(
        missing_directory.string(), 1, 1,
        std::vector<std::uint8_t>{1, 2, 3}));
}

TEST_CASE("Current PNG validation rejects signatures and unsupported payloads",
          "[PNG][Decode][Current]")
{
    const std::vector<std::uint8_t> short_data{137, 80, 78};
    const png::ReadBuf short_buffer{
        short_data.data(), short_data.size()};
    CHECK_FALSE(png::is_png(short_buffer));
    png::ImageGreyscale gray;
    CHECK_FALSE(png::decode_png(short_buffer, gray));
    png::ImageColorscale color;
    CHECK_FALSE(png::decode_colored_png(short_buffer, color));
}
