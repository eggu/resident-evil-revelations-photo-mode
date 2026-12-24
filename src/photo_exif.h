#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Camera data of a photo as EXIF (TIFF, little endian) in a PNG eXIf chunk. A game has no shutter speed or ISO: they are
// the ones a photographer would need for the picture's lens and brightness (camera_exposure).
namespace photo {
struct PhotoInfo {
    std::string camera, software, lens, description;
    float focal35 = 0;                  // mm on a 36 mm wide frame
    float fNumber = 0, subjectMetres = 0; // 0: no depth of field
    unsigned shutter = 0, iso = 0;        // 1 / seconds
    float exposureBias = 0;               // stops
};

// The shutter is the slowest that is safe by hand (1 / focal length, on the usual third-stop scale); the ISO then exposes
// a scene of `brightness` (mean linear luminance of the picture; mid grey 0.18 stands for a lit interior, EV 8).
struct Exposure { unsigned shutter, iso; };
inline Exposure camera_exposure(float focal35, float fNumber, float brightness) {
    static constexpr unsigned shutters[] = {30, 40, 50, 60, 80, 100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000};
    static constexpr unsigned isos[] = {100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500, 3200, 4000,
                                        5000, 6400, 8000, 10000, 12800, 16000, 20000, 25600};
    unsigned shutter = shutters[0];
    for (const unsigned s : shutters)
        if (shutter < focal35) shutter = s;
    const float scene = 8 + std::log2(std::clamp(brightness, .001f, 1.f) / .18f);
    const float wanted = 100 * std::exp2(std::log2(fNumber * fNumber * shutter) - scene);
    unsigned iso = isos[0];
    for (const unsigned i : isos)
        if (std::fabs(std::log2(i / wanted)) < std::fabs(std::log2(iso / wanted))) iso = i;
    return {shutter, iso};
}

class ExifDirectory {
public:
    void text(std::uint16_t tag, const std::string &value) {
        if (!value.empty()) add(tag, 2, std::uint32_t(value.size() + 1), std::vector<std::uint8_t>(value.c_str(), value.c_str() + value.size() + 1));
    }
    void bytes(std::uint16_t tag, const std::string &value) { add(tag, 7, std::uint32_t(value.size()), {value.begin(), value.end()}); }
    void number(std::uint16_t tag, std::uint32_t value) { add(tag, 4, 1, little(value)); }
    void small(std::uint16_t tag, std::uint16_t value) { add(tag, 3, 1, {std::uint8_t(value), std::uint8_t(value >> 8)}); }
    void fraction(std::uint16_t tag, std::uint32_t top, std::uint32_t bottom, bool isSigned = false) {
        auto data = little(top);
        const auto divisor = little(bottom);
        data.insert(data.end(), divisor.begin(), divisor.end());
        add(tag, isSigned ? 10 : 5, 1, data);
    }
    void rational(std::uint16_t tag, float value) {
        fraction(tag, std::uint32_t(std::lround(std::clamp(value, 0.f, 4e6f) * 100)), 100);
    }
    std::uint32_t size() const {
        std::size_t total = 6 + entries.size() * 12;
        for (const auto &e : entries) total += e.data.size() > 4 ? (e.data.size() + 1) / 2 * 2 : 0;
        return std::uint32_t(total);
    }
    // The directory and, after it, the values longer than four bytes; `at` is its offset in the TIFF.
    void write(std::vector<std::uint8_t> &out, std::uint32_t at) {
        std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.tag < b.tag; });
        std::vector<std::uint8_t> values;
        const auto put = [&](std::uint32_t v, int count) { for (int i = 0; i < count; ++i) out.push_back(std::uint8_t(v >> 8 * i)); };
        put(std::uint32_t(entries.size()), 2);
        const std::uint32_t valuesAt = at + 6 + std::uint32_t(entries.size()) * 12;
        for (const auto &e : entries) {
            put(e.tag, 2), put(e.type, 2), put(e.count, 4);
            if (e.data.size() > 4) {
                put(valuesAt + std::uint32_t(values.size()), 4);
                values.insert(values.end(), e.data.begin(), e.data.end());
                if (values.size() & 1) values.push_back(0);
            } else for (std::size_t i = 0; i < 4; ++i) out.push_back(i < e.data.size() ? e.data[i] : 0);
        }
        put(0, 4); // no next directory
        out.insert(out.end(), values.begin(), values.end());
    }
private:
    struct Entry { std::uint16_t tag, type; std::uint32_t count; std::vector<std::uint8_t> data; };
    std::vector<Entry> entries;
    static std::vector<std::uint8_t> little(std::uint32_t v) { return {std::uint8_t(v), std::uint8_t(v >> 8), std::uint8_t(v >> 16), std::uint8_t(v >> 24)}; }
    void add(std::uint16_t tag, std::uint16_t type, std::uint32_t count, std::vector<std::uint8_t> data) { entries.push_back({tag, type, count, std::move(data)}); }
};

// `taken`: "YYYY:MM:DD HH:MM:SS" local time.
inline std::vector<std::uint8_t> exif_tiff(const PhotoInfo &info, const std::string &taken, unsigned width, unsigned height) {
    ExifDirectory main, exif;
    main.text(0x010e, info.description);
    main.text(0x010f, info.camera); // make
    main.text(0x0110, info.camera); // model: Windows and macOS show either one
    main.text(0x0131, info.software);
    main.text(0x0132, taken);
    main.number(0x8769, 0); // sized first, the offset follows below
    exif.bytes(0x9000, "0232");
    exif.text(0x9003, taken);
    exif.text(0x9004, taken);
    if (info.fNumber > 0) exif.rational(0x829d, info.fNumber);
    if (info.shutter) exif.fraction(0x829a, 1, info.shutter);
    if (info.iso) exif.small(0x8827, std::uint16_t(info.iso));
    exif.fraction(0x9204, std::uint32_t(std::int32_t(std::lround(info.exposureBias * 100))), 100, true);
    if (info.subjectMetres > 0) exif.rational(0x9206, info.subjectMetres);
    if (info.focal35 > 0) {
        exif.rational(0x920a, info.focal35);
        exif.small(0xa405, std::uint16_t(std::clamp(std::lround(info.focal35), 1l, 65535l)));
    }
    exif.small(0xa001, 1); // sRGB
    exif.number(0xa002, width);
    exif.number(0xa003, height);
    exif.text(0xa434, info.lens);
    std::vector<std::uint8_t> tiff = {'I', 'I', 42, 0, 8, 0, 0, 0};
    const std::uint32_t exifAt = 8 + main.size();
    main.write(tiff, 8);
    for (std::size_t entry = 10; entry + 12 <= tiff.size(); entry += 12)
        if (tiff[entry] == 0x69 && tiff[entry + 1] == 0x87) {
            for (int i = 0; i < 4; ++i) tiff[entry + 8 + i] = std::uint8_t(exifAt >> 8 * i);
            break;
        }
    exif.write(tiff, exifAt);
    return tiff;
}

inline std::vector<std::uint8_t> png_chunk(const char (&type)[5], const std::vector<std::uint8_t> &data) {
    std::vector<std::uint8_t> chunk;
    const auto put = [&](std::uint32_t v) { for (int i = 24; i >= 0; i -= 8) chunk.push_back(std::uint8_t(v >> i)); };
    put(std::uint32_t(data.size()));
    chunk.insert(chunk.end(), type, type + 4);
    chunk.insert(chunk.end(), data.begin(), data.end());
    std::uint32_t crc = ~0u;
    for (std::size_t i = 4; i < chunk.size(); ++i) {
        crc ^= chunk[i];
        for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    put(~crc);
    return chunk;
}
// The EXIF chunk follows the PNG signature and header chunk: macOS ignores it after the image data.
constexpr std::size_t pngHeaderBytes = 33;
inline bool png_header(const std::uint8_t *bytes) {
    static constexpr std::uint8_t start[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    return std::equal(start, start + sizeof start, bytes);
}
}
