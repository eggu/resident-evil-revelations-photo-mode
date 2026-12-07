#include "../src/glow.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}
bool near(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

// A grey frame with a bright square (sRGB byte `bright`) of side `side` centred at (cx, cy).
std::vector<std::uint8_t> frame(unsigned w, unsigned h, unsigned cx, unsigned cy, unsigned side, std::uint8_t bright) {
    std::vector<std::uint8_t> p(std::size_t(w) * h * 4, 40);
    for (unsigned y = cy - side / 2; y < cy + side / 2; ++y)
        for (unsigned x = cx - side / 2; x < cx + side / 2; ++x)
            for (unsigned c = 0; c < 3; ++c) p[(std::size_t(y) * w + x) * 4 + c] = bright;
    return p;
}

int main() {
    using namespace photo;
    const float t = .5f;
    check(glow_source(t - glowKnee, t) < 1e-6f && glow_source(.1f, t) == 0, "nothing below the threshold glows");
    check(near(glow_source(t + glowKnee, t), glowKnee, 1e-6f) && near(glow_source(t + glowKnee + 1e-4f, t), glowKnee + 1e-4f, 1e-5f),
          "the soft knee meets the linear part without a step");
    bool rising = true;
    for (float l = 0; l < 1; l += .01f) rising &= glow_source(l + .01f, t) >= glow_source(l, t);
    check(rising && glow_source(t, t) > 0, "the threshold curve rises smoothly through the knee");

    check(glow_sigma_pixels(.04f, 1440) == 57.6f && near(glow_sigma_pixels(.04f, 3 * 1440), 3 * glow_sigma_pixels(.04f, 1440), 1e-3f),
          "the radius scales with the output: a 3x photo blurs three times as many output pixels");
    bool levels = true;
    for (float s = 4; s < 200; s += 1.5f) {
        const float texels = s / float(1u << glow_level(s));
        levels &= texels >= 1 && texels < 4.01f;
    }
    check(levels && glow_level(1) == 1 && glow_level(1e5f) == maxGlowLevel, "the blur runs 1-4 texels wide on its pyramid level");
    check(glow_level_size(1440, 1) == 720 && glow_level_size(45, 1) == 22 && glow_level_size(3, 6) == 1, "level sizes halve down to one");

    const auto k = glow_kernel(3);
    float sum = k.weight[0];
    bool falling = true;
    for (unsigned i = 1; i <= glowTaps; ++i) {
        sum += 2 * k.weight[i];
        falling &= k.weight[i] < k.weight[i - 1];
    }
    check(near(sum, 1, 1e-5f) && falling && near(k.offset[glowTaps], 9, 1e-4f), "the gaussian taps cover 3 sigma and sum to one");

    check(halationTint[0] > halationTint[1] && halationTint[1] > halationTint[2] && halationTint[0] == 1,
          "the halation tint is red-orange");

    Grade off;
    const std::array<float, 3> mid{.3f, .2f, .1f};
    check(glow_composite(mid, .8f, .8f, off) == mid, "with both strengths at zero the pixel is unchanged");
    Grade hdf;
    hdf.hdf = 1;
    const auto lifted = glow_composite({.02f, .02f, .02f}, .5f, 0, hdf);
    check(lifted[0] > .2f && lifted[0] == lifted[2], "diffusion lifts dark pixels near highlights with a neutral colour");
    const auto bright = glow_composite({.9f, .9f, .9f}, 0, 0, hdf), dark = glow_composite({.01f, .01f, .01f}, 0, 0, hdf);
    check(bright[0] < .9f && dark[0] > .01f && glow_composite({1, 1, 1}, 1, 0, hdf)[0] <= 1, "diffusion slightly lowers contrast and never clips past white");
    Grade hal;
    hal.halation = 1;
    const auto edge = glow_composite({.05f, .05f, .05f}, .4f, .4f, hal);
    check(edge[0] > edge[1] && edge[1] > edge[2] && edge[2] >= .05f, "halation adds a red-orange glow");
    check(near(glow_composite({1, 1, 1}, 0, .3f, hal)[1], 1, 1e-6f) &&
          glow_composite({.8f, .8f, .8f}, 0, .3f, hal)[0] - .8f < glow_composite({.05f, .05f, .05f}, 0, .3f, hal)[0] - .05f,
          "halation glows beside a highlight more than on it");

    Grade both;
    both.hdf = .5f;
    both.halation = .5f;
    const unsigned w = 320, h = 180;
    const auto black = std::vector<std::uint8_t>(std::size_t(w) * h * 4, 0);
    const auto none = glow_fields(black.data(), w, h, both);
    check(none.hdf.sample(160, 90) == 0 && none.halation.sample(10, 10) == 0, "a dark frame has no glow");
    Grade disabled = both;
    disabled.enabled = false;
    check(glow_fields(black.data(), w, h, disabled).hdf.empty() && glow_fields(black.data(), w, h, off).halation.empty(),
          "the comparison switch and zero strengths skip the glow");
    const auto img = frame(w, h, 160, 90, 12, 255);
    const auto f = glow_fields(img.data(), w, h, both);
    const float centre = f.hdf.sample(160, 90), left = f.hdf.sample(140, 90), right = f.hdf.sample(179, 90);
    check(centre > left && left > 0 && near(left, right, .02f * centre) && f.hdf.sample(5, 5) < .01f * centre,
          "the glow spreads evenly around a highlight and fades away from it");
    check(f.halation.sample(170, 90) > 0 && f.hdf.sample(180, 90) > f.halation.sample(180, 90),
          "halation has the shorter reach of the two");

    // The same scene at twice the size: the field at matching points agrees (tiles and preview match).
    const auto big = frame(2 * w, 2 * h, 320, 180, 24, 255);
    const auto f2 = glow_fields(big.data(), 2 * w, 2 * h, both);
    bool scaled = true;
    for (float x : {150.f, 160.f, 175.f, 190.f, 210.f})
        scaled &= near(f2.hdf.sample(2 * x + .5f, 180.5f), f.hdf.sample(x, 90), .08f * centre);
    check(scaled, "the glow is resolution independent, so a 2x photo matches the screen");
    // Output rows are BGR: the warm halation must land on byte 2 (red).
    {
        const auto dec = [](std::uint8_t v) { return srgb_to_linear(v / 255.f); };
        const auto enc = [](float v) {
            const float s = v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - .055f;
            return std::uint8_t(std::lround(std::clamp(s, 0.f, 1.f) * 255));
        };
        std::uint8_t row[6] = {20, 20, 20, 20, 20, 20};
        apply_glow_row(GlowFields{}, hal, row, 2, 0, 0, 1, dec, enc);
        check(row[0] == 20 && row[5] == 20, "an empty glow leaves the row untouched");
        Grade halOnly;
        halOnly.halation = 1;
        const auto fields = glow_fields(img.data(), w, h, halOnly);
        apply_glow_row(fields, halOnly, row, 2, 172, 90, 1, dec, enc);
        check(row[2] > row[1] && row[1] >= row[0] && row[2] > 20, "the halation reddens the red byte of a BGR row");
    }
    std::puts("20 checks passed");
}
