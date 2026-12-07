#pragma once
#include <algorithm>

namespace photo {
// Carried over from RE5 Photo Mode for the shared Grade type. The RE Revelations port does not write
// any engine tone or bloom fields; the RE5 addresses below describe that game only.
// Mirror of the native adaptation step at 0x00488f13: the current luminance moves toward the
// metered target by the dark sensitivity when the target is brighter, otherwise by the bright
// sensitivity, then clamps to [min, max]. Zero sensitivities therefore hold the exposure.
inline float adapt_luminance(float current, float target, float bright, float dark, float minimum, float maximum) {
    const float next = current + (target - current) * (target > current ? dark : bright);
    return std::min(std::max(next, minimum), maximum);
}

struct ToneSensitivity { float bright, dark; };
constexpr ToneSensitivity heldExposure{0, 0};

struct BloomColor { float r, g, b; };
constexpr BloomColor bloomDisabled{0, 0, 0};

// uBloomFilter fields written by the photo mode: colour 0x50-0x58 (the shader constant read at
// 0x00486f6a), spread 0x40 and threshold 0x44 (labels from the engine log and the
// uColorCorrectFilter::Corrector property table; the meaning of 0x40/0x44 is not measured in game).
struct BloomValues { float r, g, b, spread, threshold; };
// The user's bloom: multipliers of the engine's own values, so every area keeps its look at 1.
struct BloomUser { bool on; float intensity, threshold, spread, tint; };
// Ranges (provisional until measured in game): at most 3x brighter / 4x the spread or threshold
// either way around the engine value, plus absolute caps in case an area ships extreme values.
constexpr float maxBloomIntensity = 3, minBloomScale = .25f, maxBloomScale = 4;
constexpr float maxBloomColor = 4, maxBloomSpread = 64, maxBloomThreshold = 16;

inline BloomUser clamped(BloomUser u) {
    u.intensity = std::clamp(u.intensity, 0.f, maxBloomIntensity);
    u.threshold = std::clamp(u.threshold, minBloomScale, maxBloomScale);
    u.spread = std::clamp(u.spread, minBloomScale, maxBloomScale);
    u.tint = std::clamp(u.tint, -1.f, 1.f);
    return u;
}

// The one decision for the bloom fields: the engine's values, the user's on top of them, and the
// tile capture's colour-off lock over both (tiles get the bloom back as a native layer).
inline BloomValues bloom_target(const BloomValues &original, const BloomUser &user, bool lockedOff) {
    BloomValues v = original;
    if (user.on) {
        const auto u = clamped(user);
        const float warm = 1 + .25f * u.tint, cool = 1 - .25f * u.tint;
        v.r = std::clamp(original.r * u.intensity * warm, 0.f, maxBloomColor);
        v.g = std::clamp(original.g * u.intensity, 0.f, maxBloomColor);
        v.b = std::clamp(original.b * u.intensity * cool, 0.f, maxBloomColor);
        v.spread = std::clamp(original.spread * u.spread, 0.f, maxBloomSpread);
        v.threshold = std::clamp(original.threshold * u.threshold, 0.f, maxBloomThreshold);
    }
    if (lockedOff) v.r = v.g = v.b = bloomDisabled.r;
    return v;
}

// Fields the engine rewrote since our last write are its new values; the others stay as they were,
// so a partial engine write never turns our scaled value into the "original".
inline BloomValues bloom_engine_changes(const BloomValues &original, const BloomValues &written, const BloomValues &current) {
    const auto pick = [](float o, float w, float c) { return c != w ? c : o; };
    return {pick(original.r, written.r, current.r), pick(original.g, written.g, current.g), pick(original.b, written.b, current.b),
            pick(original.spread, written.spread, current.spread), pick(original.threshold, written.threshold, current.threshold)};
}
}
