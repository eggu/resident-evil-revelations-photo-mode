#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "grading.h"

// Highlight diffusion (HDF) and halation: one LDR glow after the colour grade. The GPU preview
// (grade_dx9.cpp) and the CPU photo pass (tile_capture.cpp) run these same steps:
//   1. half size: average of 2x2 pixels of glow_source(luminance, threshold) per effect;
//   2. 2x2 box averages down to glow_level(sigma);
//   3. separable blur with glow_kernel, sampled bilinearly (clamped edges);
//   4. glow_composite at full size, the field sampled bilinearly.
namespace photo {
constexpr unsigned glowTaps = 12;     // blur taps on each side of the centre (25 in all)
constexpr unsigned maxGlowLevel = 6;  // the coarsest level is 1/64 of the frame
constexpr float glowKnee = .1f;       // soft threshold width (linear luminance)
constexpr float halationEdge = .6f;   // share of the local highlight removed, so the glow rings the edge
constexpr float hdfVeil = .08f;       // contrast lowered by full-strength diffusion
constexpr std::array<float, 3> halationTint{1.f, .32f, .1f}; // red-orange film halation

inline float luminance(float r, float g, float b) { return .2126f * r + .7152f * g + .0722f * b; }

inline float srgb_to_linear(float s) { return s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f); }

// Soft-knee threshold: 0 below threshold - knee, a quadratic through the knee, then L - threshold.
inline float glow_source(float luma, float threshold) {
    const float soft = std::clamp(luma - threshold + glowKnee, 0.f, 2 * glowKnee);
    return std::max(soft * soft / (4 * glowKnee), luma - threshold);
}

// Blur size in pixels of a frame `height` pixels high. The radius is a fraction of the frame height,
// so a 2x or 3x photo, whose glow is sampled at native coordinates, looks like the screen.
inline float glow_sigma_pixels(float radius, unsigned height) { return radius * float(height); }

// Pyramid level (1 = half size) on which the blur is 2 to 4 texels wide.
inline unsigned glow_level(float sigmaPixels) {
    unsigned level = 1;
    while (level < maxGlowLevel && sigmaPixels / float(1u << (level + 1)) >= 2) ++level;
    return level;
}
inline unsigned glow_level_size(unsigned size, unsigned level) {
    for (unsigned i = 0; i < level; ++i) size = std::max(1u, size / 2);
    return size;
}

// Gaussian taps (index 0 is the centre, the others are used at +-offset), weights summing to 1.
struct GlowKernel {
    std::array<float, glowTaps + 1> offset{}, weight{};
};
inline GlowKernel glow_kernel(float sigmaTexels) {
    GlowKernel k;
    const float sigma = std::max(sigmaTexels, .5f), step = 3 * sigma / glowTaps;
    float total = 0;
    for (unsigned i = 0; i <= glowTaps; ++i) {
        const float x = i * step;
        k.offset[i] = x;
        k.weight[i] = std::exp(-x * x / (2 * sigma * sigma));
        total += i ? 2 * k.weight[i] : k.weight[i];
    }
    for (auto &w : k.weight) w /= total;
    return k;
}

struct GlowPlane {
    unsigned width = 0, height = 0;
    std::vector<float> v;
    float at(int x, int y) const {
        x = std::clamp(x, 0, int(width) - 1);
        y = std::clamp(y, 0, int(height) - 1);
        return v[std::size_t(y) * width + unsigned(x)];
    }
    // x, y in texel-centre coordinates; clamped like a D3D clamp sampler.
    float bilinear(float x, float y) const {
        x = std::clamp(x, 0.f, float(width - 1));
        y = std::clamp(y, 0.f, float(height - 1));
        const int x0 = int(x), y0 = int(y);
        const float fx = x - x0, fy = y - y0;
        const float top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
        const float bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
        return top + (bottom - top) * fy;
    }
};

inline GlowPlane glow_downsample(const GlowPlane &in) {
    GlowPlane out{std::max(1u, in.width / 2), std::max(1u, in.height / 2), {}};
    out.v.resize(std::size_t(out.width) * out.height);
    for (unsigned y = 0; y < out.height; ++y)
        for (unsigned x = 0; x < out.width; ++x)
            out.v[std::size_t(y) * out.width + x] = .25f * (in.at(2 * x, 2 * y) + in.at(2 * x + 1, 2 * y) +
                                                           in.at(2 * x, 2 * y + 1) + in.at(2 * x + 1, 2 * y + 1));
    return out;
}

inline GlowPlane glow_blur(const GlowPlane &in, const GlowKernel &k, bool horizontal) {
    GlowPlane out{in.width, in.height, std::vector<float>(in.v.size())};
    for (unsigned y = 0; y < in.height; ++y)
        for (unsigned x = 0; x < in.width; ++x) {
            float sum = k.weight[0] * in.at(int(x), int(y));
            for (unsigned i = 1; i <= glowTaps; ++i) {
                const float d = k.offset[i];
                sum += k.weight[i] * (horizontal ? in.bilinear(x + d, float(y)) + in.bilinear(x - d, float(y))
                                                 : in.bilinear(float(x), y + d) + in.bilinear(float(x), y - d));
            }
            out.v[std::size_t(y) * in.width + x] = sum;
        }
    return out;
}

// The blurred glow source of one effect over a frame (width x height, linear luminance per pixel).
struct GlowField {
    GlowPlane plane;
    unsigned width = 0, height = 0; // full frame size the field covers
    bool empty() const { return plane.v.empty(); }
    // Full-frame pixel coordinates in texel-centre space (pixel X is X; fractions between pixels).
    float sample(float x, float y) const {
        if (empty()) return 0;
        return plane.bilinear((x + .5f) / width * plane.width - .5f, (y + .5f) / height * plane.height - .5f);
    }
};

template<class Luma> GlowField glow_field(const Luma &luma, unsigned width, unsigned height, float threshold, float radius) {
    GlowField field;
    if (!width || !height) return field;
    field.width = width;
    field.height = height;
    GlowPlane plane{std::max(1u, width / 2), std::max(1u, height / 2), {}};
    plane.v.resize(std::size_t(plane.width) * plane.height);
    const auto src = [&](unsigned x, unsigned y) { return glow_source(luma(std::min(x, width - 1), std::min(y, height - 1)), threshold); };
    for (unsigned y = 0; y < plane.height; ++y)
        for (unsigned x = 0; x < plane.width; ++x)
            plane.v[std::size_t(y) * plane.width + x] =
                .25f * (src(2 * x, 2 * y) + src(2 * x + 1, 2 * y) + src(2 * x, 2 * y + 1) + src(2 * x + 1, 2 * y + 1));
    const float sigma = glow_sigma_pixels(radius, height);
    const unsigned level = glow_level(sigma);
    for (unsigned l = 1; l < level; ++l) plane = glow_downsample(plane);
    const auto kernel = glow_kernel(sigma / float(1u << level));
    field.plane = glow_blur(glow_blur(plane, kernel, true), kernel, false);
    return field;
}

// Both fields from an sRGB BGRA frame (the graded native frame without HUD).
struct GlowFields {
    GlowField hdf, halation;
};
inline GlowFields glow_fields(const std::uint8_t *bgra, unsigned width, unsigned height, const Grade &g) {
    GlowFields out;
    if (!g.enabled || !g.glow() || !bgra) return out;
    std::array<float, 256> decode{};
    for (unsigned i = 0; i < 256; ++i) decode[i] = srgb_to_linear(i / 255.f);
    const auto luma = [&](unsigned x, unsigned y) {
        const auto *p = bgra + (std::size_t(y) * width + x) * 4;
        return luminance(decode[p[2]], decode[p[1]], decode[p[0]]);
    };
    if (g.hdf > 0) out.hdf = glow_field(luma, width, height, g.hdfThreshold, g.hdfRadius);
    if (g.halation > 0) out.halation = glow_field(luma, width, height, g.halationThreshold, g.halationRadius);
    return out;
}

// One pixel in linear RGB: screen-blend the white diffusion and the warm halation (minus part of the
// pixel's own highlight, so it hugs edges), then the diffusion's slight veil.
inline std::array<float, 3> glow_composite(std::array<float, 3> rgb, float hdfBlur, float halationBlur, const Grade &g) {
    const float local = glow_source(luminance(rgb[0], rgb[1], rgb[2]), g.halationThreshold);
    if (g.hdf > 0) {
        const float a = std::max(g.hdf * hdfBlur, 0.f);
        for (auto &c : rgb) c += a * (1 - c);
    }
    if (g.halation > 0) {
        const float h = g.halation * std::max(halationBlur - halationEdge * local, 0.f);
        for (unsigned c = 0; c < 3; ++c) rgb[c] += h * halationTint[c] * (1 - rgb[c]);
    }
    const float contrast = 1 - hdfVeil * std::max(g.hdf, 0.f);
    for (auto &c : rgb) c = std::clamp(.18f + (c - .18f) * contrast, 0.f, 1.f);
    return rgb;
}

// The glow over one BGR output row whose pixel x sits at frame coordinate (x0 + x * step, y).
template<class Decode, class Encode>
void apply_glow_row(const GlowFields &f, const Grade &g, std::uint8_t *bgr, unsigned count, float x0, float y, float step,
                    const Decode &decode, const Encode &encode) {
    if (f.hdf.empty() && f.halation.empty()) return;
    for (unsigned x = 0; x < count; ++x, bgr += 3) {
        const float px = x0 + x * step;
        const auto out = glow_composite({decode(bgr[2]), decode(bgr[1]), decode(bgr[0])}, f.hdf.sample(px, y), f.halation.sample(px, y), g);
        bgr[2] = encode(out[0]);
        bgr[1] = encode(out[1]);
        bgr[0] = encode(out[2]);
    }
}
}
