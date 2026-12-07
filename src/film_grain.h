#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Film grain (CPU for photos; grade_dx9.cpp runs the same structure on the GPU for the preview).
//   noise   = per-pixel gaussian white noise, blended with a smooth gaussian field on a lattice rotated
//             by 36.87 degrees (no axis-aligned grid) whose spacing is the grain size, normalised so
//             its variance is the same everywhere between lattice points, then modulated by a slower
//             "clump" field (+-25 %) so grains vary in size and density;
//   weight  = strongest in the midtones, 20 % in deep shadows and highlights;
//   delta   = amount * grainAmplitude * weight * noise, in sRGB units (0..1).
// The noise is a hash of integer pixel coordinates and a seed: no period, one seed per photo
// (deterministic over every tile and row) and a new seed per frame for the preview.
namespace photo {
constexpr float grainMaxSize = 5;      // the grain size control runs 0 (pixel) .. 5
constexpr float grainAmplitude = .29f; // the standard deviation of the old uniform grain per unit amount
constexpr float grainCos = .8f, grainSin = .6f;

inline std::uint32_t grain_hash(std::int32_t x, std::int32_t y, std::uint32_t seed) {
    std::uint32_t h = std::uint32_t(x) * 0x8da6b343u ^ std::uint32_t(y) * 0xd8163841u ^ (seed + 0x9e3779b9u) * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

// Mean 0, standard deviation 1: the sum of three 10-bit uniforms from one hash (Irwin-Hall).
inline float grain_gauss(std::int32_t x, std::int32_t y, std::uint32_t seed) {
    const std::uint32_t h = grain_hash(x, y, seed);
    float sum = 0;
    for (unsigned i = 0; i < 3; ++i) sum += ((h >> (10 * i)) & 1023u) * (1 / 1024.f) + .5f / 1024;
    return (sum - 1.5f) * 2;
}
inline float grain_uniform(std::int32_t x, std::int32_t y, std::uint32_t seed) { return grain_hash(x, y, seed) * (1 / 4294967296.f); }

// Smooth gaussian field with unit variance at every point (weights renormalised).
inline float grain_field(float qx, float qy, std::uint32_t seed) {
    const float ix = std::floor(qx), iy = std::floor(qy), fx = qx - ix, fy = qy - iy;
    const float wx = fx * fx * (3 - 2 * fx), wy = fy * fy * (3 - 2 * fy);
    const std::int32_t x = std::int32_t(ix), y = std::int32_t(iy);
    const float k[4] = {(1 - wx) * (1 - wy), wx * (1 - wy), (1 - wx) * wy, wx * wy};
    const float v = k[0] * grain_gauss(x, y, seed) + k[1] * grain_gauss(x + 1, y, seed) +
                    k[2] * grain_gauss(x, y + 1, seed) + k[3] * grain_gauss(x + 1, y + 1, seed);
    return v / std::sqrt(k[0] * k[0] + k[1] * k[1] + k[2] * k[2] + k[3] * k[3]);
}
inline float grain_clump(float qx, float qy, std::uint32_t seed) {
    const float ix = std::floor(qx), iy = std::floor(qy), fx = qx - ix, fy = qy - iy;
    const float wx = fx * fx * (3 - 2 * fx), wy = fy * fy * (3 - 2 * fy);
    const std::int32_t x = std::int32_t(ix), y = std::int32_t(iy);
    const float top = grain_uniform(x, y, seed) + (grain_uniform(x + 1, y, seed) - grain_uniform(x, y, seed)) * wx;
    const float bottom = grain_uniform(x, y + 1, seed) + (grain_uniform(x + 1, y + 1, seed) - grain_uniform(x, y + 1, seed)) * wx;
    return (top + (bottom - top) * wy) * 2 - 1; // -1..1
}

// Grain size in output pixels: the control (0 = one pixel of a 1080-line frame) scaled with the
// output height, so 1x, 2x and 3x photos and the screen show the same grain relative to the frame.
inline float grain_feature_pixels(float size, unsigned outputHeight) {
    return (1 + std::clamp(size, 0.f, grainMaxSize)) * std::max(1.f, outputHeight / 1080.f);
}

// Pixel (x, y) of the whole output image (integer pixel centres at x + .5 are not needed: the
// fine noise is per pixel and the fields are continuous in x, y).
inline float grain_noise(float x, float y, float feature, std::uint32_t seed) {
    const float fine = grain_gauss(std::int32_t(std::floor(x)), std::int32_t(std::floor(y)), seed);
    const float rx = grainCos * x - grainSin * y, ry = grainSin * x + grainCos * y;
    const float f = std::max(feature, 1.f), coarseWeight = std::clamp(feature - 1, 0.f, 1.f);
    const float fineWeight = .35f + .65f * (1 - coarseWeight);
    const float base = coarseWeight > 0
                           ? (fineWeight * fine + coarseWeight * grain_field(rx / f, ry / f, seed + 101)) /
                                 std::sqrt(fineWeight * fineWeight + coarseWeight * coarseWeight)
                           : fine;
    return base * (1 + .25f * grain_clump(rx / (3 * f), ry / (3 * f), seed + 211));
}

// Visibility by sRGB luminance (0..1): 1 in the midtones, .2 at black and white.
inline float grain_luma_weight(float luma) {
    const float l = std::clamp(luma, 0.f, 1.f);
    return .2f + .8f * 4 * l * (1 - l);
}
}
