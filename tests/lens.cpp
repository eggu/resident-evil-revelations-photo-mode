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
    const auto first = lens_sample(5, 32, 6), again = lens_sample(5, 32, 6);
    check(first.x == again.x && first.jitterY == again.jitterY, "every tile uses the identical lens sequence");

    DofSettings dof;
    check(dof_mode(dof, true, true) == DofMode::Off, "depth of field is off until enabled");
    dof.enabled = true;
    check(dof_mode(dof, true, true) == DofMode::Native && dof_mode(dof, true, false) == DofMode::Aperture &&
          dof_mode(dof, false, true) == DofMode::Off,
          "native preview when the engine filter draws, aperture capture otherwise, nothing outside photo mode");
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
    check(lens_samples_for(1) == minLensSamples && lens_samples_for(100) == 50 && lens_samples_for(5000) == maxLensSamples,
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
