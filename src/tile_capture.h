#pragma once
#include <atomic>
#include <string>
#include "capture_dx9.h"
#include "tile_math.h"
#include "grading.h"
#include "glow.h"

namespace photo {
enum class TileFallback { None, Overlap, Identity, Projection };

class TileCapture {
public:
    TileLayout layout;
    const unsigned width, height, samples;  // render (native) size and samples per tile
    const bool downsample;
    const TileSettings settings;
    const std::wstring tag;                  // aspect tag for the file name
    const ULONGLONG started = GetTickCount64();
    std::atomic<bool> cancel{};
    std::atomic<unsigned> rows{};
    std::atomic<HRESULT> result{S_FALSE};
    Image reference;
    std::vector<std::int16_t> bloomLayer; // native-resolution bloom (on minus off), 13-bit linear units
    PlaneLayer plane;                     // screen-space overlay refitted from native frames
    std::vector<std::int16_t> hudLayer;   // game HUD (native with it minus without it), added last
    std::wstring file;
    std::atomic<TileFallback> fallback{};
    // When set, a rejected seam ends with result E_PENDING instead of the fallback PNG, so the same
    // capture can run the seam lab and render the tiles again with a correction.
    std::atomic<bool> retryOnSeam{};
    std::atomic<bool> leftRightSeam{};    // the rejected seams include a left-right one
    std::atomic<unsigned> worstSeam{};    // tiles a | b << 8 of the worst visible seam (the pair the seam lab measures)
    std::atomic<bool> lensSamples{};      // the tiles are lens-sample averages (their own step limit, no seam retry)
    // Vignette, grain and the glow, applied once per output row over the whole photo.
    Grade effects{};
    GlowFields glow;                      // from the native reference frame when the encode starts
    unsigned frames = 0;
    DWORD failure = ERROR_SUCCESS;

    TileCapture(TileLayout layout, TileSettings settings, std::wstring tag);
    ~TileCapture();
    TileCapture(const TileCapture &) = delete;
    bool ready() const { return spool != INVALID_HANDLE_VALUE; }
    unsigned output_width() const { return downsample ? layout.outW / 2 : layout.outW; }
    unsigned output_height() const { return downsample ? layout.outH / 2 : layout.outH; }
    unsigned tile() const { return frames / samples; }
    unsigned sample() const { return frames % samples; }
    unsigned total() const { return layout.count() * samples; }
    // One grain seed per photo: every row and tile of it draws the same noise field.
    std::uint32_t grain_seed() const { return std::uint32_t(started * 2654435761ull); }
    HRESULT accept(Image &image);
    // Starts the tiles over, keeping the reference frame and the bloom layer.
    bool restart(const TileLayout *next = nullptr);
    void encode(const std::wstring &folder);
    void save_fallback(const std::wstring &folder, TileFallback reason);
    void raw(const Image &image, const std::wstring &folder, const wchar_t *phase);
    // Builds bloomLayer from the native frame (reference) and the same frame without bloom.
    bool measure_bloom(const Image &withoutBloom);
    // Adds the HUD layer to an output row: pixel x samples the native frame at (x0 + x * step, y).
    void add_hud(std::uint8_t *row, unsigned count, float x0, float y, float step) const;
    // Diffusion and halation: native-resolution blurred fields sampled per output pixel, so every tile
    // (and 2x/3x) sees the same glow as the screen. The HUD is not a glow source, and pixels the HUD
    // layer covers are left unglowed, so the HUD added afterwards looks as on screen.
    void add_glow(std::uint8_t *row, unsigned count, float x0, float y, float step) const;
    void prepare_glow();
private:
    HANDLE spool = INVALID_HANDLE_VALUE;
    std::vector<std::uint16_t> sums;
    std::vector<std::uint32_t> wideSums; // more than eight samples (13-bit values) overflow 16 bits
    std::size_t captureBytes = 0, sumBytes = 0;
};
void report_region_comparison(const char *stage, const Image &a, const Image &b,
                              const TileSettings &settings, const TileLayout &layout, unsigned tile);
}
