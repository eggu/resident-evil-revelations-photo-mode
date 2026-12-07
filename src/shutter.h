#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// A short synthesized shutter "click" as an in-memory WAV (no recorded sound): the mirror slap and the
// shutter closing, each a decaying noise burst over a low thump. 22.05 kHz, 16-bit mono, about 0.13 s.
namespace photo {
constexpr unsigned shutterRate = 22050;

// A 16-bit PCM WAV with its samples scaled by the volume (the recorded shutter, assets/). Returns an
// empty vector when the input is not a plain 16-bit PCM WAV.
inline std::vector<std::uint8_t> scaled_wav(const std::uint8_t *data, std::size_t size, int volumePercent) {
    std::vector<std::uint8_t> wav(data, data + size);
    if (size < 44 || std::memcmp(data, "RIFF", 4) || std::memcmp(data + 8, "WAVE", 4)) return {};
    std::uint16_t format = 0, bits = 0;
    for (std::size_t at = 12; at + 8 <= size;) {
        std::uint32_t length;
        std::memcpy(&length, data + at + 4, 4);
        if (!std::memcmp(data + at, "fmt ", 4) && length >= 16 && at + 24 <= size) {
            std::memcpy(&format, data + at + 8, 2);
            std::memcpy(&bits, data + at + 22, 2);
        } else if (!std::memcmp(data + at, "data", 4)) {
            if (format != 1 || bits != 16 || at + 8 + length > size) return {};
            const float gain = std::fmax(0.f, std::fmin(100.f, float(volumePercent))) / 100.f;
            for (std::size_t i = at + 8; i + 1 < at + 8 + length; i += 2) {
                std::int16_t v;
                std::memcpy(&v, &wav[i], 2);
                v = std::int16_t(std::lround(v * gain));
                std::memcpy(&wav[i], &v, 2);
            }
            return wav;
        }
        at += 8 + length + (length & 1);
    }
    return {};
}

inline std::vector<std::uint8_t> shutter_wav(int volumePercent) {
    const unsigned samples = shutterRate * 13 / 100;
    const float gain = std::fmax(0.f, std::fmin(100.f, float(volumePercent))) / 100.f;
    std::vector<std::uint8_t> wav(44 + samples * 2);
    const auto put32 = [&](std::size_t at, std::uint32_t v) { std::memcpy(&wav[at], &v, 4); };
    const auto put16 = [&](std::size_t at, std::uint16_t v) { std::memcpy(&wav[at], &v, 2); };
    std::memcpy(&wav[0], "RIFF", 4);
    put32(4, std::uint32_t(wav.size() - 8));
    std::memcpy(&wav[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 1);
    put32(24, shutterRate);
    put32(28, shutterRate * 2);
    put16(32, 2);
    put16(34, 16);
    std::memcpy(&wav[36], "data", 4);
    put32(40, samples * 2);
    std::uint32_t seed = 0x2545f491;
    for (unsigned i = 0; i < samples; ++i) {
        const float t = float(i) / shutterRate;
        float value = 0;
        for (const float start : {0.f, .055f}) {
            const float local = t - start;
            if (local < 0) continue;
            seed = seed * 1664525u + 1013904223u;
            const float noise = float(int(seed >> 9) - (1 << 22)) / float(1 << 22);
            value += noise * std::exp(-local / .004f) * .7f + std::sin(6.2831853f * 1400 * local) * std::exp(-local / .012f) * .35f;
        }
        const float clipped = std::fmax(-1.f, std::fmin(1.f, value * gain));
        put16(44 + i * 2, std::uint16_t(std::int16_t(clipped * 32000)));
    }
    return wav;
}
}
