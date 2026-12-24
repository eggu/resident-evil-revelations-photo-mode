#include "../src/lens.h"
#include "../src/tile_math.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

struct Ndc { float x, y, w; };
Ndc project(const float *m, float x, float y, float z) {
    const float v[4] = {x, y, z, 1};
    float c[4] = {};
    for (unsigned j = 0; j < 4; ++j)
        for (unsigned i = 0; i < 4; ++i) c[j] += v[i] * m[i * 4 + j];
    return {c[0] / c[3], c[1] / c[3], c[3]};
}

void perspective(float *m, bool rightHanded) {
    const float zn = 10, zf = 50000, xs = .72f, ys = 1.73f;
    const float q = rightHanded ? zf / (zn - zf) : zf / (zf - zn);
    const float values[16] = {xs, 0, 0, 0, 0, ys, 0, 0, 0, 0, q, rightHanded ? -1.f : 1.f, 0, 0, (rightHanded ? 1 : -1) * zn * q, 0};
    std::copy(values, values + 16, m);
}

bool near(float a, float b, float tolerance = 1e-4f) { return std::fabs(a - b) <= tolerance; }

int main() {
    using namespace photo;
    for (const bool rh : {false, true}) {
        const float sign = rh ? -1.f : 1.f; // view-space forward
        float base[16], shifted[16], focused[16];
        perspective(base, rh);
        std::copy(base, base + 16, shifted);
        check(aperture_projection(shifted, 3, -2, 0), rh ? "RH: eye shift accepted" : "LH: eye shift accepted");
        const auto a = project(shifted, 40, 25, sign * 900), b = project(base, 40 - 3, 25 + 2, sign * 900);
        check(near(a.x, b.x) && near(a.y, b.y) && near(a.w, 900),
              rh ? "RH: infinite focus equals moving the eye along the view right and up axes"
                 : "LH: infinite focus equals moving the eye along the view right and up axes");
        std::copy(base, base + 16, focused);
        aperture_projection(focused, 3, -2, 400);
        const auto onPlane = project(focused, 15, -30, sign * 400), original = project(base, 15, -30, sign * 400);
        const auto behind = project(focused, 15, -30, sign * 2000), behindBase = project(base, 15, -30, sign * 2000);
        check(near(onPlane.x, original.x) && near(onPlane.y, original.y) &&
              (std::fabs(behind.x - behindBase.x) > 1e-3f),
              rh ? "RH: the focus plane stays fixed while farther points move"
                 : "LH: the focus plane stays fixed while farther points move");
        float tiled[16];
        std::copy(focused, focused + 16, tiled);
        check(tile_projection(tiled, 3440, 1440, 2, 1, 0, 1), "a lens-shifted projection is still accepted for tiling");
    }
    float invalid[16]{};
    check(!aperture_projection(invalid, 1, 1, 100), "non-perspective matrices are rejected");

    float sumX = 0, sumY = 0, maximum = 0;
    for (unsigned i = 0; i < 32; ++i) {
        const auto s = lens_sample(i, 32, 6);
        sumX += s.x;
        sumY += s.y;
        maximum = std::max(maximum, std::hypot(s.x, s.y));
        if (std::fabs(s.jitterX) > .5f || std::fabs(s.jitterY) > .5f) check(false, "jitter stays within half a pixel");
    }
    check(maximum <= 6 && std::fabs(sumX / 32) < .6f && std::fabs(sumY / 32) < .6f,
          "lens samples cover the disk around the centre");
    {
        // Bokeh shapes (Lightroom Lens Blur: circle, bubble, blades, ring) plus an anamorphic squeeze.
        const auto radiusOf = [](const LensSample &s) { return std::sqrt(s.x * s.x + s.y * s.y); };
        BokehSettings blades{int(Bokeh::Blades), 5, 0, 0, 1}, bubble{int(Bokeh::Bubble)};
        bool insidePolygon = true, corner = false;
        float circleMean = 0, bubbleMean = 0;
        for (unsigned i = 0; i < 64; ++i) {
            const auto p = lens_sample(i, 64, 1, blades);
            const float angle = std::atan2(p.y, p.x);
            insidePolygon &= radiusOf(p) <= blade_radius(angle, blades) + 1e-4f;
            corner |= radiusOf(p) > .9f;
            circleMean += radiusOf(lens_sample(i, 64, 1));
            bubbleMean += radiusOf(lens_sample(i, 64, 1, bubble));
        }
        check(insidePolygon && corner && blade_radius(0, blades) == 1 && std::fabs(blade_radius(3.14159265f / 5, blades) - std::cos(3.14159265f / 5)) < 1e-4f,
              "five blades keep every lens sample inside the pentagon, out to its corners");
        BokehSettings round = blades;
        round.roundness = 1;
        check(std::fabs(blade_radius(.3f, round) - 1) < 1e-6f, "fully rounded blades are a circle");
        check(bubbleMean > circleMean, "the bubble gathers at the rim");
        BokehSettings oval{int(Bokeh::Circle), 5, 0, 0, 2};
        float maxX = 0, maxY = 0;
        for (unsigned i = 0; i < 64; ++i) {
            const auto p = lens_sample(i, 64, 1, oval);
            maxX = std::max(maxX, std::fabs(p.x));
            maxY = std::max(maxY, std::fabs(p.y));
        }
        check(maxY > maxX * 1.8f, "an anamorphic squeeze stretches the bokeh vertically");
        check(bokeh_samples(40, BokehSettings{}) == 40 && bokeh_samples(40, blades) == 60 && bokeh_samples(1000, blades) == maxLensSamples,
              "shaped bokeh takes half again as many lens samples for clean edges");
        // More shapes: smooth (bright centre), onion rings, star, heart; anamorphic axis angle; colour fringe; swirl.
        BokehSettings smooth{int(Bokeh::Smooth)}, star{int(Bokeh::Star), 6, 0, 0, 1}, heart{int(Bokeh::Heart)}, onion{int(Bokeh::Onion)};
        float smoothMean = 0, onionNearRing = 0, onionOff = 0;
        bool starInside = true, starTip = false, heartInside = true;
        for (unsigned i = 0; i < 96; ++i) {
            smoothMean += radiusOf(lens_sample(i, 96, 1, smooth)) / 96;
            const float o = radiusOf(lens_sample(i, 96, 1, onion)) * 4;
            (std::fabs(o - std::round(o)) < .25f ? onionNearRing : onionOff) += 1;
            const auto p = lens_sample(i, 96, 1, star);
            const float a = std::atan2(p.y, p.x);
            starInside &= radiusOf(p) <= star_radius(a, star) + 1e-4f;
            starTip |= radiusOf(p) > .85f;
            const auto h = lens_sample(i, 96, 1, heart);
            heartInside &= radiusOf(h) <= heart_radius(std::atan2(h.y, h.x)) + .03f; // one table bin of slack
        }
        check(smoothMean < circleMean / 64 * .97f, "smooth bokeh gathers its samples toward the centre");
        check(onionNearRing > onionOff * 1.5f, "onion-ring bokeh crowds its samples onto concentric rings");
        BokehSettings swirl = star, cat;
        swirl.swirl = .5f;
        cat.shape = int(Bokeh::CatEye);
        check(!sample_weighted(star) && !sample_weighted({}) && sample_weighted(swirl) && sample_weighted(cat), "only position-dependent weights need to know the frame");
        check(sample_run_complete(84, 83) && sample_run_complete(84, 82) && sample_run_complete(84, 84) && !sample_run_complete(84, 80) &&
              !sample_run_complete(84, 0) && !sample_run_complete(84, 90), "a run of samples needs one game frame per picture");
        BokehSettings deep = star;
        deep.roundness = 1;
        check(star_radius(0, deep) == 1 && star_radius(3.14159265f / 6, deep) < star_radius(3.14159265f / 6, star), "more star depth is a deeper star, never a circle");
        check(starInside && starTip && star_radius(0, star) == 1 && star_radius(3.14159265f / 6, star) < .5f,
              "a six-point star keeps its samples inside the points and reaches the tips");
        check(heartInside && heart_radius(-3.14159265f / 2) > heart_radius(3.14159265f / 2) * 1.5f && heart_radius(1.0f) > heart_radius(3.14159265f / 2),
              "the heart has a notch at the top and its tip at the bottom");
        BokehSettings tilted{int(Bokeh::Circle), 5, 0, 0, 2, 90};
        float tx = 0, ty = 0;
        for (unsigned i = 0; i < 64; ++i) {
            const auto p = lens_sample(i, 64, 1, tilted);
            tx = std::max(tx, std::fabs(p.x));
            ty = std::max(ty, std::fabs(p.y));
        }
        check(tx > ty * 1.8f, "the anamorphic angle turns the stretch (90 degrees: horizontal)");
        const auto none = fringe_weights(1, 0), green = fringe_weights(1, 1), magenta = fringe_weights(1, -1), inner = fringe_weights(.5f, 1);
        check(none.r == 1 && none.g == 1 && none.b == 1 && green.g == 1 && green.r < .1f && green.b < .1f &&
              magenta.g < .1f && magenta.r == 1 && inner.r == 1 && inner.b == 1,
              "the colour fringe drops red and blue (green edges) or green (magenta edges) at the lens rim only");
        {
            const float s = highlight_strength(1), white = highlight_expand(1, s), mid = highlight_expand(.2f, s);
            const float average = (white + 3 * .2f * mid) / 4, back = average * highlight_compress(average, s);
            check(near(.6f * highlight_expand(.6f, s) * highlight_compress(.6f * highlight_expand(.6f, s), s), .6f, 1e-5f) &&
                      near(white, 20, 1e-3f) && back > (1 + 3 * .2f) / 4 + .1f,
                  "the highlight boost leaves a steady pixel as it was and lets a blurred highlight outweigh its dark surroundings");
        }
        // Mirror of the accumulation shader's swirl and cat eye acceptance at a point of the frame (edge 0 centre .. 1 corner).
        const auto accepted = [](const LensSample &s, float edge, float angle, float swirl, bool catEye) {
            const float t = swirl * edge, nx = std::cos(angle), ny = std::sin(angle);
            float squash = 1 - .88f * t;
            if (catEye) squash = std::min(squash / (1 - .65f * edge), 1.f);
            const float radial = (s.ux * nx + s.uy * ny) / squash, tangent = (s.ux * ny - s.uy * nx) / (1 + (swirl_reach(swirl) - 1) * t);
            const auto inside = [](float x, float y) { return std::clamp((1.04f - x * x - y * y) / .08f, 0.f, 1.f); };
            const float eye = radial - 1.3f * edge;
            return (swirl > 0 ? inside(radial, tangent) : 1) * (catEye ? inside(eye, tangent) : 1);
        };
        for (const float amount : {0.f, .25f, .5f, .75f, 1.f}) {
            BokehSettings b;
            b.shape = int(Bokeh::CatEye), b.swirl = amount;
            const unsigned count = bokeh_samples(40, b);
            float least = 1e9f;
            for (const float edge : {0.f, .2f, .4f, .6f, .8f, .9f, 1.f})
                for (float angle = 0; angle < 6.28f; angle += .2f) {
                    float sum = 0;
                    for (unsigned i = 0; i < count; ++i) sum += accepted(lens_sample(i, count, 1, b), edge, angle, amount, true);
                    least = std::min(least, sum);
                }
            // The fringe's channels are divided by the weight they keep, so some must be left everywhere.
            float channel = 1e9f;
            for (const float edge : {0.f, .3f, .6f, .8f, 1.f})
                for (float angle = 0; angle < 6.28f; angle += .2f) {
                    float sum = 0;
                    const float t = amount * edge, squash = std::min((1 - .88f * t) / (1 - .65f * edge), 1.f), stretch = 1 + (swirl_reach(amount) - 1) * t;
                    for (unsigned i = 0; i < count; ++i) {
                        const auto s = lens_sample(i, count, 1, b);
                        const float nx = std::cos(angle), ny = std::sin(angle);
                        const float rim = std::hypot((s.ux * nx + s.uy * ny) / squash, (s.ux * ny - s.uy * nx) / stretch);
                        sum += accepted(s, edge, angle, amount, true) * fringe_weights(rim, 1).r;
                    }
                    channel = std::min(channel, sum);
                }
            check(channel >= 1, "the strongest colour fringe leaves every channel some light up to the corners");
            check(least >= 3, "cat eye with any swirl keeps lens samples up to the corners (they came out black)");
        }
        // A fast photo may weigh a picture as its neighbour in the run: along the path that hardly changes a mask.
        for (const float amount : {0.f, 1.f}) {
            BokehSettings b;
            b.shape = int(Bokeh::CatEye), b.swirl = amount;
            const unsigned count = bokeh_samples(80, b);
            const auto path = lens_path(count, b);
            std::vector<bool> used(count);
            float wrong[2] = {}, kept = 0;
            for (unsigned i = 0; i < count; ++i) {
                check(path[i] < count && !used[path[i]], "the path visits every lens sample once");
                used[path[i]] = true;
                for (float angle = 0; angle < 6.28f; angle += .5f) {
                    const auto weight = [&](unsigned k) { return accepted(lens_sample(k, count, 1, b), .7f, angle, amount, true); };
                    kept += weight(path[i]);
                    wrong[0] += std::fabs(weight(path[i]) - weight(path[(i + 1) % count]));
                    wrong[1] += std::fabs(weight(i) - weight((i + 1) % count));
                }
            }
            std::printf("weighed one sample late, swirl %.0f: path %.0f%%, spiral %.0f%% of the light\n", amount, 100 * wrong[0] / kept, 100 * wrong[1] / kept);
            check(wrong[0] < wrong[1] * .5f, "the path keeps neighbouring samples together");
        }
        const float clear[] = {.1f, .1f, 30, .2f, .1f, .1f}, still[] = {.1f, .1f, .2f, .1f, .1f, .1f}, moved[] = {20, 25, 22, 21, 20, 20};
        check(marked_picture(clear, 6) == 2 && marked_picture(still, 6) == -1 && marked_picture(moved, 6) == -1,
              "only a picture that stands out counts as the shifted frame");
        BokehSettings whole = {}, swirled = {};
        whole.shape = swirled.shape = int(Bokeh::CatEye), swirled.swirl = 1;
        check(photo_lens_samples(60, whole, false) == 72 && photo_lens_samples(20, whole, true) == photo_lens_samples(20, whole, false) &&
                  photo_lens_samples(60, whole, true) == 314 && photo_lens_samples(60, swirled, true) == 1017 &&
                  photo_lens_samples(5000, swirled, true) == maxLensSamples,
              "high quality fills a large bokeh and leaves a small one alone");
        BokehSettings swirly;
        swirly.swirl = 1;
        check(bokeh_samples(40, swirly) == 129, "swirl samples a 1.8x opening, so it takes 1.8^2 the samples");
        // The frame centre accepts |u| < 1: with swirl every shape keeps its full bokeh there (the 0.22.35 ring kept none).
        for (int shape = 0; shape < 8; ++shape) {
            BokehSettings b = swirly;
            b.shape = shape;
            const unsigned count = bokeh_samples(60, b), base = swirl_base_samples(count, 1);
            unsigned inside = 0;
            float outer = 0;
            for (unsigned i = 0; i < count; ++i) {
                const auto s = lens_sample(i, count, 1, b);
                const float u = std::hypot(s.ux, s.uy);
                inside += u <= 1 + 1e-4f;
                outer = std::max(outer, u);
                if (i < base) check(near(s.x, shape_sample(i, base, 1, b).x, 1e-6f), "swirl keeps the shape samples first");
            }
            check(inside == base && base * 3.3f >= count && outer > 1.7f && outer <= 1.8f + 1e-4f,
                  "swirl keeps the shape for the frame centre and spreads the rest out to 1.8x for the edge arcs");
        }
    }
    const auto first = lens_sample(5, 32, 6), again = lens_sample(5, 32, 6);
    check(first.x == again.x && first.jitterY == again.jitterY, "every tile uses the identical lens sequence");

    DofSettings dof;
    check(dof_mode(dof, true, true) == DofMode::Off, "depth of field is off until enabled");
    dof.enabled = true;
    check(dof_mode(dof, true, true) == DofMode::Native && dof_mode(dof, true, false) == DofMode::Aperture &&
          dof_mode(dof, false, true) == DofMode::Off,
          "native preview when the engine filter draws, aperture capture otherwise, nothing outside photo mode");
    dof.method = int(DofMethod::Engine);
    check(dof_mode(dof, true, true) == DofMode::Native && dof_mode(dof, true, false) == DofMode::Native,
          "the engine method stays on the engine filter, also while the scene has none");
    dof.method = int(DofMethod::Aperture);
    check(dof_mode(dof, true, true) == DofMode::Aperture && dof_mode(dof, false, true) == DofMode::Off,
          "the aperture method accumulates lens samples even where the engine filter draws");
    dof.method = int(DofMethod::Auto);
    {
        const auto base = engine_dof_strength(2.8f, 4), wide = engine_dof_strength(1.4f, 4), narrow = engine_dof_strength(16, 1);
        check(base.limit == 1 && base.aperture == 4 && wide.aperture > base.aperture && narrow.aperture < base.aperture &&
              narrow.limit < 1 && engine_dof_strength(.5f, 16).aperture == 16,
              "the engine depth of field follows the f-number and multiplier: full blur limit at f/2.8 x4, wider lenses blur more");
        check(base.passes == 3 && base.blurSize == 2 && narrow.passes == 1 && narrow.blurSize == 1 &&
              engine_dof_strength(.5f, 16).passes == 6 && engine_dof_strength(.5f, 16).blurSize == 8,
              "stronger lenses widen the engine blur (passes +0x20 and size +0x40; the filter's own defaults are 1 and 1)");
        const auto r = engine_dof_range(2093), close = engine_dof_range(300);
        // The depth ramp is linear in 1 / distance: blur fraction (1/f - 1/w) / (1/f - 1/far) against the lens (1 - f/w).
        const auto fraction = [&](float w) { return (1 / 2093.f - 1 / w) / (1 / 2093.f - 1 / r.farDistance); };
        check(near(r.nearDistance, 1046.5f, .01f) && r.farDistance >= 50000 && close.nearDistance == 150 &&
              near(fraction(2200), 1 - 2093.f / 2200, .01f) && fraction(2200) < .06f,
              "engine blur follows the thin-lens curve: a subject 5 % behind the focus stays nearly sharp, full blur at infinity and at half the focus");
    }
    // f/2.8 on a 50 mm equivalent lens (P00 = 50 / 18): aperture diameter 17.9 mm, radius 0.89 cm at x1.
    const float p50 = 50.f / 18;
    for (float aspect : {16.f / 9, 3440.f / 1440}) {
        const float vertical = vertical_fov_for_focal_length(150, aspect);
        check(vertical >= 5 && near(focal_length_35mm(1.f / (aspect * std::tan(vertical / 114.591559f))), 150, .001f),
              "the 150mm preset derives a vertical field of view for the active projection aspect");
    }
    check(near(focal_length_for_vertical_fov(90, 1), 18, 1e-3f) &&
          near(focal_length_for_vertical_fov(2 * std::atan(9.f / 16) * 57.2957795f, 16.f / 9), 18, 1e-3f),
          "a 90 degree horizontal view is 18 mm (35 mm equivalent) for any aspect");
    bool roundTrip = true;
    for (float aspect : {16.f / 9, 3440.f / 1440, 1.f})
        for (float mm : {3.f, 18.f, 50.f, 150.f})
            roundTrip &= near(focal_length_for_vertical_fov(vertical_fov_for_focal_length(mm, aspect), aspect), mm, mm * 1e-4f);
    check(roundTrip && focal_length_for_vertical_fov(30, 16.f / 9) > focal_length_for_vertical_fov(60, 16.f / 9),
          "FOV and focal length convert both ways; a narrower FOV is a longer focal length");
    check(near(focal_length_35mm(p50), 50, 1e-3f) && near(lens_radius(p50, 2.8f, 1), .8929f, 1e-3f),
          "35 mm equivalent focal length and f-number give the physical lens radius");
    // Thin-lens reference: c = f^2 / (N (s - f)) * |d - s| / d on a 36 mm frame (mm), as pixels.
    const float f = 50, N = 2.8f, sMm = 2000, dMm = 10000;
    const float thin = f * f / (N * (sMm - f)) * std::fabs(dMm - sMm) / dMm * 3440 / 36;
    const float model = coc_pixels(lens_radius(p50, N, 1), p50, 3440, sMm / 10, dMm / 10);
    check(std::fabs(model - thin) / thin < .03f, "the blur circle matches the thin-lens formula within 3%");
    const float c28 = coc_pixels(lens_radius(p50, 2.8f, 4), p50, 3440, 200, 0);
    const float c14 = coc_pixels(lens_radius(p50, 1.4f, 4), p50, 3440, 200, 0);
    const float c56 = coc_pixels(lens_radius(p50, 5.6f, 4), p50, 3440, 200, 0);
    check(near(c14, 2 * c28, .01f) && near(c56, c28 / 2, .01f) && c14 > c28 && c28 > c56,
          "halving the f-number doubles the blur circle (smaller f blurs more)");
    check(coc_pixels(1, p50, 3440, 200, 200) == 0, "the focus plane has no blur");
    check(lens_samples_for(1) == minLensSamples && lens_samples_for(3) == minLensSamples && lens_samples_for(12) == 48 && lens_samples_for(40) == 48 && lens_samples_for(5000) == maxLensSamples &&
              lens_copy_spacing(200, lens_samples_for(200)) <= lensCopySpacing + .1f && lens_copy_spacing(400, 192) > 20,
          "lens samples follow the blur diameter within bounds");
    check(near(capture_seconds(4, 50, 2, 60, .3f), 4 * (100.f / 60 + .3f), 1e-3f), "time estimate scales with tiles and samples");

    const unsigned w = 320, h = 120;
    std::vector<std::uint8_t> left(w * h * 4), right(w * h * 4), flat(w * h * 4, 90);
    const auto texture = [](int x, int y) { return std::uint8_t((x * 37 + y * 91 + (x * y) % 23 + ((x / 5 + y / 7) % 2) * 60) & 255); };
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x)
            for (unsigned c = 0; c < 3; ++c) {
                left[(y * w + x) * 4 + c] = texture(int(x) + 4, int(y));
                right[(y * w + x) * 4 + c] = texture(int(x) - 3, int(y));
            }
    const auto measured = measure_disparity(left.data(), right.data(), w, h, 160, 60, 40);
    check(measured && near(std::fabs(measured->disparity), 7, .35f), "block matching recovers a 7-pixel disparity");
    check(!measure_disparity(flat.data(), flat.data(), w, h, 160, 60, 40), "a flat region has no focus measurement");
    const float b = probe_baseline(.72f);
    check(near(distance_from_disparity(b * .72f * 3440 / 500, b, .72f, 3440), 500, .5f) &&
          distance_from_disparity(0, b, .72f, 3440) == maxFocus,
          "disparity converts to distance and zero disparity means infinity");
    std::puts("24 checks passed");
}
