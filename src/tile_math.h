#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <vector>

namespace photo {
constexpr unsigned maxTiledPixels = 72 * 1024 * 1024;
constexpr int maxGuard = 48;

struct TileSettings {
    unsigned grid = 2;
    unsigned samples = 1;
    bool downsample = false;
    float regionX = .53f, regionY = .52f, regionWidth = .42f, regionHeight = .92f;
    // Developer builds only: seam lab and motion blur probes inside the capture (slow), and the tiles as PNG files.
#ifdef PHOTO_MODE_DEVELOPER
    bool diagnostics = false, rawTiles = false;
#else
    static constexpr bool diagnostics = false, rawTiles = false;
#endif
    // Depth of field photos: Fast renders one lens sample per frame and a 2x downsample without tiles; Tiles is the slower
    // reference.
    enum LensMode { Fast, Tiles };
    int lensMode = Fast;
    bool lensHighQuality = false; // more lens samples for large blurs
    // The lens samples already move inside a pixel, so their average is antialiased at the size a downsample ends at.
    bool lens_replaces_downsample() const { return downsample && !diagnostics; }
    TileSettings fast_lens() const {
        auto s = *this;
        if (lens_replaces_downsample()) s.downsample = false, s.grid = 1;
        return s;
    }
    unsigned render_grid() const { return downsample ? 2 : grid; }
    bool character_region(float x, float y) const {
        return std::abs(x - regionX) <= regionWidth * .5f && std::abs(y - regionY) <= regionHeight * .5f;
    }
};

struct TileRect {
    int left, top, width, height;
};

inline TileRect tile_rect(unsigned width, unsigned height, unsigned grid, unsigned index) {
    const int w = int(width), h = int(height);
    const int guard = grid > 1 ? std::min({maxGuard, w / 8, h / 8}) : 0;
    return {int(index % grid) * w - guard, int(index / grid) * h - guard, w + 2 * guard, h + 2 * guard};
}

inline bool tiled_size(unsigned width, unsigned height, unsigned grid) {
    return grid >= 1 && grid <= 3 && width && height && width <= 16383 && height <= 16383 &&
           std::uint64_t(width) * height * grid * grid <= maxTiledPixels;
}

// Tiles cover an output region of the virtual image (the native view enlarged `scale` times).
// Tile (ix, iy) renders the native-size window whose core starts at tileX + ix * width (virtual px);
// "grid coordinates" are virtual coordinates minus (tileX, tileY). The full screen is the special
// case outX = tileX = 0, nx = ny = scale; a photo frame (portrait, 1:1...) is covered only where needed.
struct TileLayout {
    unsigned width = 0, height = 0, scale = 1, nx = 1, ny = 1;
    float portraitScale = 1;
    float magnification() const { return scale * portraitScale; }
    int guardX = 0, guardY = 0, tileX = 0, tileY = 0, outX = 0, outY = 0;
    unsigned outW = 0, outH = 0;
    unsigned count() const { return nx * ny; }
    int dx() const { return outX - tileX; }   // output x + dx() = grid x
    int dy() const { return outY - tileY; }
};

// Guard bands around each tile. Aspect: the tile window keeps the screen's aspect ratio, so the
// horizontal and vertical scale of the off-center projection are equal (sx == sy); Equal: the same
// band on both axes (before 0.12.0), which magnifies the two axes differently.
enum class GuardMode { Aspect, Equal };
struct Guards { int x, y; };
inline Guards layout_guards(unsigned width, unsigned height, unsigned tiles, GuardMode mode = GuardMode::Aspect) {
    if (tiles <= 1) return {0, 0};
    const int gx = std::min({maxGuard, int(width) / 8, int(height) / 8});
    if (mode == GuardMode::Equal) return {gx, gx};
    // Prefer an exact ratio (multiples of width/g : height/g with g = gcd) close to the 48-pixel band.
    unsigned a = width, b = height;
    while (b) { const unsigned t = a % b; a = b; b = t; }
    const unsigned uw = width / a, uh = height / a;
    if (uw <= unsigned(gx)) {
        const unsigned m = std::max(1u, unsigned(gx) / uw);
        return {int(uw * m), int(uh * m)};
    }
    return {gx, std::max(1, int(std::lround(gx * double(height) / width)))};
}

inline TileLayout with_guards(TileLayout l, GuardMode mode) {
    const auto g = layout_guards(l.width, l.height, l.count(), mode);
    l.guardX = g.x; l.guardY = g.y;
    return l;
}

inline TileLayout grid_layout(unsigned width, unsigned height, unsigned grid) {
    TileLayout l;
    l.width = width; l.height = height; l.scale = l.nx = l.ny = grid;
    const auto g = layout_guards(width, height, grid * grid);
    l.guardX = g.x; l.guardY = g.y;
    l.outW = width * grid; l.outH = height * grid;
    return l;
}

// frame: x, y, width, height in native pixels.
inline TileLayout frame_layout(unsigned width, unsigned height, unsigned scale, int fx, int fy, unsigned fw, unsigned fh, unsigned portraitWidth = 0) {
    TileLayout l;
    l.width = width; l.height = height; l.scale = scale;
    l.outX = fx * int(scale); l.outY = fy * int(scale); l.outW = fw * scale; l.outH = fh * scale;
    if (portraitWidth && fw && portraitWidth != fw) {
        l.portraitScale = float(portraitWidth) / fw;
        l.outW = portraitWidth * scale;
        l.outH = unsigned(std::lround(fh * l.magnification() / 2)) * 2;
        l.outX = int(std::lround(fx * l.magnification()));
        l.outY = int(std::lround(fy * l.magnification()));
    }
    if (l.magnification() == 1 || !width || !height) return l;
    l.nx = (l.outW + width - 1) / width;
    l.ny = (l.outH + height - 1) / height;
    l.tileX = l.outX - int(l.nx * width - l.outW) / 2;
    l.tileY = l.outY - int(l.ny * height - l.outH) / 2;
    const auto g = layout_guards(width, height, l.count());
    l.guardX = g.x; l.guardY = g.y;
    return l;
}

inline TileRect layout_rect(const TileLayout &l, unsigned index) {
    const int w = int(l.width), h = int(l.height);
    return {int(index % l.nx) * w - l.guardX, int(index / l.nx) * h - l.guardY, w + 2 * l.guardX, h + 2 * l.guardY};
}

inline bool layout_valid(const TileLayout &l) {
    return l.width && l.height && l.width <= 16383 && l.height <= 16383 && l.scale >= 1 && l.scale <= 3 &&
           l.nx >= 1 && l.ny >= 1 && l.count() <= 16 && l.outW && l.outH &&
           std::uint64_t(l.outW) * l.outH <= maxTiledPixels;
}

// The part of the whole picture a tile renders, in 0..1 picture coordinates (y down): left, top, width, height.
struct TileWindow { float x, y, w, h; };
inline TileWindow tile_window(const TileLayout &l, unsigned index) {
    if (!layout_valid(l) || index >= l.count()) return {0, 0, 1, 1};
    const auto rect = layout_rect(l, index);
    const float width = l.width * l.magnification(), height = l.height * l.magnification();
    return {(l.tileX + rect.left) / width, (l.tileY + rect.top) / height, rect.width / width, rect.height / height};
}

// The photo frame (the output region) in the whole picture, same units as tile_window: the swirl and cat eye are
// centred on it and reach full strength at its corners, not at the corners of a wider screen.
inline TileWindow photo_frame(const TileLayout &l) {
    if (!layout_valid(l) || !l.outW || !l.outH) return {0, 0, 1, 1};
    const float width = l.width * l.magnification(), height = l.height * l.magnification();
    return {l.outX / width, l.outY / height, l.outW / width, l.outH / height};
}

inline bool tile_projection(float *matrix, const TileLayout &l, unsigned index, unsigned sample, unsigned samples,
                            bool flipY = false) {
    if (!layout_valid(l) || index >= l.count() || sample >= samples ||
        std::fabs(matrix[11]) != 1 || matrix[15] != 0) return false;
    if (samples != 1 && samples != 4 && samples != 8) return false;
    const auto rect = layout_rect(l, index);
    const float width = l.width * l.magnification(), height = l.height * l.magnification();
    const float left = float(l.tileX + rect.left), top = float(l.tileY + rect.top);
    const float cx = (2.f * left + rect.width) / width - 1.f;
    // flipY: a pass whose image is mirrored vertically before use needs the opposite vertical window.
    const float cy = (flipY ? -1.f : 1.f) * (1.f - (2.f * top + rect.height) / height);
    const float sx = width / rect.width, sy = height / rect.height;
    static constexpr int pattern[][2] = {{1,-3}, {-1,3}, {5,1}, {-3,-5}, {-5,5}, {-7,-1}, {3,7}, {7,-7}};
    const float jx = samples == 4 ? (sample & 1 ? .25f : -.25f) : samples == 8 ? pattern[sample][0] / 16.f : 0.f;
    const float jy = (flipY ? -1.f : 1.f) *
                     (samples == 4 ? (sample & 2 ? .25f : -.25f) : samples == 8 ? pattern[sample][1] / 16.f : 0.f);
    const unsigned w = l.width, h = l.height;
    for (unsigned i = 0; i < 16; i += 4) {
        matrix[i] = (matrix[i] - cx * matrix[i + 3]) * sx + (2.f * jx / w) * matrix[i + 3];
        matrix[i + 1] = (matrix[i + 1] - cy * matrix[i + 3]) * sy + (2.f * jy / h) * matrix[i + 3];
    }
    return true;
}

inline bool tile_projection(float *matrix, unsigned w, unsigned h, unsigned grid, unsigned index,
                            unsigned sample, unsigned samples, bool flipY = false) {
    return tiled_size(w, h, grid) && tile_projection(matrix, grid_layout(w, h, grid), index, sample, samples, flipY);
}

// Seam lab: mean RGB difference where tile `a` (upper) and tile `b` (lower, same column) overlap,
// sampling both native-size renders (BGRA) bilinearly at the same grid coordinates.
inline double vertical_seam_error(const TileLayout &l, unsigned a, const std::uint8_t *imageA, unsigned b,
                                  const std::uint8_t *imageB, unsigned step = 2) {
    const auto ra = layout_rect(l, a), rb = layout_rect(l, b);
    // The overlap band of two neighbouring tiles, leaving out an eighth of the tile at both ends along the seam.
    int top = std::max(ra.top, rb.top), bottom = std::min(ra.top + ra.height, rb.top + rb.height);
    int left = std::max(ra.left, rb.left), right = std::min(ra.left + ra.width, rb.left + rb.width);
    if (right - left >= bottom - top) left += ra.width / 8, right -= ra.width / 8; // upper-lower pair: a wide band
    else top += ra.height / 8, bottom -= ra.height / 8;                             // left-right pair: a tall band
    if (top >= bottom || left >= right) return -1;
    const auto sample = [&](const std::uint8_t *image, const TileRect &r, float gx, float gy, unsigned c) {
        const float x = std::clamp((gx - r.left + .5f) * l.width / r.width - .5f, 0.f, float(l.width - 1));
        const float y = std::clamp((gy - r.top + .5f) * l.height / r.height - .5f, 0.f, float(l.height - 1));
        const unsigned x0 = unsigned(x), y0 = unsigned(y), x1 = std::min(x0 + 1, l.width - 1), y1 = std::min(y0 + 1, l.height - 1);
        const float fx = x - x0, fy = y - y0;
        const auto at = [&](unsigned px, unsigned py) { return float(image[(std::size_t(py) * l.width + px) * 4 + c]); };
        const float t = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx, d = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
        return t + (d - t) * fy;
    };
    double sum = 0;
    std::uint64_t count = 0;
    for (int gy = top; gy < bottom; gy += int(step))
        for (int gx = left; gx < right; gx += int(step))
            for (unsigned c = 0; c < 3; ++c) {
                sum += std::fabs(sample(imageA, ra, float(gx), float(gy), c) - sample(imageB, rb, float(gx), float(gy), c));
                ++count;
            }
    return count ? sum / count : -1;
}

// A screen-space overlay (uImagePlaneFilter: a full-screen colour gradient) is drawn whole into every
// tile. Tiles render without it and get its effect back from the native frame: per block of the
// screen, on = a + b * off is fitted per channel (8-bit display values), then interpolated.
struct PlaneLayer {
    unsigned width = 0, height = 0, block = 32, cols = 0, rows = 0;
    std::vector<float> a, b; // (rows * cols * 3)
    bool empty() const { return a.empty(); }
    void apply(std::uint8_t *bgr, float nativeX, float nativeY, unsigned channel) const {
        const float fx = std::clamp(nativeX / block - .5f, 0.f, float(cols - 1));
        const float fy = std::clamp(nativeY / block - .5f, 0.f, float(rows - 1));
        const unsigned x0 = unsigned(fx), y0 = unsigned(fy), x1 = std::min(x0 + 1, cols - 1), y1 = std::min(y0 + 1, rows - 1);
        const float tx = fx - x0, ty = fy - y0;
        const auto at = [&](const std::vector<float> &v, unsigned x, unsigned y) { return v[(std::size_t(y) * cols + x) * 3 + channel]; };
        const auto lerp2 = [&](const std::vector<float> &v) {
            const float top = at(v, x0, y0) + (at(v, x1, y0) - at(v, x0, y0)) * tx;
            const float bottom = at(v, x0, y1) + (at(v, x1, y1) - at(v, x0, y1)) * tx;
            return top + (bottom - top) * ty;
        };
        const float value = lerp2(a) + lerp2(b) * *bgr;
        *bgr = std::uint8_t(std::clamp(std::lround(value), 0l, 255l));
    }
};

// on/off: BGRA native frames with and without the overlay.
inline PlaneLayer fit_plane_layer(const std::uint8_t *on, const std::uint8_t *off, unsigned width, unsigned height,
                                  unsigned block = 32) {
    PlaneLayer layer;
    layer.width = width; layer.height = height; layer.block = block;
    layer.cols = (width + block - 1) / block;
    layer.rows = (height + block - 1) / block;
    layer.a.assign(std::size_t(layer.cols) * layer.rows * 3, 0);
    layer.b.assign(layer.a.size(), 1);
    for (unsigned by = 0; by < layer.rows; ++by)
        for (unsigned bx = 0; bx < layer.cols; ++bx)
            for (unsigned c = 0; c < 3; ++c) {
                double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
                for (unsigned y = by * block; y < std::min(height, (by + 1) * block); y += 2)
                    for (unsigned x = bx * block; x < std::min(width, (bx + 1) * block); x += 2) {
                        const std::size_t i = (std::size_t(y) * width + x) * 4 + c;
                        const double u = off[i], v = on[i];
                        n += 1; sx += u; sy += v; sxx += u * u; sxy += u * v;
                    }
                const std::size_t k = (std::size_t(by) * layer.cols + bx) * 3 + c;
                const double variance = n ? sxx / n - (sx / n) * (sx / n) : 0;
                double b = variance > 25 ? (sxy / n - (sx / n) * (sy / n)) / variance : 1;
                b = std::clamp(b, 0.0, 2.0);
                layer.b[k] = float(b);
                layer.a[k] = n ? float(sy / n - b * sx / n) : 0;
            }
    return layer;
}

struct TileAxis {
    unsigned first, second, weight; // second tile weight out of 256
};

// The whole guard band (up to size/16) is a cosine crossfade across the tile boundary.
inline TileAxis tile_axis(unsigned coord, unsigned size, unsigned grid, unsigned guard) {
    const unsigned tile = coord / size, local = coord % size;
    const unsigned blend = std::min(size / 16, guard);
    const auto weight = [&](unsigned p) { // p in [0, 2 * blend): position across the band
        return unsigned(std::lround(128.0 * (1.0 - std::cos(3.14159265358979 * (p + .5) / (2.0 * blend)))));
    };
    if (blend && tile && local < blend) return {tile - 1, tile, weight(blend + local)};
    if (blend && tile + 1 < grid && local >= size - blend) return {tile, tile + 1, weight(local + blend - size)};
    return {tile, tile, 0};
}

// Bloom is rendered once at native framing (bloom on minus bloom off, in 13-bit linear units)
// and added back to tiles rendered without bloom, so a tile never blooms only its own pixels.
inline int bloom_layer_sample(const std::int16_t *layer, unsigned width, unsigned height, float x, float y, unsigned channel) {
    const float cx = std::clamp(x, 0.f, float(width - 1)), cy = std::clamp(y, 0.f, float(height - 1));
    const unsigned x0 = unsigned(cx), y0 = unsigned(cy);
    const unsigned x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
    const float fx = cx - x0, fy = cy - y0;
    const auto at = [&](unsigned px, unsigned py) { return float(layer[(std::size_t(py) * width + px) * 3 + channel]); };
    const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
    const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
    return int(std::lround(top + (bottom - top) * fy));
}

inline float render_coord(int tilePixel, unsigned renderSize, int tileSize) {
    return (tilePixel + .5f) * renderSize / tileSize - .5f;
}

struct RGBDifference {
    std::uint64_t sum = 0, count = 0, changed = 0;
    unsigned maximum = 0;
    double mean() const { return count ? double(sum) / (3 * count) : 0.0; }
    void add(const std::uint8_t *a, const std::uint8_t *b) {
        unsigned peak = 0;
        for (unsigned c = 0; c < 3; ++c) {
            const unsigned delta = unsigned(std::abs(int(a[c]) - int(b[c])));
            sum += delta;
            peak = std::max(peak, delta);
        }
        ++count;
        changed += peak != 0;
        maximum = std::max(maximum, peak);
    }
};

struct RegionDifference {
    RGBDifference subject, background;
    void add(const std::uint8_t *a, const std::uint8_t *b, bool foreground) {
        (foreground ? subject : background).add(a, b);
    }
};

// Overlap statistics of two neighbouring tiles: a = the tile already placed, b = the one being matched,
// per channel. Gains map b onto a (a ~ gain * b + offset) and are fitted by least squares.
struct ChannelGain { float gain = 1, offset = 0; };
using TileGain = std::array<ChannelGain, 3>;
struct OverlapMoments {
    double n = 0, a[3]{}, b[3]{}, aa[3]{}, bb[3]{}, ab[3]{};
    void add(const std::uint8_t *pa, const std::uint8_t *pb) {
        n += 1;
        for (unsigned c = 0; c < 3; ++c) {
            const double x = pa[c], y = pb[c];
            a[c] += x; b[c] += y; aa[c] += x * x; bb[c] += y * y; ab[c] += x * y;
        }
    }
    OverlapMoments &operator+=(const OverlapMoments &o) {
        n += o.n;
        for (unsigned c = 0; c < 3; ++c) {
            a[c] += o.a[c]; b[c] += o.b[c]; aa[c] += o.aa[c]; bb[c] += o.bb[c]; ab[c] += o.ab[c];
        }
        return *this;
    }
    // The same statistics after the a tile was itself corrected by `g`.
    OverlapMoments corrected_a(const TileGain &g) const {
        OverlapMoments m = *this;
        for (unsigned c = 0; c < 3; ++c) {
            const double k = g[c].gain, o = g[c].offset;
            m.a[c] = k * a[c] + o * n;
            m.aa[c] = k * k * aa[c] + 2 * k * o * a[c] + o * o * n;
            m.ab[c] = k * ab[c] + o * b[c];
        }
        return m;
    }
};
constexpr float maxGainChange = .12f, maxOffset = 24;

// Least squares a ~ gain * b + offset per channel, limited to a small exposure-like correction.
inline TileGain fit_gain(const OverlapMoments &m) {
    TileGain g{};
    if (m.n < 64) return g;
    for (unsigned c = 0; c < 3; ++c) {
        const double ma = m.a[c] / m.n, mb = m.b[c] / m.n;
        const double vb = m.bb[c] / m.n - mb * mb, cov = m.ab[c] / m.n - ma * mb;
        const double gain = vb > 4 ? std::clamp(cov / vb, 1.0 - maxGainChange, 1.0 + maxGainChange) : 1.0;
        g[c].gain = float(gain);
        g[c].offset = float(std::clamp(ma - gain * mb, -double(maxOffset), double(maxOffset)));
    }
    return g;
}

// Low-frequency step between the tiles over the overlap (mean of a minus mean of corrected b), worst channel.
inline double overlap_step(const OverlapMoments &m, const TileGain &g = {}) {
    if (!m.n) return 0;
    double worst = 0;
    for (unsigned c = 0; c < 3; ++c)
        worst = std::max(worst, std::fabs(m.a[c] / m.n - (g[c].gain * m.b[c] / m.n + g[c].offset)));
    return worst;
}

// Root mean square of a minus corrected b (detail that does not line up: ghosts, shifted edges).
inline double overlap_rms(const OverlapMoments &m, const TileGain &g = {}) {
    if (!m.n) return 0;
    double sum = 0;
    for (unsigned c = 0; c < 3; ++c) {
        const double k = g[c].gain, o = g[c].offset;
        sum += k * k * m.bb[c] + o * o * m.n + m.aa[c] + 2 * k * o * m.b[c] - 2 * k * m.ab[c] - 2 * o * m.a[c];
    }
    return std::sqrt(std::max(0.0, sum / (3 * m.n)));
}

// One seam after the gains: the whole overlap and its 32-pixel blocks along the boundary.
struct SeamCheck {
    double stepBefore = 0, stepAfter = 0, rms = 0; // worst block step before and after the gains, overall RMS
    bool visible = false;
};
// A crossfade hides AA and sub-pixel differences (a mean of 1 to 4); a seam stays visible when the detail
// does not line up (double images: RMS over 20, about a 35-level error) or a block keeps a step over 14 levels
// after the gains (a band of different brightness).
// Lens samples leave each tile its own small residue of the sample pattern (block steps of 10 to 13 with an RMS of
// 2 to 5 in the 0.22.53 cutscene logs, with and without highlight boost): their step limit is 20.
constexpr double maxSeamRms = 20, maxSeamStep = 14, maxLensSeamStep = 20;
inline SeamCheck check_seam(const OverlapMoments &total, const std::vector<OverlapMoments> &blocks, const TileGain &a,
                            const TileGain &b, double stepLimit = maxSeamStep) {
    SeamCheck s;
    TileGain identity{};
    for (const auto &block : blocks) {
        if (block.n < 64) continue;
        s.stepBefore = std::max(s.stepBefore, overlap_step(block, identity));
        const auto corrected = block.corrected_a(a);
        s.stepAfter = std::max(s.stepAfter, overlap_step(corrected, b));
    }
    s.rms = overlap_rms(total.corrected_a(a), b);
    s.visible = !total.n || s.rms > maxSeamRms || s.stepAfter > stepLimit;
    return s;
}

// Gains for a grid of tiles in raster order: tile 0 stays, every other tile is fitted to its left and
// upper neighbours (already corrected). pairs[i][0]: left neighbour (i-1, i), pairs[i][1]: upper (i-nx, i).
inline std::vector<TileGain> solve_gains(unsigned nx, unsigned ny, const std::vector<std::array<OverlapMoments, 2>> &pairs) {
    std::vector<TileGain> gains(std::size_t(nx) * ny);
    for (unsigned i = 1; i < nx * ny; ++i) {
        OverlapMoments sum;
        if (i % nx) sum += pairs[i][0].corrected_a(gains[i - 1]);
        if (i >= nx) sum += pairs[i][1].corrected_a(gains[i - nx]);
        gains[i] = fit_gain(sum);
    }
    return gains;
}

// Byte lookup tables for a tile's gains.
inline std::array<std::array<std::uint8_t, 256>, 3> gain_tables(const TileGain &g) {
    std::array<std::array<std::uint8_t, 256>, 3> t{};
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned v = 0; v < 256; ++v)
            t[c][v] = std::uint8_t(std::clamp(std::lround(g[c].gain * v + g[c].offset), 0L, 255L));
    return t;
}

inline bool edge_pixel(const std::uint8_t *center, const std::uint8_t *right, const std::uint8_t *below) {
    for (unsigned c = 0; c < 3; ++c)
        if (std::abs(int(center[c]) - int(right[c])) >= 24 || std::abs(int(center[c]) - int(below[c])) >= 24) return true;
    return false;
}
}
