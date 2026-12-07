#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

// Depth of field by aperture accumulation: every sample moves the eye across the lens disk and
// shears the projection so the focus plane stays on the same pixels (a thin lens, PBRT 4ed 5.2).
namespace photo {
struct DofSettings {
    bool enabled = false;
    float focus = 400;      // engine units (about centimetres) along the view axis
    float fNumber = 2.8f;   // photographic f-number: smaller blurs more
    float boost = 4;        // blur multiplier over the physical lens (RE5 sets are small and soft)
    float nearRange = 150, farRange = 1500; // native uDOFFilter blur ranges around the focus
    int focusMode = 2;      // FocusMode: manual, one-shot AF, tracking
    int trackPoint = 0;     // TrackPoint
};

constexpr float minFocus = 20, maxFocus = 30000;
constexpr float minFNumber = .5f, maxFNumber = 22, maxBoost = 16;
constexpr unsigned minLensSamples = 12, maxLensSamples = 192;

// The game's projection P00 is cot(horizontal FOV / 2); on a 36 mm wide frame that is a focal
// length of 18 mm * P00 (35 mm equivalent).
inline float focal_length_35mm(float p00) { return 18.f * std::fabs(p00); }
inline float vertical_fov_for_focal_length(float focal, float aspect) {
    return 2.f * std::atan(18.f / (focal * aspect)) * 57.2957795f;
}
// The camera FOV (degrees) is vertical: P11 = cot(FOV / 2) and P00 = P11 / aspect, so the 35 mm
// equivalent is 18 mm * P00 = 18 / (aspect * tan(FOV / 2)), the same value the lens uses.
inline float focal_length_for_vertical_fov(float fovDegrees, float aspect) {
    return 18.f / (aspect * std::tan(fovDegrees / 114.591559f));
}

// Thin lens: aperture diameter = focal length / N. Engine units are about centimetres, so the
// radius in mm is scaled by 0.1, then by the blur multiplier.
inline float lens_radius(float p00, float fNumber, float boost) {
    return focal_length_35mm(p00) / (2.f * std::max(fNumber, minFNumber)) * .1f * std::max(boost, 0.f);
}

// Circle of confusion in pixels on a width-pixel image for a point at clip W `distance`
// (<= 0: infinity) with the lens focused at `focus`.
inline float coc_pixels(float radius, float p00, unsigned width, float focus, float distance) {
    const float inverse = distance > 0 ? 1.f / distance : 0.f;
    return 2.f * radius * std::fabs(p00) * (width * .5f) * std::fabs(1.f / focus - inverse);
}

// Lens samples grow with the background blur diameter so small blurs stay quick.
inline unsigned lens_samples_for(float cocPixels) {
    const float wanted = std::ceil(cocPixels * .5f);
    return unsigned(std::clamp(wanted, float(minLensSamples), float(maxLensSamples)));
}

// Seconds for a capture: frames per sample at the measured frame rate plus a readback per tile.
inline float capture_seconds(unsigned tiles, unsigned samples, float framesPerSample, float fps, float perTile) {
    return tiles * (samples * framesPerSample / std::max(fps, 1.f) + perTile);
}

enum class DofMode { Off, Native, Aperture };
// Native: the engine's uDOFFilter is drawing in this scene, so the preview, PNG and tiles carry it.
// Aperture: only frozen quality captures can blur (several renders per pixel).
inline DofMode dof_mode(const DofSettings &dof, bool photoActive, bool nativeReady) {
    if (!dof.enabled || !photoActive) return DofMode::Off;
    return nativeReady ? DofMode::Native : DofMode::Aperture;
}

struct LensSample { float x, y, jitterX, jitterY; };

// Golden-angle spiral over the lens disk (uniform area) plus an R2 sub-pixel jitter in [-0.5, 0.5).
inline LensSample lens_sample(unsigned index, unsigned count, float radius) {
    const float r = radius * std::sqrt((index + .5f) / count);
    const float angle = index * 2.39996323f;
    const auto frac = [](double v) { return float(v - std::floor(v)); };
    return {r * std::cos(angle), r * std::sin(angle), frac(.5 + index * .7548776662) - .5f, frac(.5 + index * .5698402910) - .5f};
}

// Row-vector D3D matrix (clip = view * P): P[row][col] = m[row * 4 + col]. Moves the eye by (dx, dy)
// along the view's right and up axes and keeps points at clip W == focusW on the same pixels.
// focusW <= 0 means infinity (pure eye shift). The shear is a multiple of the W column, so the sign
// of the projection's W row (left- or right-handed) does not matter.
inline bool aperture_projection(float *m, float dx, float dy, float focusW) {
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(focusW) || m[15] != 0 || std::fabs(m[11]) != 1)
        return false;
    float shift[3];
    for (unsigned j = 0; j < 3; ++j) shift[j] = dx * m[j] + dy * m[4 + j];
    for (unsigned j = 0; j < 3; ++j) m[12 + j] -= shift[j]; // translate the view point by -d
    if (focusW > 0)
        for (unsigned j = 0; j < 2; ++j) {
            const float k = shift[j] / focusW;
            for (unsigned row = 0; row < 4; ++row) m[row * 4 + j] += k * m[row * 4 + 3];
        }
    return true;
}

// Sub-pixel jitter applied after tiling: dx, dy in render pixels of a width x height target.
inline void pixel_jitter(float *m, float jx, float jy, unsigned width, unsigned height) {
    for (unsigned row = 0; row < 4; ++row) {
        m[row * 4] += 2.f * jx / width * m[row * 4 + 3];
        m[row * 4 + 1] += 2.f * jy / height * m[row * 4 + 3];
    }
}

// Focus probe: two renders with the eye at -b and +b along the right axis (no shear). A point at
// clip W moves by b * |P00| * width / W pixels between them, so W = b * |P00| * width / |disparity|.
// The baseline scales with 1/|P00| so the measurable range does not depend on the zoom.
inline float probe_baseline(float p00) { return 4.3f / std::max(std::fabs(p00), .05f); }
inline float distance_from_disparity(float disparity, float baseline, float p00, unsigned width) {
    return std::fabs(disparity) > .05f ? baseline * std::fabs(p00) * width / std::fabs(disparity) : maxFocus;
}

struct DisparityResult { float disparity, confidence; };

// Block matching on luminance: compares a window of `left` shifted by -d/2 with `right` shifted
// by +d/2 around (x, y) for d in [-maxShift, maxShift]; BGRA rows, `stride` pixels per row.
inline std::optional<DisparityResult> measure_disparity(const std::uint8_t *left, const std::uint8_t *right,
                                                        unsigned width, unsigned height, unsigned x, unsigned y,
                                                        int maxShift, int radius = 12) {
    const auto luma = [&](const std::uint8_t *img, int px, int py) {
        px = std::clamp(px, 0, int(width) - 1);
        py = std::clamp(py, 0, int(height) - 1);
        const auto *p = img + (std::size_t(py) * width + px) * 4;
        return int(p[0]) + 2 * int(p[1]) + int(p[2]);
    };
    // A flat window has no reliable match (sky, plain wall).
    long sum = 0, sumSq = 0, n = 0;
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            const int v = luma(left, int(x) + dx, int(y) + dy);
            sum += v;
            sumSq += long(v) * v;
            ++n;
        }
    const double variance = double(sumSq) / n - (double(sum) / n) * (double(sum) / n);
    if (variance < 40) return std::nullopt;
    const int count = 2 * maxShift + 1;
    std::uint64_t best = UINT64_MAX, second = UINT64_MAX;
    int bestShift = 0;
    std::vector<std::uint64_t> costs(count);
    for (int d = -maxShift; d <= maxShift; ++d) {
        const int l = -int(std::floor(d / 2.0)), r = d + l; // right minus left offset is d
        std::uint64_t cost = 0;
        for (int dy = -radius; dy <= radius; dy += 2)
            for (int dx = -radius; dx <= radius; ++dx)
                cost += unsigned(std::abs(luma(left, int(x) + dx + l, int(y) + dy) - luma(right, int(x) + dx + r, int(y) + dy)));
        costs[d + maxShift] = cost;
        if (cost < best) { best = cost; bestShift = d; }
    }
    for (int d = -maxShift; d <= maxShift; ++d)
        if (std::abs(d - bestShift) > 2) second = std::min(second, costs[d + maxShift]);
    float sub = 0;
    if (bestShift > -maxShift && bestShift < maxShift) {
        const double a = double(costs[bestShift + maxShift - 1]), b = double(best), c = double(costs[bestShift + maxShift + 1]);
        const double denominator = a - 2 * b + c;
        if (denominator > 0) sub = float(std::clamp(.5 * (a - c) / denominator, -.5, .5));
    }
    if (bestShift == -maxShift || bestShift == maxShift) return std::nullopt; // outside the search range
    const float confidence = second == UINT64_MAX || second == 0 ? 0.f : 1.f - float(double(best) / double(second));
    if (confidence < .15f) return std::nullopt;
    return DisparityResult{bestShift + sub, confidence};
}
}
