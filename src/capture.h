#pragma once
#include <cstdlib>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <array>

namespace photo {
constexpr std::size_t maxCapturePixels = 12 * 1024 * 1024;

inline bool capture_size(unsigned width, unsigned height) {
    return width && height && width <= maxCapturePixels / height;
}

struct FrameExtent { unsigned width, height; };

// Windowed D3D9 can pad the surface past the engine's top-left render area.
constexpr FrameExtent scene_extent(FrameExtent surface, FrameExtent mode) {
    constexpr unsigned windowPadding = 64;
    if (mode.width && mode.height && mode.width <= surface.width && mode.height <= surface.height &&
        surface.width - mode.width <= windowPadding && surface.height - mode.height <= windowPadding)
        return mode;
    return surface;
}

enum class CaptureFrame { Idle, Arm, Read, Cancel };

inline CaptureFrame capture_frame(bool requested, bool hudSuppressed, bool gameplay, bool settled = true) {
    if (hudSuppressed) return !gameplay ? CaptureFrame::Cancel : settled ? CaptureFrame::Read : CaptureFrame::Idle;
    return requested && gameplay ? CaptureFrame::Arm : CaptureFrame::Idle;
}

// Frame order with the depth of field preview: scene -> lens accumulation -> colour grade -> UI.
// Lens samples are accumulated ungraded and the grade is applied once to their average.
inline bool grade_before_lens_sum(bool previewActive, bool lensSampling) { return !previewActive && !lensSampling; }

// A capture that interrupts the lens preview first lets the unshifted frame and motion blur settle,
// so the frozen-frame stability check sees the engine output rather than the preview.
inline unsigned arm_warmup(bool previewWasActive) { return previewWasActive ? 4 : 1; }

struct FrameDifference {
    double meanError;
    unsigned changed, large, maximum;
};

inline FrameDifference frame_difference(const std::uint8_t *first, const std::uint8_t *second, unsigned pixels) {
    std::uint64_t sum = 0;
    FrameDifference result{};
    for (unsigned i = 0; i < pixels; ++i, first += 4, second += 4) {
        unsigned peak = 0;
        for (unsigned channel = 0; channel < 3; ++channel) {
            const unsigned a = first[channel], b = second[channel];
            const unsigned delta = a > b ? a - b : b - a;
            sum += delta;
            if (delta > peak) peak = delta;
        }
        result.changed += peak != 0;
        result.large += peak > 12;
        if (peak > result.maximum) result.maximum = peak;
    }
    if (pixels) result.meanError = double(sum) / (pixels * 3.0);
    return result;
}

inline bool stable_for_aa(const FrameDifference &diff, unsigned pixels) {
    return pixels && diff.meanError <= 1.5 && double(diff.large) / pixels <= .02;
}

// A photo uses the on-screen HUD visibility. Renders that are
// combined (tiles, samples, lens) always run without the HUD; it is added back once from a native frame.
constexpr bool capture_draws_hud(bool hideHud, bool combinedRenders) { return !hideHud && !combinedRenders; }

// Mean abs RGB per cell of a 4x4 grid (row-major), to tell a local difference (HUD, overlay) from a global one.
inline std::array<double, 16> grid_errors(const std::uint8_t *a, const std::uint8_t *b, unsigned width, unsigned height) {
    std::array<double, 16> sums{};
    std::array<unsigned, 16> counts{};
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const unsigned cell = (y * 4 / height) * 4 + x * 4 / width;
            const std::size_t i = (std::size_t(y) * width + x) * 4;
            for (unsigned c = 0; c < 3; ++c) sums[cell] += a[i + c] > b[i + c] ? a[i + c] - b[i + c] : b[i + c] - a[i + c];
            ++counts[cell];
        }
    for (unsigned i = 0; i < 16; ++i) sums[i] = counts[i] ? sums[i] / (counts[i] * 3.0) : 0;
    return sums;
}

// The 1x identity render must match the native frame up to what two identical native frames already
// differ by (the frozen scene's own frame-to-frame noise): a projection error adds to that noise.
inline bool identity_matches(const FrameDifference &identity, const FrameDifference &noise, unsigned pixels) {
    if (!pixels) return false;
    const double allowed = std::max(.25, noise.meanError * 1.5 + .25);
    const double largeAllowed = std::max(.002, 1.5 * noise.large / double(pixels) + .002);
    return identity.meanError <= allowed && identity.large / double(pixels) <= largeAllowed;
}

// The HUD as a layer: native with HUD minus native without it, kept where a pixel changed by more than
// the frame noise (`threshold` on its largest channel). Returns the pixel count; an empty layer means no HUD.
inline unsigned hud_layer(const std::uint8_t *withHud, const std::uint8_t *withoutHud, unsigned pixels, int threshold,
                          std::vector<std::int16_t> &layer) {
    layer.assign(std::size_t(pixels) * 3, 0);
    unsigned kept = 0;
    for (unsigned i = 0; i < pixels; ++i) {
        int delta[3], peak = 0;
        for (unsigned c = 0; c < 3; ++c) {
            delta[c] = int(withHud[i * 4 + c]) - int(withoutHud[i * 4 + c]);
            peak = std::max(peak, std::abs(delta[c]));
        }
        if (peak <= threshold) continue;
        ++kept;
        for (unsigned c = 0; c < 3; ++c) layer[std::size_t(i) * 3 + c] = std::int16_t(delta[c]);
    }
    if (!kept) layer.clear();
    return kept;
}

// Time of a quality capture, counted the way it runs (0.13.0 log, 3440x1440: a readback takes 90 to 230 ms,
// about 35 ms per native megapixel; the PNG encode about 220 ms per output megapixel).
struct CapturePlan {
    unsigned tiles = 1, samples = 1, lensSamples = 0; // lensSamples > 0: depth of field by aperture
    double nativeMegapixels = 0, outputMegapixels = 0;
    bool hudLayer = false, diagnostics = false;
};
inline double estimate_capture_ms(const CapturePlan &p, double frameMs, double readMsPerMegapixel = 35, double encodeMsPerMegapixel = 220) {
    const double read = readMsPerMegapixel * p.nativeMegapixels;
    const bool combined = p.tiles > 1 || p.samples > 1 || p.lensSamples;
    // Arm, two frames for the stability check (both read), the identity render (2 warmup frames and a read).
    double frames = 1 + 2 + 3, reads = 3;
    if (p.hudLayer) reads += 1;
    if (combined) {
        frames += 6;  // the bloom and screen overlay probes: 2 warmup frames and a read each
        reads += 2;
        if (p.diagnostics) { frames += 8; reads += 3; } // motion blur warmup comparison
    }
    if (p.lensSamples) {
        frames += p.tiles * (2.0 * p.lensSamples + 1);
        reads += p.tiles;
    } else if (combined) {
        frames += 3.0 * p.tiles * p.samples; // 2 warmup frames and the read frame per render
        reads += p.tiles * p.samples;
    }
    return frames * frameMs + reads * read + encodeMsPerMegapixel * p.outputMegapixels;
}
// The last capture's measured time corrects the model (between half and four times).
inline double calibrated_estimate(double estimate, double lastEstimate, double lastActual) {
    if (lastEstimate <= 0 || lastActual <= 0) return estimate;
    return estimate * std::clamp(lastActual / lastEstimate, .5, 4.0);
}

struct LinearSamples {
    std::array<std::uint16_t, 256> decode{};
    std::array<std::uint8_t, 8192> encode{};

    LinearSamples() {
        for (std::size_t i = 0; i < decode.size(); ++i) {
            const double s = i / 255.0;
            const double linear = s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4);
            decode[i] = std::lround(linear * 8191);
        }
        for (std::size_t i = 0; i < encode.size(); ++i) {
            const double linear = i / 8191.0;
            const double s = linear <= .0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - .055;
            encode[i] = std::lround(s * 255);
        }
    }

    std::uint8_t add_linear(std::uint8_t value, int delta) const {
        return encode[std::size_t(std::clamp(int(decode[value]) + delta, 0, 8191))];
    }

    template<class Sum>
    void add(Sum *sum, const std::uint8_t *bgra, unsigned pixels) const {
        for (unsigned i = 0; i < pixels; ++i, sum += 3, bgra += 4)
            for (unsigned c = 0; c < 3; ++c) sum[c] += decode[bgra[c]];
    }

    template<class Sum>
    void finish(std::uint8_t *bgra, const Sum *sum, unsigned width, unsigned height, unsigned samples, bool preserveEdge) const {
        // Use the unshifted image on the one-pixel guard band.
        const unsigned edge = preserveEdge ? 1 : 0;
        for (unsigned y = edge; y + edge < height; ++y)
            for (unsigned x = edge; x + edge < width; ++x) {
                const auto offset = std::size_t(y) * width + x;
                for (unsigned c = 0; c < 3; ++c)
                    bgra[offset * 4 + c] = encode[(sum[offset * 3 + c] + samples / 2) / samples];
            }
    }
};

inline void bgr_row(std::uint8_t *out, const std::uint8_t *in, unsigned width) {
    for (unsigned x = 0; x < width; ++x, out += 3, in += 4) {
        out[0] = in[0];
        out[1] = in[1];
        out[2] = in[2];
    }
}
}
