#include "../src/photo_exif.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>

int main(int argc, char **argv) {
    using namespace photo;
    const std::vector<std::uint8_t> end = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
    assert(png_chunk("IEND", {}) == end); // the CRC
    const PhotoInfo info{"Resident Evil 6", "RE6 Photo Mode", "Cat eye bokeh", "swirl 0.50", 85.4f, 2.8f, 6.436f, 100, 1600, -.5f};
    const auto tiff = exif_tiff(info, "2026:12:24 12:58:05", 2560, 1440);
    const auto u = [&](std::size_t at, int n) { std::uint32_t v = 0; while (n--) v = v << 8 | tiff.at(at + n); return v; };
    const auto find = [&](std::uint32_t dir, unsigned tag) -> std::uint32_t {
        for (unsigned i = 0; i < u(dir, 2); ++i) if (u(dir + 2 + i * 12, 2) == tag) return dir + 2 + i * 12;
        return 0;
    };
    const auto exif = u(find(8, 0x8769) + 8, 4);
    assert(u(u(find(exif, 0x829d) + 8, 4), 4) == 280 && u(u(find(exif, 0x9206) + 8, 4), 4) == 644 && u(find(exif, 0xa405) + 8, 2) == 85);
    assert(!strcmp(reinterpret_cast<const char *>(&tiff[u(find(8, 0x0110) + 8, 4)]), "Resident Evil 6"));
    assert(u(u(find(exif, 0x829a) + 8, 4) + 4, 4) == 100 && u(find(exif, 0x8827) + 8, 2) == 1600 && int(u(u(find(exif, 0x9204) + 8, 4), 4)) == -50);
    const auto night = camera_exposure(85, 2.8f, .03f), day = camera_exposure(24, 2.8f, .4f), stopped = camera_exposure(85, 8, .03f);
    assert(night.shutter == 100 && day.shutter == 30 && night.iso > day.iso && stopped.iso > night.iso && day.iso >= 100);
    assert(camera_exposure(5000, 22, 0).iso == 25600 && camera_exposure(5000, 22, 0).shutter == 1000);
    const auto plain = exif_tiff({"Resident Evil 6", "", "", "", 35, 0, 0, 0, 0, 0}, "2026:12:24 12:58:05", 1, 1);
    assert(plain.size() < tiff.size());
    if (argc == 3) { // photo.png out.png: a real file for other readers
        std::ifstream in(argv[1], std::ios::binary);
        std::vector<char> png((std::istreambuf_iterator<char>(in)), {});
        assert(png.size() > pngHeaderBytes && png_header(reinterpret_cast<const std::uint8_t *>(png.data())));
        const auto chunk = png_chunk("eXIf", tiff);
        png.insert(png.begin() + pngHeaderBytes, chunk.begin(), chunk.end());
        std::ofstream(argv[2], std::ios::binary).write(png.data(), std::streamsize(png.size()));
    }
    puts("photo EXIF checks passed");
}
