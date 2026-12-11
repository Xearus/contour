#include <catch2/catch.hpp>

#include "libslic3r/Algorithm/LineSegmentation/LineSegmentation.hpp"
#include "libslic3r/Orient.hpp"
#include "libslic3r/TriangleMesh.hpp"

using namespace Slic3r;

namespace {

ExPolygon rectangle(double x1, double y1, double x2, double y2)
{
    return ExPolygon(Points{
        Point::new_scale(x1, y1), Point::new_scale(x2, y1),
        Point::new_scale(x2, y2), Point::new_scale(x1, y2)
    });
}

double path_length(const Polyline &line)
{
    return line.length();
}

} // namespace

TEST_CASE("Current line segmentation splits polylines by clip membership",
          "[LineSegmentation][Current]")
{
    Polyline subject(Points{
        Point::new_scale(-5., 5.), Point::new_scale(15., 5.)
    });
    const std::vector<ExPolygons> clips{
        {rectangle(0., 0., 10., 10.)}
    };
    const auto segments =
        Algorithm::LineSegmentation::polyline_segmentation(subject, clips, 0);
    REQUIRE(segments.size() == 3);
    CHECK(segments[0].clip_idx == 0);
    CHECK(segments[1].clip_idx == 1);
    CHECK(segments[2].clip_idx == 0);
    CHECK(segments[0].polyline.front().x() == Point::new_scale(-5., 5.).x());
    CHECK(segments[2].polyline.back().x() == Point::new_scale(15., 5.).x());
    const double total = path_length(segments[0].polyline) +
        path_length(segments[1].polyline) +
        path_length(segments[2].polyline);
    CHECK(total == Approx(path_length(subject)));
}

TEST_CASE("Current segmentation preserves default state and polygon closure",
          "[LineSegmentation][Current]")
{
    Polyline outside(Points{
        Point::new_scale(-4., 1.), Point::new_scale(-3., 2.)
    });
    const std::vector<ExPolygons> clips{
        {rectangle(0., 0., 10., 10.)}
    };
    const auto unchanged =
        Algorithm::LineSegmentation::polyline_segmentation(outside, clips, 7);
    REQUIRE(unchanged.size() == 1);
    CHECK(unchanged.front().clip_idx == 7);
    CHECK(unchanged.front().polyline.points == outside.points);

    Polygon loop = rectangle(2., 2., 8., 8.).contour;
    const auto polygon_segments =
        Algorithm::LineSegmentation::polygon_segmentation(loop, clips, 3);
    REQUIRE(polygon_segments.size() == 1);
    CHECK(polygon_segments.front().clip_idx != 3);
}

TEST_CASE("Current extrusion segmentation interpolates junction widths",
          "[LineSegmentation][Extrusion][Current]")
{
    Arachne::ExtrusionLine line(0, false, false);
    line.emplace_back(Point::new_scale(-2., 5.), scale_(0.4), 0);
    line.emplace_back(Point::new_scale(12., 5.), scale_(0.8), 0);
    const std::vector<ExPolygons> clips{
        {rectangle(0., 0., 10., 10.)}
    };
    const auto segments =
        Algorithm::LineSegmentation::extrusion_segmentation(line, clips, 0);
    REQUIRE(segments.size() == 3);
    REQUIRE(segments[1].extrusion.size() == 2);
    CHECK(segments[0].extrusion.front().p.x() ==
          line.front().p.x());
    CHECK(segments[2].extrusion.back().p.x() ==
          line.back().p.x());
    CHECK(segments[1].extrusion.front().w ==
          Approx(scale_(0.457142857)).margin(2));
    CHECK(segments[1].extrusion.back().w ==
          Approx(scale_(0.742857143)).margin(2));
}

TEST_CASE("Current orientation produces finite matrices and callbacks",
          "[Orientation][Current]")
{
    orientation::OrientMesh item;
    item.mesh = make_cube(12., 7., 20.);
    item.has_cooling_fan = true;
    unsigned progress = 0;
    bool applied = false;
    item.setter = [&applied](const orientation::OrientMesh &) { applied = true; };
    orientation::OrientParams params;
    params.parallel = false;
    params.progressind = [&progress](unsigned, const std::string &) {
        ++progress;
    };
    orientation::OrientMeshs items{item};
    orientation::orient(items, {}, params);
    REQUIRE(items.size() == 1);
    CHECK(items.front().orientation.allFinite());
    CHECK(items.front().rotation_matrix.allFinite());
    CHECK(items.front().euler_angles.allFinite());
    CHECK(items.front().angle >= 0.);
    items.front().apply();
    CHECK(applied);
    CHECK(progress > 0);
}

TEST_CASE("Current model and cooling orientation preserve geometry",
          "[Orientation][Current]")
{
    TriangleMesh mesh = make_cube(10., 5., 20.);
    const double volume = mesh.volume();
    orientation::orient_for_cooling(mesh, FanDirection::fdRight);
    CHECK(mesh.volume() == Approx(volume).margin(1e-4));
    CHECK(mesh.bounding_box().size().allFinite());

    Model model;
    ModelObject *object = model.add_object();
    object->add_volume(make_cube(10., 20., 5.));
    object->add_instance();
    object->instances.front()->set_offset(Vec3d(3., 4., 0.));
    orientation::orient(object->instances.front());
    CHECK(object->instances.front()->get_matrix().matrix().allFinite());
}
