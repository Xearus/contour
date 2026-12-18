#include "FillConformal.hpp"
#include "FillRadialZigZag.hpp"
#include "FillRectilinear.hpp"

#include "../ClipperUtils.hpp"
#include "../ExPolygon.hpp"
#include "../Surface.hpp"

namespace Slic3r {
namespace FillConformal {

static double hub_line_width_mm(const Fill &fill, const FillParams &params)
{
    const double width = params.flow.width();
    if (width > 1e-6)
        return width;
    if (fill.spacing > 1e-6)
        return fill.spacing;
    return 0.4;
}

static Polylines fill_hub_rectilinear(
    const Fill &source, const Surface *surface,
    const FillParams &params, const ExPolygon &hub)
{
    FillRectilinear rect;
    rect.layer_id        = source.layer_id;
    rect.lock_region_id  = source.lock_region_id;
    rect.z               = source.z;
    rect.spacing         = source.spacing;
    rect.overlap         = source.overlap;
    rect.angle           = source.angle;
    rect.link_max_length = source.link_max_length;
    rect.loop_clipping   = source.loop_clipping;
    rect.bounding_box    = source.bounding_box;

    Surface hub_surface = *surface;
    hub_surface.expolygon = hub;
    FillParams hub_params = params;
    hub_params.conformal = false;
    hub_params.pattern = ipRectilinear;
    hub_params.anchor_length = 0.f;
    hub_params.anchor_length_max = 0.f;

    Polylines raw = rect.fill_surface(&hub_surface, hub_params);
    Polylines out;
    out.reserve(raw.size());
    for (const Polyline &polyline : raw) {
        if (polyline.size() < 2)
            continue;
        if (polyline.size() == 2) {
            out.push_back(polyline);
            continue;
        }
        for (size_t i = 1; i < polyline.points.size(); ++i) {
            Polyline segment;
            segment.points = {
                polyline.points[i - 1], polyline.points[i]
            };
            if (segment.length() > scale_(0.05))
                out.emplace_back(std::move(segment));
        }
    }
    return out;
}

bool fill_surface(const Fill &fill, const Surface *surface,
                  const FillParams &params, Polylines &out)
{
    if (surface == nullptr || params.density < 0.0001f)
        return false;

    const float inset = float(
        scale_(fill.overlap - 0.5 * fill.spacing));
    ExPolygons regions = offset_ex(surface->expolygon, inset);
    if (regions.empty())
        regions.push_back(surface->expolygon);

    bool any_ok = false;
    for (const ExPolygon &region : regions) {
        Polylines radial;
        if (FillRadialZigZag::fill_region(
                region, fill, params, radial) &&
            !radial.empty()) {
            append(out, std::move(radial));
            any_ok = true;
        }

        Point pole;
        ExPolygon disk;
        if (FillRadialZigZag::make_hub_disk(
                region, fill, params, pole, disk)) {
            const double gap = hub_line_width_mm(fill, params);
            const ExPolygons slim = offset_ex(
                disk, -float(scale_(gap)));
            if (slim.empty())
                continue;

            const ExPolygons hub = intersection_ex(region, slim);
            for (const ExPolygon &part : hub) {
                Polylines rectilinear =
                    fill_hub_rectilinear(fill, surface, params, part);
                if (rectilinear.empty())
                    continue;
                append(out, std::move(rectilinear));
                any_ok = true;
            }
        }
    }

    if (!any_ok || out.empty()) {
        out.clear();
        return false;
    }
    return true;
}

} // namespace FillConformal
} // namespace Slic3r
