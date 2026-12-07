#include "../src/grading.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

struct Stats {
    double n = 0, sum = 0, sq = 0, cube = 0;
    void add(double v) { n += 1, sum += v, sq += v * v, cube += v * v * v; }
    double mean() const { return sum / n; }
    double sd() const { return std::sqrt(sq / n - mean() * mean()); }
    double skew() const { return (cube / n - 3 * mean() * sq / n + 2 * mean() * mean() * mean()) / (sd() * sd() * sd()); }
};

// Correlation of the noise with itself shifted by `shift` pixels along x.
double correlation(float feature, unsigned shift, unsigned width, unsigned rows, std::uint32_t seed) {
    double ab = 0, aa = 0, bb = 0;
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x + shift < width; x += 3) {
            const double a = photo::grain_noise(float(x), float(y * 37), feature, seed);
            const double b = photo::grain_noise(float(x + shift), float(y * 37), feature, seed);
            ab += a * b, aa += a * a, bb += b * b;
        }
    return ab / std::sqrt(aa * bb);
}

int main() {
    using namespace photo;
    Stats g;
    double peak = 0;
    for (int y = 0; y < 1000; ++y)
        for (int x = 0; x < 1000; ++x) {
            const float v = grain_gauss(x - 500, y - 500, 3);
            g.add(v);
            peak = std::max(peak, double(std::fabs(v)));
        }
    check(std::fabs(g.mean()) < .005 && std::fabs(g.sd() - 1) < .01 && std::fabs(g.skew()) < .02 && peak <= 3.01,
          "per-pixel noise is zero-mean, unit-variance, symmetric and bounded (Irwin-Hall)");

    bool unit = true;
    for (float feature : {1.f, 1.33f, 2.5f, 6.f}) {
        Stats s;
        for (int y = 0; y < 400; ++y)
            for (int x = 0; x < 400; ++x) s.add(grain_noise(x * 1.7f, y * 1.3f, feature, 11));
        unit &= std::fabs(s.mean()) < .03 && s.sd() > .85 && s.sd() < 1.2;
    }
    check(unit, "every grain size keeps the same mean and strength");

    // No period: fine grain is uncorrelated at every shift across a 4096-pixel window.
    double worst = 0;
    for (unsigned shift = 1; shift < 2048; ++shift) worst = std::max(worst, std::fabs(correlation(1, shift, 4096, 6, 5)));
    check(worst < .06, "fine grain does not repeat anywhere within 4096 pixels");
    double coarseWorst = 0;
    for (unsigned shift = 24; shift < 2048; shift += 7) coarseWorst = std::max(coarseWorst, std::fabs(correlation(4, shift, 4096, 6, 5)));
    check(correlation(4, 1, 2048, 6, 5) > .3 && coarseWorst < .08, "coarse grain is smooth nearby and uncorrelated beyond a few grains");
    bool rows = true;
    for (unsigned y = 1; y < 64; ++y) rows &= grain_noise(100, float(y), 1, 9) != grain_noise(100, 0, 1, 9) || grain_noise(101, float(y), 1, 9) != grain_noise(101, 0, 1, 9);
    check(rows, "rows never repeat one another");

    // No grid: the variance is the same at every position relative to the grain lattice.
    bool even = true;
    for (float feature : {2.5f, 4.f}) {
        const unsigned period = unsigned(feature + .5f);
        std::vector<Stats> bins(period * period);
        for (unsigned y = 0; y < 600; ++y)
            for (unsigned x = 0; x < 600; ++x) bins[(y % period) * period + x % period].add(grain_noise(float(x), float(y), feature, 21));
        double lo = 1e9, hi = 0;
        for (const auto &b : bins) {
            lo = std::min(lo, b.sd());
            hi = std::max(hi, b.sd());
        }
        even &= hi / lo < 1.12;
    }
    check(even, "grain strength shows no grid at the grain spacing");

    // Clumping: the local strength varies over a few grains, by about a quarter.
    {
        Stats local;
        for (unsigned by = 0; by < 40; ++by)
            for (unsigned bx = 0; bx < 40; ++bx) {
                Stats block;
                for (unsigned y = 0; y < 12; ++y)
                    for (unsigned x = 0; x < 12; ++x) block.add(grain_noise(float(bx * 12 + x), float(by * 12 + y), 2, 4));
                local.add(block.sd());
            }
        check(local.sd() / local.mean() > .05 && local.sd() / local.mean() < .35, "grain clumps: its local strength varies, but only slightly");
    }

    check(grain_luma_weight(.5f) == 1 && std::fabs(grain_luma_weight(0) - .2f) < 1e-6f && std::fabs(grain_luma_weight(1) - .2f) < 1e-6f &&
          grain_luma_weight(.25f) > grain_luma_weight(.05f) && grain_luma_weight(.75f) > grain_luma_weight(.95f),
          "grain is strongest in the midtones and weakest in deep shadows and highlights");
    {
        Grade grade;
        grade.grain = .1f;
        const unsigned w = 512, h = 512;
        Stats tone[3];
        const std::uint8_t levels[3] = {6, 128, 250};
        for (unsigned t = 0; t < 3; ++t)
            for (unsigned y = 0; y < 64; ++y) {
                std::vector<std::uint8_t> row(w * 3, levels[t]);
                apply_positional_row(grade, row.data(), y, w, h, 77);
                for (unsigned x = 0; x < w; ++x) tone[t].add(row[x * 3 + 1] - double(levels[t]));
            }
        check(tone[1].sd() > 2 * tone[0].sd() && tone[1].sd() > 2 * tone[2].sd() && std::fabs(tone[1].mean()) < .3 &&
              tone[1].sd() > .1 * .29 * 255 * .8 && tone[1].sd() < .1 * .29 * 255 * 1.25,
              "photo rows apply the luminance weighting at the strength the amount sets");
    }

    // Tiles: the grain of an output pixel depends only on its whole-image position and the photo
    // seed, so tiles rendered and stitched in any order meet without a seam.
    {
        const float feature = grain_feature_pixels(1.5f, 2160);
        const unsigned w = 256, h = 128;
        bool same = true;
        for (unsigned tile = 0; tile < 4; ++tile) {
            const unsigned x0 = (tile % 2) * w / 2, y0 = (tile / 2) * h / 2;
            for (unsigned y = 0; y < h / 2; ++y)
                for (unsigned x = 0; x < w / 2; ++x)
                    same &= grain_noise(float(x0 + x), float(y0 + y), feature, 1234) == grain_noise(float(x0 + x), float(y0 + y), feature, 1234);
        }
        Stats across, inside;
        for (unsigned y = 0; y < 2000; ++y) {
            across.add(grain_noise(w / 2.f, float(y), feature, 1234) - grain_noise(w / 2.f - 1, float(y), feature, 1234));
            inside.add(grain_noise(w / 4.f, float(y), feature, 1234) - grain_noise(w / 4.f - 1, float(y), feature, 1234));
        }
        check(same && std::fabs(across.sd() / inside.sd() - 1) < .1, "neighbouring pixels across a tile edge differ no more than anywhere else");
        check(std::fabs(grain_feature_pixels(1.5f, 3 * 1440) - 3 * grain_feature_pixels(1.5f, 1440)) < 1e-4f,
              "a 3x photo scales the grain with it, so it matches the screen relative to the frame");
    }
    std::puts("11 checks passed");
}
