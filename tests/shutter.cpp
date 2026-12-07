#include "../src/shutter.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int peak(const std::vector<std::uint8_t> &wav) {
    int result = 0;
    for (std::size_t i = 44; i + 1 < wav.size(); i += 2) {
        std::int16_t v;
        std::memcpy(&v, &wav[i], 2);
        result = std::max(result, std::abs(int(v)));
    }
    return result;
}

int main() {
    using namespace photo;
    const auto full = shutter_wav(100), half = shutter_wav(50), silent = shutter_wav(0);
    std::uint32_t riff, data;
    std::memcpy(&riff, &full[4], 4);
    std::memcpy(&data, &full[40], 4);
    check(!std::memcmp(full.data(), "RIFF", 4) && !std::memcmp(&full[8], "WAVEfmt ", 8) && riff == full.size() - 8 &&
              data == full.size() - 44, "the shutter sound is a well-formed PCM WAV");
    check(data / 2 > shutterRate / 10 && data / 2 < shutterRate / 5, "the click is short (0.1 to 0.2 s)");
    check(peak(full) > 20000 && peak(half) < peak(full) * 6 / 10 && peak(half) > peak(full) * 4 / 10 && peak(silent) == 0,
          "the volume scales the samples");
    check(shutter_wav(250) == full && shutter_wav(-5) == silent, "the volume is clamped to 0..100");
    std::ifstream file("assets/shutter-olympus-e1.wav", std::ios::binary);
    const std::vector<std::uint8_t> recorded{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto loud = scaled_wav(recorded.data(), recorded.size(), 100), quiet = scaled_wav(recorded.data(), recorded.size(), 25);
    std::uint16_t channels = 0, bits = 0;
    std::uint32_t rate = 0;
    if (recorded.size() > 44) {
        std::memcpy(&channels, &recorded[22], 2);
        std::memcpy(&rate, &recorded[24], 4);
        std::memcpy(&bits, &recorded[34], 2);
    }
    check(loud == recorded && channels == 1 && rate == 44100 && bits == 16 && recorded.size() < 64 * 1024,
          "the recorded shutter is a small mono 16-bit WAV played as is at full volume");
    check(peak(loud) > 20000 && peak(quiet) < peak(loud) * 3 / 10 && peak(quiet) > peak(loud) * 2 / 10,
          "the volume scales the recorded shutter");
    const std::uint8_t junk[64] = {'R', 'I', 'F', 'F'};
    check(scaled_wav(junk, sizeof junk, 50).empty() && scaled_wav(recorded.data(), 20, 50).empty(), "a malformed WAV is refused");
    std::puts("7 checks passed");
}
