#include <catch2/catch.hpp>

#include <libslic3r/Emboss.hpp>
#include <libslic3r/EmbossShape.hpp>
#include <libslic3r/TextConfiguration.hpp>

#include <boost/filesystem/path.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Slic3r;
using namespace Slic3r::Emboss;

namespace {

std::string test_font_path()
{
    const auto source = boost::filesystem::path(__FILE__);
    return (source.parent_path().parent_path().parent_path() /
            "resources/fonts/SourceHanSansJP-Normal.otf")
        .string();
}

std::unique_ptr<FontFile> load_test_font()
{
    return create_font_file(test_font_path().c_str());
}

ExPolygon square(double x, double y, double side)
{
    return ExPolygon(Points{
        Point::new_scale(x, y),
        Point::new_scale(x + side, y),
        Point::new_scale(x + side, y + side),
        Point::new_scale(x, y + side)
    });
}

} // namespace

TEST_CASE("Emboss line metadata handles empty lines and newlines",
          "[Emboss][Current]")
{
    ExPolygonsWithIds shapes;
    for (const unsigned id : std::vector<unsigned>{'A', '\n', '\n', 'B', '\n'})
        shapes.push_back({id, {}, true});

    CHECK(get_count_lines(shapes) == 4);
    CHECK(get_line_ranges(shapes) ==
          LineRanges{{0, 1}, {2, 2}, {3, 4}, {5, 5}});
    CHECK(get_line_ranges({}) == LineRanges{{0, 0}});
    CHECK(get_count_lines(L"one\n\ntwo") == 3);
    CHECK(get_count_lines(std::string("one\ntwo")) == 2);
}

TEST_CASE("Emboss loads repository font and produces glyph polygons",
          "[Emboss][Font][Current]")
{
    std::unique_ptr<FontFile> font_file = load_test_font();
    REQUIRE(font_file != nullptr);
    REQUIRE_FALSE(font_file->infos.empty());
    REQUIRE(font_file->data != nullptr);
    REQUIRE_FALSE(font_file->data->empty());

    const std::optional<Glyph> a = letter2glyph(*font_file, 0, 'A', 0.2f);
    const std::optional<Glyph> o = letter2glyph(*font_file, 0, 'O', 0.2f);
    REQUIRE(a.has_value());
    REQUIRE(o.has_value());
    CHECK_FALSE(a->shape.empty());
    CHECK(a->advance_width > 0);
    CHECK_FALSE(o->shape.empty());
    CHECK(o->shape.front().holes.size() == 1);
    CHECK_FALSE(letter2glyph(*font_file, 999, 'A', 0.2f).has_value());

    FontFileWithCache font(std::move(font_file));
    FontProp          prop(10.f);
    const double      scale = get_text_shape_scale(prop, *font.font_file);
    CHECK(scale > 0.);

    EmbossShape shape;
    text2vshapes(shape, font, L"A\nO", prop, scale);
    REQUIRE(shape.shapes_with_ids.size() == 3);
    CHECK(shape.shapes_with_ids[0].id == unsigned('A'));
    CHECK(shape.shapes_with_ids[1].id == ENTER_UNICODE);
    CHECK(shape.shapes_with_ids[1].expoly.empty());
    CHECK(shape.shapes_with_ids[2].id == unsigned('O'));
    REQUIRE_FALSE(shape.shapes_with_ids[2].expoly.empty());
    CHECK(shape.shapes_with_ids[2].expoly.front().holes.size() == 1);
    CHECK(shape.text_cursors.size() == 3);
    CHECK(shape.text_absolute_cursors.size() == 3);
    CHECK(shape.text_align_offsets.size() == 3);
    CHECK(shape.line_height > 0.f);
    CHECK(shape.first_line_offset_y > 0.f);
}

TEST_CASE("Emboss font metrics and text spacing scale predictably",
          "[Emboss][Scaling][Current]")
{
    FontFileWithCache font(load_test_font());
    REQUIRE(font.has_value());

    FontProp small(5.f);
    FontProp large(10.f);
    const double small_scale = get_text_shape_scale(small, *font.font_file);
    const double large_scale = get_text_shape_scale(large, *font.font_file);
    CHECK(large_scale == Approx(2. * small_scale));
    CHECK(get_line_height(*font.font_file, large) ==
          get_line_height(*font.font_file, small));
    CHECK(get_align_y_offset_in_mm(FontProp::VerticalAlign::center, 1,
                                   *font.font_file, large) ==
          Approx(2. * get_align_y_offset_in_mm(
                          FontProp::VerticalAlign::center, 1,
                          *font.font_file, small)));

    FontProp spaced(10.f);
    spaced.char_gap = 250;
    FontFileWithCache spaced_font(load_test_font());
    REQUIRE(spaced_font.has_value());
    EmbossShape normal_shape;
    EmbossShape spaced_shape;
    text2vshapes(normal_shape, font, L"AB", FontProp(10.f), large_scale);
    text2vshapes(spaced_shape, spaced_font, L"AB", spaced, large_scale);
    REQUIRE(normal_shape.text_cursors.size() == 2);
    REQUIRE(spaced_shape.text_cursors.size() == 2);
    CHECK(spaced_shape.text_cursors[1] >
          normal_shape.text_cursors[1]);
}

TEST_CASE("Emboss rejects invalid font data without entering the glyph APIs",
          "[Emboss][Invalid][Current]")
{
    auto invalid = std::make_unique<std::vector<unsigned char>>(256, 0);
    CHECK(create_font_file(std::move(invalid)) == nullptr);

    FontFileWithCache empty_font;
    CHECK_FALSE(empty_font.has_value());
    CHECK(empty_font.font_file == nullptr);
    CHECK(empty_font.cache == nullptr);
}

TEST_CASE("Emboss heals nonzero and even-odd polygon contours with holes",
          "[Emboss][Polygons][Holes][Current]")
{
    Polygon outer(Points{
        Point::new_scale(0., 0.), Point::new_scale(10., 0.),
        Point::new_scale(10., 10.), Point::new_scale(0., 10.)
    });
    Polygon hole(Points{
        Point::new_scale(2., 2.), Point::new_scale(2., 8.),
        Point::new_scale(8., 8.), Point::new_scale(8., 2.)
    });

    const HealedExPolygons healed =
        heal_polygons({outer, hole}, false, 10);
    CHECK(healed.is_healed);
    REQUIRE(healed.expolygons.size() == 1);
    CHECK(healed.expolygons.front().holes.size() == 1);
    CHECK(healed.expolygons.front().area() ==
          Approx(square(0., 0., 10.).area() -
                 square(2., 2., 6.).area()).margin(2.));

    const HealedExPolygons invalid = heal_polygons({}, true, 10);
    CHECK(invalid.expolygons.empty());
    CHECK_FALSE(invalid.is_healed);
}

TEST_CASE("Emboss transformations orient and offset geometry",
          "[Emboss][Transform][Current]")
{
    Transform3d transform = Transform3d::Identity();
    transform.translate(Vec3d(1., 2., 3.));
    apply_transformation(std::optional<float>(float(M_PI_2)),
                         std::optional<float>(2.f), transform);
    CHECK((transform * Vec3d::Zero()).isApprox(Vec3d(1., 2., 5.)));
    CHECK(std::abs(transform.linear().determinant() - 1.) < 1e-12);
    CHECK((transform.linear() * Vec3d::UnitZ()).isApprox(Vec3d::UnitZ()));

    const Vec3d normal = Vec3d::UnitX();
    const Vec3d position(10., -2., 4.);
    const Transform3d surface =
        create_transformation_onto_surface(position, normal);
    CHECK((surface.translation() - position).norm() < 1e-12);
    CHECK((surface.linear() * Vec3d::UnitZ()).isApprox(normal, 1e-10));
    CHECK(std::abs(suggest_up(Vec3d::UnitZ()).norm() - 1.) < 1e-12);
    CHECK_FALSE(calc_up(Transform3d::Identity()).has_value());
}

TEST_CASE("Emboss projections extrude polygons including holes",
          "[Emboss][Projection][Current]")
{
    const ExPolygon with_hole(
        Points{
            Point::new_scale(0., 0.), Point::new_scale(8., 0.),
            Point::new_scale(8., 8.), Point::new_scale(0., 8.)
        },
        {Polygon(Points{
            Point::new_scale(2., 2.), Point::new_scale(2., 6.),
            Point::new_scale(6., 6.), Point::new_scale(6., 2.)
        })});

    const ProjectZ projection(3.);
    const auto pair = projection.create_front_back(Point(2, 5));
    CHECK(pair.first == Vec3d(2., 5., 0.));
    CHECK(pair.second == Vec3d(2., 5., 3.));
    CHECK(projection.project(Vec3d(7., 8., 9.)) == Vec3d(7., 8., 3.));
    const auto xy = projection.unproject(Vec3d(4., 6., 1.));
    REQUIRE(xy.has_value());
    CHECK(*xy == Vec2d(4., 6.));

    const indexed_triangle_set mesh =
        polygons2model({with_hole}, projection);
    CHECK(mesh.vertices.size() == 16);
    CHECK(mesh.indices.size() == 32);
    for (size_t i = 0; i < 8; ++i) {
        CHECK(mesh.vertices[i].z() == Approx(0.f));
        CHECK(mesh.vertices[i + 8].z() == Approx(3.f));
    }

    ProjectScale scaled(std::make_unique<ProjectZ>(3.), 2.);
    const auto scaled_pair = scaled.create_front_back(Point(2, 5));
    CHECK(scaled_pair.first == Vec3d(4., 10., 0.));
    CHECK(scaled_pair.second == Vec3d(4., 10., 6.));
    double depth = 0.;
    const auto scaled_xy = scaled.unproject(Vec3d(4., 10., 6.), &depth);
    REQUIRE(scaled_xy.has_value());
    CHECK(*scaled_xy == Vec2d(2., 5.));
    CHECK(depth == Approx(0.));

    Transform3d tr = Transform3d::Identity();
    tr.translate(Vec3d(10., -3., 7.));
    ProjectTransform transformed(std::make_unique<ProjectZ>(3.), tr);
    const auto transformed_pair =
        transformed.create_front_back(Point(2, 5));
    CHECK(transformed_pair.first == Vec3d(12., 2., 7.));
    CHECK(transformed_pair.second == Vec3d(12., 2., 10.));
    CHECK(*transformed.unproject(transformed_pair.second, &depth) ==
          Vec2d(2., 5.));
    CHECK(depth == Approx(0.));
}

TEST_CASE("Emboss orthographic projection exposes direction and inverse",
          "[Emboss][Projection][Current]")
{
    Transform3d matrix = Transform3d::Identity();
    matrix.translate(Vec3d(3., 4., 5.));
    const Vec3d direction(0., 0., -2.);
    OrthoProject projection(matrix, direction);

    const auto pair = projection.create_front_back(Point(2, 6));
    CHECK(pair.first == Vec3d(5., 10., 5.));
    CHECK(pair.second == Vec3d(5., 10., 3.));
    CHECK(projection.project(pair.first) == pair.second);

    double depth = 0.;
    const auto xy = projection.unproject(pair.second, &depth);
    REQUIRE(xy.has_value());
    CHECK(*xy == Vec2d(2., 6.));
    CHECK(depth == Approx(-2.));
}
