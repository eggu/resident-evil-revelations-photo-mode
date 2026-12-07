#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>
#include "filter_rules.h"
#include "film_grain.h"

namespace photo {
enum class ColorFilter { None, Mono, Sepia, Cinematic, Warm, Cool, Faded };
constexpr unsigned colorFilterCount = 7;

struct Grade {
    bool enabled = true;
    float ev = 0, contrast = 1, gamma = 1, saturation = 1, temperature = 0, tint = 0;
    float highlights = 0, shadows = 0, whites = 0, blacks = 0, vibrance = 0;
    int filter = 0;                                   // ColorFilter
    float vignette = 0, vignetteRadius = .55f, vignetteSoftness = .45f;
    float grain = 0, grainSize = 0; // grain size 0 (one pixel at 1080 lines) .. grainMaxSize (film_grain.h)
    // Engine bloom (multipliers of the area's own values; off leaves the engine alone).
    bool bloom = false;
    // A threshold of 0.8x the area value makes the bloom visible as soon as it is switched on.
    float bloomIntensity = 1, bloomThreshold = .8f, bloomSpread = 1, bloomTint = 0;
    // Highlight diffusion and halation (glow.h): strength 0..1, threshold in linear luminance,
    // radius as a fraction of the frame height.
    float hdf = 0, hdfThreshold = .5f, hdfRadius = .04f;
    float halation = 0, halationThreshold = .7f, halationRadius = .012f;

    bool positional() const { return vignette > 0 || grain > 0; }
    bool glow() const { return hdf > 0 || halation > 0; }
    bool applies(bool photoActive) const {
        return photoActive && enabled &&
               (ev != 0 || contrast != 1 || gamma != 1 || saturation != 1 || temperature != 0 || tint != 0 || filter != 0 ||
                highlights != 0 || shadows != 0 || whites != 0 || blacks != 0 || vibrance != 0 || positional() || glow());
    }
};

// Adjustment groups of the panel; each reset restores only its own fields (never `enabled`).
enum class GradeGroup { Exposure, Color, Effects };
inline Grade reset_group(Grade g, GradeGroup group) {
    const Grade d{};
    switch (group) {
        case GradeGroup::Exposure:
            g.ev = d.ev, g.contrast = d.contrast, g.gamma = d.gamma, g.highlights = d.highlights;
            g.shadows = d.shadows, g.whites = d.whites, g.blacks = d.blacks;
            break;
        case GradeGroup::Color:
            g.temperature = d.temperature, g.tint = d.tint, g.vibrance = d.vibrance, g.saturation = d.saturation;
            break;
        case GradeGroup::Effects:
            g.filter = d.filter, g.vignette = d.vignette, g.vignetteRadius = d.vignetteRadius;
            g.vignetteSoftness = d.vignetteSoftness, g.grain = d.grain, g.grainSize = d.grainSize;
            g.bloom = d.bloom, g.bloomIntensity = d.bloomIntensity, g.bloomThreshold = d.bloomThreshold;
            g.bloomSpread = d.bloomSpread, g.bloomTint = d.bloomTint;
            g.hdf = d.hdf, g.hdfThreshold = d.hdfThreshold, g.hdfRadius = d.hdfRadius;
            g.halation = d.halation, g.halationThreshold = d.halationThreshold, g.halationRadius = d.halationRadius;
            break;
    }
    return g;
}

// The user's bloom while a photo feature is on (the comparison switch turns it off too).
inline BloomUser bloom_user(const Grade &g, bool photoActive) {
    return {photoActive && g.enabled && g.bloom, g.bloomIntensity, g.bloomThreshold, g.bloomSpread, g.bloomTint};
}

// INI keys of the grade (the [Grade] section and the presets). A key missing from an older INI,
// or out of range, keeps the default, so old presets load with every new effect off.
struct GradeKey { const char *name; float Grade::*member; float min, max; };
inline constexpr GradeKey gradeKeys[] = {
    {"ExposureEV", &Grade::ev, -4, 4}, {"Contrast", &Grade::contrast, .25f, 2}, {"Highlights", &Grade::highlights, -1, 1},
    {"Shadows", &Grade::shadows, -1, 1}, {"Whites", &Grade::whites, -1, 1}, {"Blacks", &Grade::blacks, -1, 1},
    {"Vibrance", &Grade::vibrance, -1, 1}, {"Gamma", &Grade::gamma, .25f, 3}, {"Saturation", &Grade::saturation, 0, 2},
    {"Temperature", &Grade::temperature, -1, 1}, {"Tint", &Grade::tint, -1, 1}, {"Vignette", &Grade::vignette, 0, 1},
    {"VignetteRadius", &Grade::vignetteRadius, 0, 1}, {"VignetteSoftness", &Grade::vignetteSoftness, .05f, 1},
    {"Grain", &Grade::grain, 0, .3f}, {"GrainScale", &Grade::grainSize, 0, grainMaxSize},
    {"BloomIntensity", &Grade::bloomIntensity, 0, maxBloomIntensity}, {"BloomThreshold", &Grade::bloomThreshold, minBloomScale, maxBloomScale},
    {"BloomSpread", &Grade::bloomSpread, minBloomScale, maxBloomScale}, {"BloomTint", &Grade::bloomTint, -1, 1},
    {"HighlightDiffusion", &Grade::hdf, 0, 1}, {"HighlightDiffusionThreshold", &Grade::hdfThreshold, .05f, 1},
    {"HighlightDiffusionRadius", &Grade::hdfRadius, .005f, .1f}, {"Halation", &Grade::halation, 0, 1},
    {"HalationThreshold", &Grade::halationThreshold, .05f, 1}, {"HalationRadius", &Grade::halationRadius, .005f, .1f},
};

inline bool parse_setting(const std::string &text, float min, float max, float &out) {
    char *end = nullptr;
    const float n = std::strtof(text.c_str(), &end);
    if (text.empty() || end == text.c_str() || *end || !(n >= min && n <= max)) return false;
    out = n;
    return true;
}

// read(name) returns the stored text, or "" when the key is missing.
template<class Read> Grade grade_from_ini(const Read &read) {
    Grade g;
    float v;
    if (parse_setting(read("Enabled"), 0, 1, v)) g.enabled = v != 0;
    for (const auto &key : gradeKeys)
        if (parse_setting(read(key.name), key.min, key.max, v)) g.*key.member = v;
    if (parse_setting(read("Filter"), 0, float(colorFilterCount - 1), v)) g.filter = int(v);
    if (parse_setting(read("Bloom"), 0, 1, v)) g.bloom = v != 0;
    // Before 0.21.9 the size was "GrainSize" 1..6 (cell pixels at 1080 lines); size s now spans 1 + s
    // pixels, so the old value minus one keeps the grain the same size.
    if (read("GrainScale").empty() && parse_setting(read("GrainSize"), 1, 6, v)) g.grainSize = std::min(v - 1, grainMaxSize);
    return g;
}

inline std::vector<std::pair<const char *, float>> grade_to_ini(const Grade &g) {
    std::vector<std::pair<const char *, float>> out{{"Enabled", float(g.enabled)}, {"Filter", float(g.filter)}, {"Bloom", float(g.bloom)}};
    for (const auto &key : gradeKeys) out.emplace_back(key.name, g.*key.member);
    return out;
}

// Shader constants c0..c7: exposure/contrast/gamma/saturation, white balance, the filter's 3x3
// matrix rows with a lift, and split-tone shadow/highlight colours (linear light).
using GradeConstants = std::array<float, 32>;
inline GradeConstants grade_constants(const Grade &grade) {
    GradeConstants c{};
    c[0] = std::exp2(grade.ev);
    c[1] = grade.contrast;
    c[2] = 1 / grade.gamma;
    c[3] = grade.saturation;
    c[4] = 1 + .18f * grade.temperature + .05f * grade.tint;
    c[5] = 1 - .15f * grade.tint;
    c[6] = 1 - .18f * grade.temperature + .05f * grade.tint;
    std::array<float, 9> m{1, 0, 0, 0, 1, 0, 0, 0, 1};
    float lift = 0;
    std::array<float, 3> shadow{1, 1, 1}, highlight{1, 1, 1};
    switch (ColorFilter(grade.filter)) {
        case ColorFilter::Mono: m = {.2126f, .7152f, .0722f, .2126f, .7152f, .0722f, .2126f, .7152f, .0722f}; break;
        case ColorFilter::Sepia: m = {.393f, .769f, .189f, .349f, .686f, .168f, .272f, .534f, .131f}; break;
        case ColorFilter::Cinematic: shadow = {.85f, 1.f, 1.12f}; highlight = {1.12f, 1.f, .82f}; break;
        case ColorFilter::Warm: m = {1.08f, 0, 0, 0, 1.f, 0, 0, 0, .88f}; break;
        case ColorFilter::Cool: m = {.9f, 0, 0, 0, 1.f, 0, 0, 0, 1.1f}; break;
        case ColorFilter::Faded: m = {.82f, .06f, .02f, .04f, .84f, .02f, .04f, .06f, .8f}; lift = .035f; break;
        case ColorFilter::None: break;
    }
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col) c[8 + row * 4 + col] = m[row * 3 + col];
    c[11] = c[15] = c[19] = lift;
    for (unsigned i = 0; i < 3; ++i) {
        c[20 + i] = shadow[i];
        c[24 + i] = highlight[i];
    }
    return c;
}

// Vignette and grain over a whole image (u, v in [0, 1], aspect = width / height). The photo
// applies them once to the stitched output, the screen shows the same function over the frame.
inline float vignette_factor(const Grade &g, float u, float v, float aspect) {
    if (g.vignette <= 0) return 1;
    const float x = (u - .5f) * aspect, y = v - .5f;
    const float d = std::sqrt(x * x + y * y) / (.5f * std::sqrt(aspect * aspect + 1)); // 0 centre, 1 corner
    const float t = std::clamp((d - g.vignetteRadius) / std::max(g.vignetteSoftness, .01f), 0.f, 1.f);
    return 1 - g.vignette * t * t * (3 - 2 * t);
}

// Vignette and grain over one BGR row of the finished photo (rows are whole-image rows, so the grain
// is anchored to output pixel coordinates and one seed: tiles cannot show seams).
inline void apply_positional_row(const Grade &g, std::uint8_t *bgr, unsigned y, unsigned width, unsigned height,
                                 std::uint32_t grainSeed) {
    if (!g.positional() || !width || !height) return;
    const float aspect = float(width) / height, v = (y + .5f) / height, feature = grain_feature_pixels(g.grainSize, height);
    for (unsigned x = 0; x < width; ++x) {
        const float scale = vignette_factor(g, (x + .5f) / width, v, aspect);
        float px[3];
        for (unsigned c = 0; c < 3; ++c) px[c] = bgr[x * 3 + c] * scale;
        float noise = 0;
        if (g.grain > 0) {
            const float luma = (.0722f * px[0] + .7152f * px[1] + .2126f * px[2]) / 255;
            noise = g.grain * grainAmplitude * grain_luma_weight(luma) * grain_noise(float(x), float(y), feature, grainSeed) * 255;
        }
        for (unsigned c = 0; c < 3; ++c) bgr[x * 3 + c] = std::uint8_t(std::clamp(std::lround(px[c] + noise), 0l, 255l));
    }
}
}
