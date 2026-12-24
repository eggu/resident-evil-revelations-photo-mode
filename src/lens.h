#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>

// Depth of field by aperture accumulation: every sample moves the eye across the lens disk and
// shears the projection so the focus plane stays on the same pixels (a thin lens, PBRT 4ed 5.2).
namespace photo {
// Bokeh: the shape of the lens opening the lens samples cover (after Lightroom's Lens Blur bokeh choices).
// Circle; Bubble (brighter rim); Blades (polygon of 5 to 9 blades, rotated, rounded 0 sharp to 1 circle); CatEye
// (circle clipped toward the frame edges). Squeeze 1..2 stretches it vertically like an anamorphic lens.
// Smooth (bright centre, apodization), Onion (concentric rings), Star (points from the blade count, valley depth from
// the roundness) and Heart follow the same idea. squeezeAngle turns the anamorphic stretch (0 vertical). fringe
// -1..1 colours the bokeh rim magenta or green; swirl 0..1 stretches the bokeh around the frame centre toward the edges.
// CatEye (3, formerly the ring): a circle the accumulation clips toward the frame edges into the lens-shaped
// opening of optical vignetting.
enum class Bokeh { Circle, Bubble, Blades, CatEye, Smooth, Onion, Star, Heart };
struct BokehSettings {
    int shape = 0, blades = 5;
    float rotation = 0, roundness = 0, squeeze = 1, squeezeAngle = 0, fringe = 0, swirl = 0; // angles in degrees
    float highlight = 0; // 0..1 highlight boost (highlight_gain)
    bool operator==(const BokehSettings &o) const {
        return shape == o.shape && blades == o.blades && rotation == o.rotation && roundness == o.roundness && squeeze == o.squeeze &&
               squeezeAngle == o.squeezeAngle && fringe == o.fringe && swirl == o.swirl && highlight == o.highlight;
    }
    bool operator!=(const BokehSettings &o) const { return !(*this == o); }
};

struct DofSettings {
    bool enabled = false;
    float focus = 400;      // engine units (about centimetres) along the view axis
    float fNumber = 2.8f;   // photographic f-number: smaller blurs more
    float boost = 4;        // blur multiplier over the physical lens (RE5 sets are small and soft)
    int focusMode = 2;      // FocusMode: manual, one-shot AF, tracking
    int trackPoint = 0;     // TrackPoint
    int method = 0;         // DofMethod: [DOF] Method
    BokehSettings bokeh;    // lens samples only
};
// Auto: the engine filter where the scene has one, lens accumulation elsewhere. Engine: always the engine's uDOFFilter
// (real time; blurs only where a filter exists). Aperture: always lens accumulation (frozen photos).
enum class DofMethod { Auto, Engine, Aperture };

// Engine uDOFFilter strength from the photo lens: k = 1 at f/2.8 x4. The blur limits (0..1) saturate there and the
// aperture field (+0x4c, which scales the circle of confusion; cutscenes use 1 to 5.3) keeps growing.
// The blur radius comes from the pass count (+0x20, loop 0x464ac4..0x464d8a) and blur size (+0x40); a filter the
// game makes outside cutscenes keeps 1 and 1, so the photo lens sets them too.
struct EngineDofStrength { float limit, aperture; int passes; float blurSize; };
inline EngineDofStrength engine_dof_strength(float fNumber, float boost) {
    const float k = 2.8f / fNumber * boost / 4.f;
    return {std::clamp(k, .2f, 1.f), std::clamp(k * 4.f, .25f, 16.f), std::clamp(int(std::lround(1 + 2 * k)), 1, 6),
            std::clamp(2 * k, 1.f, 8.f)};
}

constexpr float minFocus = 20, maxFocus = 30000;
constexpr float minFNumber = .5f, maxFNumber = 22, maxBoost = 16;
constexpr unsigned minLensSamples = 12, maxLensSamples = 1024;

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

// Where the engine blur reaches its full strength (its near/far fields, view distances). The draw projects them to
// depth (0x46445c..0x464528) and ramps the blur linearly in depth, which is linear in 1 / distance: the same curve as
// the thin-lens circle of confusion |1/focus - 1/distance|. Far at (nearly) infinity makes the ramp exactly that
// curve with the background at full strength; near at focus / 2 is where the circle is as large as the background's.
// The aperture only scales the strength (engine_dof_strength). Cutscenes use far 50000 too.
struct EngineDofRange { float nearDistance, farDistance; };
inline EngineDofRange engine_dof_range(float focus) {
    return {std::max(1.f, focus * .5f), std::max(50000.f, focus * 20)};
}

// Circle of confusion in pixels on a width-pixel image for a point at clip W `distance`
// (<= 0: infinity) with the lens focused at `focus`.
inline float coc_pixels(float radius, float p00, unsigned width, float focus, float distance) {
    const float inverse = distance > 0 ? 1.f / distance : 0.f;
    return 2.f * radius * std::fabs(p00) * (width * .5f) * std::fabs(1.f / focus - inverse);
}

// Each lens sample draws one copy of a highlight; the copies spread over the blur disc about
// 0.886 * diameter / sqrt(samples) apart. The count fills the disc to about 8 px between copies so a point light
// reads as one disc, not a cluster of dots. Small blurs need an outline more than density: 18 samples of a circle look
// like a heart (notch above, one point below) whatever the shape, so they get 4 per pixel of diameter up to 48.
constexpr float lensCopySpacing = 8, lensOutlineSamples = 48;
inline float lens_copy_spacing(float cocPixels, unsigned samples) {
    return .886f * cocPixels / std::sqrt(float(std::max(samples, 1u)));
}
inline unsigned lens_samples_for(float cocPixels) {
    const float filled = .785f * (cocPixels / lensCopySpacing) * (cocPixels / lensCopySpacing);
    const float wanted = std::ceil(std::max({cocPixels * .5f, filled, std::min(cocPixels * 4, lensOutlineSamples)}));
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
    if (dof.method == int(DofMethod::Engine)) return DofMode::Native;
    if (dof.method == int(DofMethod::Aperture)) return DofMode::Aperture;
    return nativeReady ? DofMode::Native : DofMode::Aperture;
}

// rim: 0 lens centre .. 1 edge of the opening; u: the sample on the unit disc before the shape (the swirl's and cat
// eye's acceptance); swirl samples outside the shape have |u| 1..reach.
struct LensSample { float x, y, jitterX, jitterY, rim = 0, ux = 0, uy = 0; };

// The swirl samples a wider opening (up to 1.8x): the frame centre keeps the unit disc, the edges accept a band
// stretched around the centre past the normal disc (the rotating background of swirly lenses).
inline float swirl_reach(float swirl) { return 1 + .8f * std::clamp(swirl, 0.f, 1.f); }

// Distance from the centre to the edge of a bladed opening at `angle` (1 at the blade corners).
inline float blade_radius(float angle, const BokehSettings &b) {
    constexpr float pi = 3.14159265f;
    const int n = std::clamp(b.blades, 5, 9);
    const float segment = 2 * pi / n;
    float a = std::fmod(angle - b.rotation * pi / 180, segment);
    if (a < 0) a += segment;
    const float polygon = std::cos(pi / n) / std::cos(a - segment / 2);
    return polygon + (1 - polygon) * std::clamp(b.roundness, 0.f, 1.f);
}

// A star with points where the blades would have corners; the valleys sit at 0.45 (depth 0) down to 0.25 (depth 1). The
// depth shares the blades' roundness setting, so no value may turn the star into a circle.
inline float star_radius(float angle, const BokehSettings &b) {
    constexpr float pi = 3.14159265f;
    const int n = std::clamp(b.blades, 5, 9);
    const float segment = 2 * pi / n, half = segment / 2;
    float a = std::fmod(angle - b.rotation * pi / 180, segment);
    if (a < 0) a += segment;
    const float valley = .45f - .2f * std::clamp(b.roundness, 0.f, 1.f);
    return valley + (1 - valley) * std::fabs(a - half) / half;
}

// Polar outline of the classic heart curve (x = 16 sin^3 t, y = 13 cos t - 5 cos 2t - 2 cos 3t - cos 4t) seen from
// the origin, normalised to its farthest point; angle 0 points right, pi/2 up (the notch).
inline float heart_radius(float angle) {
    constexpr float pi = 3.14159265f;
    constexpr int bins = 360;
    static const auto table = [] {
        std::array<float, bins> r{};
        for (int i = 0; i < 4000; ++i) {
            const float t = i * 2 * pi / 4000, s = std::sin(t);
            const float x = 16 * s * s * s, y = 13 * std::cos(t) - 5 * std::cos(2 * t) - 2 * std::cos(3 * t) - std::cos(4 * t);
            const int bin = int(std::floor((std::atan2(y, x) + pi) / (2 * pi) * bins)) % bins;
            r[bin] = std::max(r[bin], std::sqrt(x * x + y * y));
        }
        float top = 0;
        for (float v : r) top = std::max(top, v);
        for (float &v : r) v /= top;
        return r;
    }();
    const float position = (angle + pi) / (2 * pi) * bins;
    const int bin = ((int(std::floor(position)) % bins) + bins) % bins;
    return table[bin];
}

// Golden-angle spiral over the lens opening plus an R2 sub-pixel jitter in [-0.5, 0.5). The circle (and cat eye)
// covers the disk evenly; the bubble crowds toward the rim (r = u^0.25), smooth toward the centre (u^0.8), the onion
// pulls samples onto four rings; blades, star and heart scale the radius to their outline.
inline LensSample shape_sample(unsigned index, unsigned count, float radius, const BokehSettings &b) {
    constexpr float pi = 3.14159265f;
    const float u = (index + .5f) / count, angle = index * 2.39996323f;
    const Bokeh shape = Bokeh(b.shape);
    float r = shape == Bokeh::Bubble ? std::pow(u, .25f) : shape == Bokeh::Smooth ? std::pow(u, .8f)
            : std::sqrt(u);
    if (shape == Bokeh::Onion) r += (std::round(r * 4) / 4 - r) * .6f;
    const float rim = r;
    if (shape == Bokeh::Blades) r *= blade_radius(angle, b);
    if (shape == Bokeh::Star) r *= star_radius(angle, b);
    if (shape == Bokeh::Heart) r *= heart_radius(angle - b.rotation * pi / 180); // upright in the photo (seen in game)
    float x = r * std::cos(angle), y = r * std::sin(angle);
    const float squeeze = std::sqrt(std::clamp(b.squeeze, 1.f, 2.f));
    if (squeeze > 1.0001f) {
        const float t = b.squeezeAngle * pi / 180, c = std::cos(t), s = std::sin(t);
        const float across = (x * c + y * s) / squeeze, along = (-x * s + y * c) * squeeze; // stretch along the turned vertical
        x = across * c - along * s;
        y = across * s + along * c;
    }
    const auto frac = [](double v) { return float(v - std::floor(v)); };
    return {radius * x, radius * y, frac(.5 + index * .7548776662) - .5f, frac(.5 + index * .5698402910) - .5f,
            rim, rim * std::cos(angle), rim * std::sin(angle)};
}

// With swirl the first count / reach^2 samples are the bokeh shape (the frame centre uses exactly these) and the rest
// spread evenly over the ring 1..reach outside it (only the stretched arcs at the frame edges use them).
inline unsigned swirl_base_samples(unsigned count, float swirl) {
    const float reach = swirl_reach(swirl);
    return std::clamp(unsigned(std::lround(count / (reach * reach))), 1u, std::max(count, 1u));
}
inline LensSample lens_sample(unsigned index, unsigned count, float radius, const BokehSettings &b = {}) {
    const unsigned base = b.swirl > 0 ? swirl_base_samples(count, b.swirl) : count;
    if (index < base) {
        LensSample s = shape_sample(index, base, radius, b);
        const auto frac = [](double v) { return float(v - std::floor(v)); };
        s.jitterX = frac(.5 + index * .7548776662) - .5f, s.jitterY = frac(.5 + index * .5698402910) - .5f;
        return s;
    }
    const float reach = swirl_reach(b.swirl), j = float(index - base), n = float(count - base);
    const float r = std::sqrt(1 + (reach * reach - 1) * (j + .5f) / n), angle = j * 2.39996323f;
    const auto frac = [](double v) { return float(v - std::floor(v)); };
    const float x = r * std::cos(angle), y = r * std::sin(angle);
    return {radius * x, radius * y, frac(.5 + index * .7548776662) - .5f, frac(.5 + index * .5698402910) - .5f, 1, x, y};
}

// Highlight boost: each lens sample is brightened by 1 / (1 - s L) (L its linear luminance, s = 0.95 * highlight, so
// white up to 20x) before the sum and the average is mapped back by 1 / (1 + s L'). The pair are inverses, so a pixel
// that is the same in every sample (in focus) keeps its value, while blurred highlights outweigh the dark around them
// and their bokeh stays bright. These mirror the accumulation shaders.
inline float highlight_strength(float highlight) { return .95f * std::clamp(highlight, 0.f, 1.f); }
inline float highlight_expand(float luminance, float s) { return 1 / (1 - s * luminance); }
inline float highlight_compress(float luminance, float s) { return 1 / (1 + s * luminance); }

// Colour fringe weights of a lens sample at `rim` (0 centre .. 1 edge): green edges drop red and blue at the rim,
// magenta edges drop green, over the outer 15 % of the opening at full strength.
// Mirrors the accumulation shader, which takes the rim of each pixel's own bokeh and divides by the kept weight.
struct ChannelWeights { float r, g, b; };
inline float fringe_limit(float fringe) { return 1 - .15f * std::min(std::fabs(fringe), 1.f); }
inline ChannelWeights fringe_weights(float rim, float fringe) {
    if (fringe == 0) return {1, 1, 1};
    const float limit = fringe_limit(fringe);
    const float kept = std::clamp((limit + .03f - rim) / .06f, 0.f, 1.f);
    return fringe > 0 ? ChannelWeights{kept, 1, kept} : ChannelWeights{1, kept, 1};
}

// Weighted fast photos: one game frame is rendered shifted by half a picture, and `change` is how far each following
// picture is from the one before it all. Returns the shifted picture, or -1 when none stands out.
inline int marked_picture(const float *change, int count) {
    const int top = int(std::max_element(change, change + count) - change);
    float second = 0;
    for (int i = 0; i < count; ++i)
        if (i != top) second = std::max(second, change[i]);
    return change[top] > 1 && change[top] > 2 * second ? top : -1;
}

// The weights depend on the sample itself: its frame must be known. Otherwise any run of consecutive frames that holds each
// sample once gives the same average, whatever the renderer's delay.
inline bool sample_weighted(const BokehSettings &b) {
    return b.swirl > 0 || b.fringe != 0 || Bokeh(b.shape) == Bokeh::CatEye;
}
// The order a fast photo renders weighted samples in: neighbours on the lens follow each other (a Hilbert curve), so a
// picture weighed as the sample before or after its own gets nearly the same weight.
inline std::vector<std::uint16_t> lens_path(unsigned count, const BokehSettings &b) {
    constexpr unsigned side = 256;
    const float reach = swirl_reach(b.swirl) * 1.0001f;
    std::vector<std::pair<unsigned, std::uint16_t>> keys(count);
    for (unsigned i = 0; i < count; ++i) {
        const auto s = lens_sample(i, count, 1, b);
        const auto cell = [&](float v) { return std::min(unsigned(std::max(v / reach + 1, 0.f) * side / 2), side - 1); };
        unsigned x = cell(s.ux), y = cell(s.uy), key = 0;
        for (unsigned bit = side / 2; bit; bit /= 2) {
            const bool right = x & bit, up = y & bit;
            key += bit * bit * ((right ? 3 : 0) ^ (up ? 1 : 0));
            if (!up) {
                if (right) x = side - 1 - x, y = side - 1 - y;
                std::swap(x, y);
            }
        }
        keys[i] = {key, std::uint16_t(i)};
    }
    std::sort(keys.begin(), keys.end());
    std::vector<std::uint16_t> path(count);
    for (unsigned i = 0; i < count; ++i) path[i] = keys[i].second;
    return path;
}
constexpr unsigned lensAntialiasSamples = 32; // enough positions inside a pixel to replace a 2x downsample
// `ticks` game frames passed between the first and the last of `samples` pictures: one each, give or take the thread phase.
inline bool sample_run_complete(unsigned samples, unsigned ticks) { return ticks + 2 >= samples && ticks <= samples; }

// Shaped bokeh needs more samples for clean edges; the swirl samples a wider opening that each pixel only partly uses.
inline unsigned bokeh_samples(unsigned samples, const BokehSettings &b) {
    const bool shaped = Bokeh(b.shape) != Bokeh::Circle || b.squeeze > 1.01f;
    float scale = shaped ? 1.5f : 1.f;
    const float reach = swirl_reach(b.swirl);
    scale *= reach * reach; // the frame centre keeps only the unit disc of the wider opening
    return std::min(unsigned(samples * scale), maxLensSamples);
}
// Samples of a photo. High quality puts the copies of a point three pixels apart, so a large bokeh has no dots; blurs
// that the fast count already fills keep it.
constexpr float highQualitySpacing = 3;
inline unsigned photo_lens_samples(float cocPixels, const BokehSettings &b, bool highQuality) {
    const unsigned fast = bokeh_samples(lens_samples_for(cocPixels), b);
    if (!highQuality) return fast;
    const float across = cocPixels / highQualitySpacing, reach = swirl_reach(b.swirl);
    return std::max(fast, unsigned(std::min(.785f * across * across * reach * reach, float(maxLensSamples))));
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
