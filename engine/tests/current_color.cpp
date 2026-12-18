#include <catch2/catch.hpp>

#include "libslic3r/Color.hpp"
#include "libslic3r/ColorDecomposeRecipe.hpp"

using namespace Slic3r;

namespace {

void require_color(const ColorRGBA &color, float r, float g, float b, float a,
                   float margin = 1e-5f)
{
    REQUIRE(color.r() == Approx(r).margin(margin));
    REQUIRE(color.g() == Approx(g).margin(margin));
    REQUIRE(color.b() == Approx(b).margin(margin));
    REQUIRE(color.a() == Approx(a).margin(margin));
}

} // namespace

TEST_CASE("Current color strings and values round trip with clamping",
          "[Color][Current]")
{
    ColorRGBA color;
    REQUIRE(decode_color("#12ABFF80", color));
    require_color(color, 18.f / 255.f, 171.f / 255.f, 1.f, 128.f / 255.f);
    CHECK(can_decode_color("#12ABFF80"));
    CHECK_FALSE(can_decode_color("12ABFF80"));

    ColorRGB rgb(-1.f, 0.5f, 2.f);
    CHECK(rgb == ColorRGB(0.f, 0.5f, 1.f));
    CHECK(encode_color(rgb) == "#007FFF");
    CHECK(encode_color(to_rgba(rgb, 0.2f)) == "#007FFF");
    std::vector<ColorRGB> decoded;
    REQUIRE(decode_colors({"#000000", "#FFFFFF"}, decoded));
    REQUIRE(decoded.size() == 2);
    CHECK(decoded.front() == ColorRGB::BLACK());
    CHECK(decoded.back() == ColorRGB::WHITE());
}

TEST_CASE("Current RGBA and 3MF color conversion preserve channels",
          "[Color][RGBA][Current]")
{
    const RGBA rgba = convert_color_string_to_rgba("#336699CC");
    REQUIRE(rgba[0] == Approx(0x33 / 255.f));
    REQUIRE(rgba[1] == Approx(0x66 / 255.f));
    REQUIRE(rgba[2] == Approx(0x99 / 255.f));
    REQUIRE(rgba[3] == Approx(0xCC / 255.f));
    CHECK(convert_color_string_to_rgba("336699") == RGBA{0x33 / 255.f, 0x66 / 255.f, 0x99 / 255.f, 1.f});
    CHECK(convert_color_string_to_rgba("") == UNDEFINE_COLOR);
    CHECK(convert_color_string_to_rgba("#12") == UNDEFINE_COLOR);
    CHECK(color_is_equal(rgba, rgba));
    CHECK_FALSE(color_is_equal(rgba, RGBA{rgba[0] + 0.01f, rgba[1], rgba[2], rgba[3]}));
}

TEST_CASE("Current color operators and gamma corrections remain bounded",
          "[Color][Operators][Current]")
{
    const ColorRGB red(1.f, 0.f, 0.f);
    const ColorRGB blue(0.f, 0.f, 1.f);
    CHECK((red + blue) == ColorRGB::MAGENTA());
    CHECK((0.5f * red) == ColorRGB(0.5f, 0.f, 0.f));
    CHECK(lerp(red, blue, 0.5f) == ColorRGB(0.5f, 0.f, 0.5f));
    CHECK(complementary(red) == ColorRGB::CYAN());
    CHECK(saturate(ColorRGB(0.5f, 0.4f, 0.4f), 0.f) ==
          ColorRGB(0.5f, 0.5f, 0.5f));

    ColorRGBA gamma(0.25f, 0.5f, 0.75f, 0.8f);
    gamma.gamma_correct();
    require_color(gamma, std::pow(0.25f, 1.f / 2.2f),
                  std::pow(0.5f, 1.f / 2.2f),
                  std::pow(0.75f, 1.f / 2.2f),
                  std::pow(0.8f, 1.f / 2.2f));
    CHECK(ColorRGBA::gamma_correct(0.25f) ==
          Approx(std::pow(0.25f, 1.f / 2.2f)));
}

TEST_CASE("Current picking colors encode and decode 24 bit identifiers",
          "[Color][Picking][Current]")
{
    for (const unsigned int id : {0u, 1u, 0x123456u, 0xFFFFFFu}) {
        const unsigned char r = id & 0xff;
        const unsigned char g = (id >> 8) & 0xff;
        const unsigned char b = (id >> 16) & 0xff;
        CHECK(picking_encode(r, g, b) == id);
        const ColorRGBA decoded = picking_decode(id);
        CHECK(decoded.r_uchar() == r);
        CHECK(decoded.g_uchar() == g);
        CHECK(decoded.b_uchar() == b);
        CHECK(decoded.a_uchar() == picking_checksum_alpha_channel(r, g, b));
    }
}

TEST_CASE("Current recipe utilities normalize colors materials and invalid inputs",
          "[Color][Recipe][Current]")
{
    ColorDecomposeRgb rgb;
    REQUIRE(color_decompose_hex_to_rgb("#0aB1ff", rgb));
    CHECK(color_decompose_rgb_to_hex(rgb) == "#0AB1FF");
    CHECK_FALSE(color_decompose_hex_to_rgb("#xyzxyz", rgb));
    CHECK(color_decompose_material_family_matches("PLA Basic", "PLA"));
    CHECK(color_decompose_material_family_matches("PETG Basic", "PETG Palette"));
    CHECK_FALSE(color_decompose_material_family_matches("PLA Basic", "PETG"));
    CHECK_FALSE(color_decompose_material_family_matches("", "PLA"));

    CHECK_FALSE(recommend_from_physical_filaments(
        {0, 0, 0}, {}, "PLA").valid);
    const ColorDecomposeRecipeResult fallback = lookup_standard_recipe(
        {0, 0, 0}, ColorDecomposeRecipeMode::CMYW, "not-a-material");
    CHECK(fallback.valid);
    CHECK_FALSE(fallback.components.empty());
    CHECK(lookup_measured_blend_color({"invalid"}, {50}).empty());
}

TEST_CASE("Current recipe recommendation selects exact physical filament colors",
          "[Color][Recipe][Current]")
{
    const std::vector<ColorDecomposePhysicalFilament> filaments{
        {"#FF0000", "red", "PLA Basic", false, 1},
        {"#00FF00", "green", "PLA Basic", false, 2},
        {"#0000FF", "blue", "PETG Basic", false, 3}
    };
    const ColorDecomposeRecipeResult red =
        recommend_from_physical_filaments({255, 0, 0}, filaments, "PLA");
    REQUIRE(red.valid);
    REQUIRE(red.components.size() == 1);
    CHECK(red.components.front().filament_index == 1);
    CHECK(red.components.front().ratio == 100);
    CHECK(red.matched_color_hex == "#FF0000");
}
