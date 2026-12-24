#pragma once
#include <cstring>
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

// Pillarbox of a frame (BGRA): cutscenes render at most 40:17 (2.35:1), leaving equal bars at both sides of a wider
// screen (26 px each on 3440x1440) that every tile would repeat at its own edges. The bars are black, or one flat dark
// colour once the colour grade has run over the frame (0.22.55: lifted blacks hid them from an exact-zero test).
// Returns the bar width when both sides have 2..width/8 columns of that one flat colour (every channel within 3 of
// the corner pixel in every sampled row, 48 or darker) and the next column is not the same flat colour, else 0.
inline unsigned pillarbox_width(const std::uint8_t *bgra, unsigned width, unsigned height) {
    if (!bgra || width < 64 || height < 8) return 0;
    const auto *corner = bgra;
    if (corner[0] > 48 || corner[1] > 48 || corner[2] > 48) return 0;
    const auto near_bar = [&](const std::uint8_t *p) {
        for (unsigned c = 0; c < 3; ++c)
            if ((p[c] > corner[c] ? p[c] - corner[c] : corner[c] - p[c]) > 3) return false;
        return true;
    };
    const auto column_bar = [&](unsigned x) {
        for (unsigned y = 0; y < height; y += 4)
            if (!near_bar(bgra + (std::size_t(y) * width + x) * 4)) return false;
        return true;
    };
    unsigned left = 0, right = 0;
    while (left < width / 8 && column_bar(left)) ++left;
    while (right < width / 8 && column_bar(width - 1 - right)) ++right;
    if (left < 2 || left >= width / 8 || (left > right ? left - right : right - left) > 1) return 0;
    return std::min(left, right);
}

// Cutscenes render at most 40:17: on a wider screen the bars are half the extra width (26 px on 3440x1440).
inline unsigned cutscene_pillarbox(unsigned width, unsigned height) {
    const unsigned rendered = unsigned((std::uint64_t(height) * 40 + 8) / 17);
    return width > rendered + 2 ? (width - rendered) / 2 : 0;
}

// Mean of the outermost columns (BGRA, both sides), to confirm that computed bars are really dark.
inline double edge_columns_mean(const std::uint8_t *bgra, unsigned width, unsigned height) {
    if (!bgra || !width || !height) return 255;
    double sum = 0;
    unsigned n = 0;
    for (unsigned y = 0; y < height; y += 4)
        for (unsigned x : {0u, width - 1}) {
            const auto *p = bgra + (std::size_t(y) * width + x) * 4;
            sum += (p[0] + p[1] + p[2]) / 3.0;
            ++n;
        }
    return sum / n;
}

// The first thin band (1..8 rows) of full-width pure black rows with picture above and below: start row and count.
inline bool find_black_band(const std::uint8_t *bgra, unsigned width, unsigned height, unsigned &start, unsigned &count) {
    if (!bgra || width < 16 || height < 16) return false;
    const auto row_black = [&](unsigned y) {
        const auto *row = bgra + std::size_t(y) * width * 4;
        for (unsigned x = 0; x < width; ++x)
            if (row[x * 4] || row[x * 4 + 1] || row[x * 4 + 2]) return false;
        return true;
    };
    for (unsigned y = 1; y + 1 < height; ++y) {
        if (!row_black(y) || row_black(y - 1)) continue;
        unsigned end = y;
        while (end < height && end - y < 9 && row_black(end)) ++end;
        if (end < height && end - y <= 8) {
            start = y, count = end - y;
            return true;
        }
        y = end;
    }
    return false;
}

// A thin band of rows that are pure black across the whole width with picture above and below (the 6-row line a
// widened cutscene left at its old area height, 0.22.61): each such band of 1..8 rows is filled by blending the
// rows around it. Returns the number of rows filled.
inline unsigned fill_black_bands(std::uint8_t *bgra, unsigned width, unsigned height) {
    if (!bgra || width < 16 || height < 16) return 0;
    const auto row_black = [&](unsigned y) {
        const auto *row = bgra + std::size_t(y) * width * 4;
        for (unsigned x = 0; x < width; ++x)
            if (row[x * 4] || row[x * 4 + 1] || row[x * 4 + 2]) return false;
        return true;
    };
    unsigned filled = 0;
    for (unsigned y = 1; y + 1 < height; ++y) {
        if (!row_black(y) || row_black(y - 1)) continue;
        unsigned end = y;
        while (end < height && end - y < 9 && row_black(end)) ++end;
        if (end >= height || end - y > 8) { y = end; continue; }
        const auto *above = bgra + std::size_t(y - 1) * width * 4, *below = bgra + std::size_t(end) * width * 4;
        for (unsigned r = y; r < end; ++r) {
            const float t = float(r - y + 1) / float(end - y + 1);
            auto *row = bgra + std::size_t(r) * width * 4;
            for (unsigned i = 0; i < width * 4; ++i)
                row[i] = std::uint8_t(std::lround(above[i] + (below[i] - above[i]) * t));
        }
        filled += end - y;
        y = end;
    }
    return filled;
}

// The frame without `bar` columns at both sides.
inline void crop_columns(std::vector<std::uint8_t> &bgra, unsigned &width, unsigned height, unsigned bar) {
    if (!bar || 2 * bar >= width || bgra.size() < std::size_t(width) * height * 4) return;
    const unsigned inner = width - 2 * bar;
    for (unsigned y = 0; y < height; ++y)
        std::memmove(bgra.data() + std::size_t(y) * inner * 4, bgra.data() + (std::size_t(y) * width + bar) * 4, std::size_t(inner) * 4);
    bgra.resize(std::size_t(inner) * height * 4);
    width = inner;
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
    return pixels && diff.meanError <= 2 && double(diff.large) / pixels <= .03;
}

// Frame noise (a cutscene's TV noise filter, film grain): small differences spread over the whole frame. The combined
// renders average it away, so it is accepted up to a mean of 8 with no 4x4 cell above 12 and up to 8 % of pixels
// changed by more than 12; a moving object or character shows as a few cells far above the rest and is still refused.
inline bool frame_noise_only(const FrameDifference &diff, unsigned pixels, const std::array<double, 16> &cells) {
    if (!pixels || diff.meanError > 8 || double(diff.large) / pixels > .08) return false;
    for (double cell : cells)
        if (cell > 12) return false;
    return true;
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
    // Twice the two-frame noise: in a cutscene with TV noise two noisy frames differ by 0.7 to 1.1 in one probe and
    // 1.4 to 1.9 in the next (0.22.48/0.22.50 logs), while a projection error stays far above.
    const double allowed = std::max(.5, noise.meanError * 2.5 + .5);
    // Sparkling noise (a cutscene's TV noise) changes how many pixels jump by more than 12 from one frame to the
    // next (0.2 % to 3.6 % in the logs): a noisy scene accepts up to the 8 % of frame_noise_only.
    const double noisyScene = noise.meanError > 1 ? .08 : 0;
    const double largeAllowed = std::max({.004, 2 * noise.large / double(pixels) + .004, noisyScene});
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
    unsigned tiles = 1, samples = 1, lensSamples = 0, lensFrames = 2; // lensSamples > 0: depth of field by aperture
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
        frames += p.tiles * (double(p.lensFrames) * p.lensSamples + 1);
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
