#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <new>
#include "tile_capture.h"
#include "capture.h"
#include "panel.h"

namespace photo {
namespace {
const LinearSamples &linear() {
    static const LinearSamples lut;
    return lut;
}

HRESULT io_failure() {
    const auto error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

std::uint8_t lerp(std::uint8_t a, std::uint8_t b, unsigned weight) {
    return std::uint8_t((a * (256 - weight) + b * weight + 128) / 256);
}

struct SampleAxis { unsigned low, high, weight; };
SampleAxis axis_sample(float p, unsigned size) {
    const float coord = std::clamp(p, 0.f, float(size - 1));
    const auto lo = unsigned(coord);
    return {lo, std::min(lo + 1, size - 1), unsigned((coord - lo) * 256 + .5f)};
}

void report_diff(const char *kind, unsigned a, unsigned b, const RGBDifference &d) {
    if (!panel::verbose_log()) return;
    char line[190];
    snprintf(line, sizeof line, "%s %u/%u pixels=%llu changed=%llu mean abs RGB=%.4f max=%u", kind, a, b,
             static_cast<unsigned long long>(d.count), static_cast<unsigned long long>(d.changed), d.mean(), d.maximum);
    panel::log_line(line);
}
}

TileCapture::TileCapture(TileLayout layout, TileSettings settings, std::wstring tag)
    : layout(layout), width(layout.width), height(layout.height), samples(settings.samples), downsample(settings.downsample),
      settings(settings), tag(std::move(tag)) {
    wchar_t path[MAX_PATH], file[MAX_PATH];
    const DWORD length = GetTempPathW(std::size(path), path);
    if (!length || length >= std::size(path) || !GetTempFileNameW(path, L"R5P", 0, file)) {
        failure = GetLastError();
        return;
    }
    spool = CreateFileW(file, GENERIC_READ | GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (!ready()) {
        failure = GetLastError();
        DeleteFileW(file);
    }
}

TileCapture::~TileCapture() { if (ready()) CloseHandle(spool); }

HRESULT TileCapture::accept(Image &image) {
    if (image.width != width || image.height != height || frames >= total()) return E_INVALIDARG;
    const unsigned count = width * height;
    try {
        const auto accumulate = [&](auto &buffer) {
            if (sample() == 0) buffer.assign(std::size_t(count) * 3, 0);
            linear().add(buffer.data(), image.pixels.data(), count);
            if (sample() + 1 == samples) linear().finish(image.pixels.data(), buffer.data(), width, height, samples, false);
        };
        if (samples > 8) accumulate(wideSums);
        else if (samples > 1) accumulate(sums);
        captureBytes = std::max(captureBytes, image.pixels.capacity() + reference.pixels.capacity());
        sumBytes = std::max({sumBytes, sums.capacity() * sizeof(std::uint16_t), wideSums.capacity() * sizeof(std::uint32_t)});
        if (sample() + 1 == samples) {
            const auto rect = layout_rect(layout, tile());
            std::vector<SampleAxis> columns;
            columns.reserve(rect.width);
            for (int x = 0; x < rect.width; ++x)
                columns.push_back(axis_sample(render_coord(x, width, rect.width), width));
            std::vector<std::uint8_t> row(std::size_t(rect.width) * 3);
            for (int y = 0; y < rect.height; ++y) {
                const auto v = axis_sample(render_coord(y, height, rect.height), height);
                const auto *top = image.pixels.data() + std::size_t(v.low) * width * 4;
                const auto *bottom = image.pixels.data() + std::size_t(v.high) * width * 4;
                auto *out = row.data();
                if (rect.width == int(width) && rect.height == int(height)) bgr_row(out, top, width);
                else for (const auto u : columns) {
                    for (unsigned c = 0; c < 3; ++c)
                        *out++ = lerp(lerp(top[u.low * 4 + c], top[u.high * 4 + c], u.weight),
                                      lerp(bottom[u.low * 4 + c], bottom[u.high * 4 + c], u.weight), v.weight);
                }
                DWORD written;
                if (!WriteFile(spool, row.data(), row.size(), &written, nullptr) || written != row.size()) return io_failure();
            }
        }
        ++frames;
        if (frames == total()) {
            std::vector<std::uint16_t>().swap(sums);
            std::vector<std::uint32_t>().swap(wideSums);
        }
    } catch (const std::bad_alloc &) {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

void report_region_comparison(const char *stage, const Image &a, const Image &b,
                              const TileSettings &settings, const TileLayout &layout, unsigned tile) {
    if (a.width != b.width || a.height != b.height) return;
    const auto rect = layout_rect(layout, tile);
    const float grid = layout.magnification();
    RegionDifference diff;
    for (unsigned y = 0; y < a.height; ++y) {
        const float gy = (layout.tileY + rect.top + (y + .5f) * rect.height / a.height) / (a.height * grid);
        for (unsigned x = 0; x < a.width; ++x) {
            const float gx = (layout.tileX + rect.left + (x + .5f) * rect.width / a.width) / (a.width * grid);
            const auto offset = 4 * (std::size_t(y) * a.width + x);
            diff.add(a.pixels.data() + offset, b.pixels.data() + offset, settings.character_region(gx, gy));
        }
    }
    char kind[144];
    snprintf(kind, sizeof kind, "%s character ROI", stage);
    report_diff(kind, tile + 1, layout.count(), diff.subject);
    snprintf(kind, sizeof kind, "%s outside ROI", stage);
    report_diff(kind, tile + 1, layout.count(), diff.background);
}

bool TileCapture::restart(const TileLayout *next) {
    LARGE_INTEGER start{};
    if (!ready() || !SetFilePointerEx(spool, start, nullptr, FILE_BEGIN)) return false;
    if (next) layout = *next;
    frames = 0;
    rows.store(0);
    fallback.store(TileFallback::None);
    retryOnSeam.store(false);
    leftRightSeam.store(false);
    worstSeam.store(0);
    result.store(S_FALSE);
    return true;
}

bool TileCapture::measure_bloom(const Image &off) {
    if (off.width != reference.width || off.height != reference.height) return false;
    const unsigned count = off.width * off.height;
    try {
        bloomLayer.assign(std::size_t(count) * 3, 0);
    } catch (const std::bad_alloc &) {
        bloomLayer.clear();
        return false;
    }
    std::uint64_t sum = 0;
    int peak = 0;
    for (unsigned i = 0; i < count; ++i)
        for (unsigned c = 0; c < 3; ++c) {
            const int delta = int(linear().decode[reference.pixels[i * 4 + c]]) - int(linear().decode[off.pixels[i * 4 + c]]);
            bloomLayer[std::size_t(i) * 3 + c] = std::int16_t(delta);
            sum += unsigned(std::abs(delta));
            peak = std::max(peak, std::abs(delta));
        }
    const auto diff = frame_difference(reference.pixels.data(), off.pixels.data(), count);
    char line[200];
    if (panel::verbose_log()) {
        snprintf(line, sizeof line, "Native bloom on vs off pixels=%u changed=%u mean abs RGB=%.4f max=%u layer mean=%.2f max=%d (13-bit linear)",
                 count, diff.changed, diff.meanError, diff.maximum, double(sum) / (3.0 * count), peak);
        panel::log_line(line);
    }
    if (!diff.changed) {
        // The lever did nothing: tiles keep their own bloom state and nothing is added back.
        std::vector<std::int16_t>().swap(bloomLayer);
        return false;
    }
    return true;
}

void TileCapture::raw(const Image &image, const std::wstring &folder, const wchar_t *phase) {
    if (!settings.rawTiles || cancel.load()) return;
    wchar_t label[100];
    swprintf(label, std::size(label), L"-diagnostic-%ls-tiles%ux%u-tile%u-sample%u", phase, layout.nx, layout.ny, tile() + 1, sample() + 1);
    std::wstring path;
    const auto status = save_png(image, folder, path, label);
    if (SUCCEEDED(status)) panel::log_line(("Raw tile PNG: " + path_utf8(path)).c_str());
}

void TileCapture::add_hud(std::uint8_t *row, unsigned count, float x0, float y, float step) const {
    if (hudLayer.empty()) return;
    for (unsigned x = 0; x < count; ++x)
        for (unsigned c = 0; c < 3; ++c) {
            const int value = int(row[x * 3 + c]) + bloom_layer_sample(hudLayer.data(), width, height, x0 + x * step, y, c);
            row[x * 3 + c] = std::uint8_t(std::clamp(value, 0, 255));
        }
}

void TileCapture::prepare_glow() {
    if (!effects.glow() || reference.pixels.empty()) return;
    const ULONGLONG start = GetTickCount64();
    try {
        glow = glow_fields(reference.pixels.data(), reference.width, reference.height, effects);
    } catch (const std::bad_alloc &) {
        glow = {};
        panel::log_line("Glow fields: out of memory, photo saved without diffusion and halation");
        return;
    }
    char line[120];
    if (panel::verbose_log()) {
        snprintf(line, sizeof line, "Glow fields from the native frame: diffusion %.2f halation %.2f in %llu ms", effects.hdf, effects.halation,
                 static_cast<unsigned long long>(GetTickCount64() - start));
        panel::log_line(line);
    }
}

void TileCapture::add_glow(std::uint8_t *row, unsigned count, float x0, float y, float step) const {
    if (glow.hdf.empty() && glow.halation.empty()) return;
    const auto &lut = linear();
    const auto decode = [&](std::uint8_t v) { return lut.decode[v] / 8191.f; };
    const auto encode = [&](float v) { return lut.encode[std::size_t(std::lround(std::clamp(v, 0.f, 1.f) * 8191))]; };
    const unsigned ny = unsigned(std::clamp(std::lround(y), 0l, long(height) - 1));
    for (unsigned x = 0; x < count; ++x) {
        const float px = x0 + x * step;
        // Where the HUD layer covers the pixel the glow is left out, so the HUD comes out as on screen.
        if (!hudLayer.empty()) {
            const unsigned nx = unsigned(std::clamp(std::lround(px), 0l, long(width) - 1));
            const auto *h = &hudLayer[(std::size_t(ny) * width + nx) * 3];
            if (h[0] || h[1] || h[2]) continue;
        }
        apply_glow_row(glow, effects, row + x * 3, 1, px, y, 1, decode, encode);
    }
}

void TileCapture::save_fallback(const std::wstring &folder, TileFallback reason) {
    fallback.store(reason);
    prepare_glow();
    // The native frame cropped to the photo frame.
    const float scale = layout.magnification();
    const unsigned x0 = unsigned(std::lround(layout.outX / scale)), y0 = unsigned(std::lround(layout.outY / scale));
    const unsigned w = std::min(unsigned(std::lround(layout.outW / scale)), reference.width - x0);
    const unsigned h = std::min(unsigned(std::lround(layout.outH / scale)), reference.height - y0);
    result.store(save_png_rows(w, h, folder, file, (tag + L"-tiles1x1-1s-fallback").c_str(),
        [&](unsigned y, std::uint8_t *row) -> HRESULT {
            if (cancel.load()) return E_ABORT;
            bgr_row(row, reference.pixels.data() + (std::size_t(y0 + y) * reference.width + x0) * 4, w);
            add_glow(row, w, float(x0), float(y0 + y), 1);
            apply_positional_row(effects, row, y, w, h, grain_seed());
            add_hud(row, w, float(x0), float(y0 + y), 1);
            rows.store(y + 1);
            return S_OK;
        }, &cancel));
    if (SUCCEEDED(result.load())) panel::log_line(("PNG saved: " + path_utf8(file)).c_str());
}

void TileCapture::encode(const std::wstring &folder) {
    HRESULT status = E_FAIL;
    try {
        prepare_glow();
        const unsigned count = layout.count(), nx = layout.nx;
        std::vector<std::vector<std::uint8_t>> tileRows(count);
        struct Seam { RGBDifference all; RegionDifference split; };
        std::vector<Seam> horizontal(count), vertical(count);
        std::vector<RegionDifference> againstReference(count);
        std::vector<TileRect> rects;
        for (unsigned i = 0; i < count; ++i) {
            rects.push_back(layout_rect(layout, i));
            tileRows[i].resize(std::size_t(rects[i].width) * 3);
        }
        const unsigned guardX = unsigned(layout.guardX), guardY = unsigned(layout.guardY);
        const unsigned wide = layout.outW, high = layout.outH;
        const int dx = layout.dx(), dy = layout.dy();
        const float virtualW = width * layout.magnification(), virtualH = height * layout.magnification();
        const auto region = [&](unsigned x, unsigned y) {
            return settings.character_region((layout.outX + x + .5f) / virtualW, (layout.outY + y + .5f) / virtualH);
        };
        const auto tileSize = std::uint64_t(rects[0].width) * rects[0].height * 3;
        std::vector<TileAxis> columns;
        columns.reserve(wide);
        for (unsigned x = 0; x < wide; ++x) columns.push_back(tile_axis(unsigned(int(x) + dx), width, nx, guardX));
        // x is an output column; the tile rows are indexed in grid coordinates.
        const auto pixel = [&](unsigned tileIndex, unsigned x) {
            return tileRows[tileIndex].data() + (int(x) + dx - rects[tileIndex].left) * 3;
        };
        std::vector<std::array<std::array<std::uint8_t, 256>, 3>> tables(count, gain_tables(TileGain{}));
        // Overlap moments of each tile with its left [0] and upper [1] neighbour, whole and in 32-pixel blocks.
        std::vector<std::array<OverlapMoments, 2>> pairs(count);
        std::vector<std::array<std::vector<OverlapMoments>, 2>> pairBlocks(count);
        bool corrected = false;
        const auto load_rows = [&](unsigned y) -> HRESULT {
            const int gy = int(y) + dy;
            for (unsigned i = 0; i < rects.size(); ++i) {
                const auto r = rects[i];
                const int offsetY = gy - r.top;
                if (offsetY < 0 || offsetY >= r.height) continue;
                LARGE_INTEGER offset;
                offset.QuadPart = i * tileSize + std::uint64_t(offsetY) * r.width * 3;
                DWORD got;
                if (!SetFilePointerEx(spool, offset, nullptr, FILE_BEGIN) ||
                    !ReadFile(spool, tileRows[i].data(), tileRows[i].size(), &got, nullptr) ||
                    got != tileRows[i].size()) return io_failure();
                if (corrected) {
                    auto *v = tileRows[i].data();
                    for (std::size_t k = 0; k < tileRows[i].size(); k += 3)
                        for (unsigned c = 0; c < 3; ++c) v[k + c] = tables[i][c][v[k + c]];
                }
            }
            return S_OK;
        };
        const auto compare_row = [&](unsigned y) {
            const int gy = int(y) + dy;
            const auto compare = [&](unsigned a, unsigned b, Seam &diff, unsigned side) {
                const auto ar = rects[a], br = rects[b];
                if (gy < std::max(ar.top, br.top) || gy >= std::min(ar.top + ar.height, br.top + br.height)) return;
                const int lo = std::max({dx, ar.left, br.left}) - dx;
                const int hi = std::min({dx + int(wide), ar.left + ar.width, br.left + br.width}) - dx;
                auto &blocks = pairBlocks[b][side];
                for (int x = lo; x < hi; ++x) {
                    const auto *pa = pixel(a, unsigned(x)), *pb = pixel(b, unsigned(x));
                    diff.all.add(pa, pb);
                    diff.split.add(pa, pb, region(unsigned(x), y));
                    pairs[b][side].add(pa, pb);
                    // Blocks run along the boundary: rows for a left/right seam, columns for an upper/lower one.
                    const unsigned block = (side == 0 ? y : unsigned(x)) / 32;
                    if (blocks.size() <= block) blocks.resize(block + 1);
                    blocks[block].add(pa, pb);
                }
            };
            for (unsigned i = 0; i < rects.size(); ++i) {
                if (i % nx + 1 < nx) compare(i, i + 1, horizontal[i], 0);
                if (i / nx + 1 < layout.ny) compare(i, i + nx, vertical[i], 1);
            }
            if (reference.pixels.empty()) return;
            const unsigned row = std::min(unsigned(gy) / height, layout.ny - 1);
            const unsigned refY = std::min(unsigned((layout.outY + int(y)) / layout.magnification()), height - 1);
            for (unsigned x = 0; x < wide; ++x) {
                const unsigned column = std::min(unsigned(int(x) + dx) / width, nx - 1);
                const unsigned refX = std::min(unsigned((layout.outX + int(x)) / layout.magnification()), width - 1);
                const auto *base = reference.pixels.data() + 4 * (std::size_t(refY) * width + refX);
                againstReference[row * nx + column].add(pixel(row * nx + column, x), base, region(x, y));
            }
        };
        if (count > 1) {
            bool acceptable = true;
            for (unsigned y = 0; y < high; ++y) {
                if (cancel.load()) { result.store(E_ABORT); return; }
                const auto hr = load_rows(y);
                if (FAILED(hr)) { result.store(hr); return; }
                compare_row(y);
            }
            for (unsigned i = 0; i < rects.size(); ++i) {
                const auto report = [&](const char *direction, unsigned j, const Seam &seam) {
                    if (!seam.all.count) return;
                    char label[90];
                    report_diff(direction, i + 1, j + 1, seam.all);
                    snprintf(label, sizeof label, "%s character ROI", direction);
                    report_diff(label, i + 1, j + 1, seam.split.subject);
                    snprintf(label, sizeof label, "%s outside ROI", direction);
                    report_diff(label, i + 1, j + 1, seam.split.background);
                };
                report("Tile overlap horizontal", i + 1, horizontal[i]);
                report("Tile overlap vertical", i + nx, vertical[i]);
                report_diff("Tile vs native character ROI", i + 1, count, againstReference[i].subject);
                report_diff("Tile vs native outside ROI", i + 1, count, againstReference[i].background);
            }
            // The overlaps feed the composite: per-tile gain and offset, then the visible-seam verdict.
            const auto gains = solve_gains(nx, layout.ny, pairs);
            double worstBefore = 0, worstAfter = 0, worstScore = -1;
            for (unsigned b = 0; b < count; ++b)
                for (unsigned side = 0; side < 2; ++side) {
                    if (!pairs[b][side].n) continue;
                    const unsigned a = side == 0 ? b - 1 : b - nx;
                    const auto seam = check_seam(pairs[b][side], pairBlocks[b][side], gains[a], gains[b],
                                                 lensSamples.load() ? maxLensSeamStep : maxSeamStep);
                    worstBefore = std::max(worstBefore, seam.stepBefore);
                    worstAfter = std::max(worstAfter, seam.stepAfter);
                    acceptable &= !seam.visible;
                    if (seam.visible && side == 0) leftRightSeam.store(true);
                    if (seam.visible && seam.stepAfter + seam.rms > worstScore) {
                        worstScore = seam.stepAfter + seam.rms;
                        worstSeam.store(a | b << 8);
                    }
                    if (!seam.visible && !panel::verbose_log()) continue; // a visible seam is always reported
                    char line[240];
                    snprintf(line, sizeof line, "Seam %u/%u %s: block step %.2f -> %.2f after gains, RMS %.2f, tile %u gain %.3f/%.3f/%.3f "
                             "offset %.1f/%.1f/%.1f%s", a + 1, b + 1, side == 0 ? "left-right" : "upper-lower", seam.stepBefore,
                             seam.stepAfter, seam.rms, b + 1, gains[b][2].gain, gains[b][1].gain, gains[b][0].gain,
                             gains[b][2].offset, gains[b][1].offset, gains[b][0].offset, seam.visible ? " VISIBLE" : "");
                    panel::log_line(line);
                }
            char summary[160];
            if (panel::verbose_log()) {
                snprintf(summary, sizeof summary, "Seam boundary worst step %.2f before, %.2f after gains and crossfade (limit %.0f, RMS limit %.0f)",
                         worstBefore, worstAfter, maxSeamStep, maxSeamRms);
                panel::log_line(summary);
            }
            for (unsigned i = 0; i < count; ++i) tables[i] = gain_tables(gains[i]);
            corrected = true;
            if (!acceptable && retryOnSeam.load()) {
                panel::log_line("Tile seam rejected: running the seam lab in this capture");
                fallback.store(TileFallback::Overlap);
                result.store(E_PENDING);
                return;
            }
            if (!acceptable) {
                panel::log_line("Tile quality rejected: a visible seam remains after gains and crossfade; writing native fallback");
                save_fallback(folder, TileFallback::Overlap);
                report_capture_cost(started, captureBytes, sumBytes);
                return;
            }
        }
        const auto stitch = [&](unsigned y, std::uint8_t *row) -> HRESULT {
            const auto loaded = load_rows(y);
            if (FAILED(loaded)) return loaded;
            const auto r = tile_axis(unsigned(int(y) + dy), height, layout.ny, guardY);
            for (unsigned x = 0; x < wide; ++x) {
                const auto c = columns[x];
                const auto *a = pixel(r.first * nx + c.first, x), *b = pixel(r.first * nx + c.second, x);
                const auto *d = pixel(r.second * nx + c.first, x), *e = pixel(r.second * nx + c.second, x);
                for (unsigned channel = 0; channel < 3; ++channel)
                    *row++ = lerp(lerp(a[channel], b[channel], c.weight), lerp(d[channel], e[channel], c.weight), r.weight);
            }
            return S_OK;
        };
        const bool addBloom = !bloomLayer.empty();
        const float scale = layout.magnification();
        const auto add_bloom_virtual = [&](unsigned y, std::uint8_t *row) {
            const float ny = (layout.outY + y + .5f) / scale - .5f;
            for (unsigned x = 0; x < wide; ++x)
                for (unsigned c = 0; c < 3; ++c)
                    row[x * 3 + c] = linear().add_linear(row[x * 3 + c],
                        bloom_layer_sample(bloomLayer.data(), width, height, (layout.outX + x + .5f) / scale - .5f, ny, c));
        };

        std::vector<std::uint8_t> top, bottom;
        if (downsample) {
            top.resize(std::size_t(wide) * 3);
            bottom.resize(top.size());
        }
        RGBDifference edges;
        wchar_t label[90];
        swprintf(label, std::size(label), L"%ls-tiles%ux%u-%us%ls", tag.c_str(), nx, layout.ny, samples, downsample ? L"-down2x" : L"");
        const unsigned outWidth = output_width(), outHeight = output_height();
        // Native pixel of output (0, 0) for the downsampled and 1x outputs (both at native scale).
        const float step = (downsample ? 2.f : 1.f) / scale;
        const int nativeX = int(layout.outX / scale), nativeY = int(layout.outY / scale);
        const bool edgeCheck = step == 1 && (downsample || samples > 1);
        status = save_png_rows(outWidth, outHeight, folder, file, label,
            [&](unsigned y, std::uint8_t *row) -> HRESULT {
                if (cancel.load()) return E_ABORT;
                HRESULT hr = S_OK;
                if (downsample) {
                    hr = stitch(2 * y, top.data());
                    if (SUCCEEDED(hr)) hr = stitch(2 * y + 1, bottom.data());
                    if (SUCCEEDED(hr)) for (unsigned x = 0; x < outWidth; ++x) {
                        for (unsigned c = 0; c < 3; ++c) {
                            const auto pos = x * 6 + c;
                            const auto &lut = linear();
                            const unsigned sum = lut.decode[top[pos]] + lut.decode[top[pos + 3]] +
                                                 lut.decode[bottom[pos]] + lut.decode[bottom[pos + 3]];
                            row[x * 3 + c] = lut.encode[(sum + 2) / 4];
                            const float px = (layout.outX + 2 * x + 1.f) / scale;
                            const float py = (layout.outY + 2 * y + 1.f) / scale;
                            if (!plane.empty()) plane.apply(row + x * 3 + c, px, py, c);
                            if (addBloom) row[x * 3 + c] = lut.add_linear(row[x * 3 + c],
                                bloom_layer_sample(bloomLayer.data(), width, height, px - .5f, py - .5f, c));
                        }
                    }
                } else {
                    hr = stitch(y, row);
                    if (SUCCEEDED(hr) && !plane.empty()) {
                        const float ny = (layout.outY + y + .5f) / scale;
                        for (unsigned x = 0; x < wide; ++x)
                            for (unsigned c = 0; c < 3; ++c) plane.apply(row + x * 3 + c, (layout.outX + x + .5f) / scale, ny, c);
                    }
                    if (SUCCEEDED(hr) && addBloom) add_bloom_virtual(y, row);
                }
                if (SUCCEEDED(hr) && edgeCheck && !reference.pixels.empty() && nativeY + y + 1 < height) {
                    for (unsigned x = 0; x + 1 < outWidth && nativeX + x + 1 < width; ++x) {
                        const auto *p = reference.pixels.data() + 4 * (std::size_t(nativeY + y) * width + nativeX + x);
                        if (edge_pixel(p, p + 4, p + width * 4)) edges.add(p, row + x * 3);
                    }
                }
                // Tiles (graded) -> bloom layer -> glow -> vignette and grain -> HUD, the order of the screen.
                if (SUCCEEDED(hr))
                    add_glow(row, outWidth, layout.outX / scale + step * .5f - .5f, layout.outY / scale + step * (y + .5f) - .5f, step);
                if (SUCCEEDED(hr)) apply_positional_row(effects, row, y, outWidth, outHeight, grain_seed());
                // The HUD as on screen: native pixels for 1x and down2x, sampled between them for 2x/3x.
                if (SUCCEEDED(hr))
                    add_hud(row, outWidth, layout.outX / scale + step * .5f - .5f,
                            layout.outY / scale + step * (y + .5f) - .5f, step);
                rows.store(y + 1);
                return hr;
            }, &cancel);
        if (edgeCheck) report_diff("AA edge-only difference vs native", layout.scale, samples, edges);
        if (SUCCEEDED(status)) panel::log_line(("PNG saved: " + path_utf8(file)).c_str());
        char details[240];
        snprintf(details, sizeof details, "Tile capture output %ux%u region %d,%d %ux%u tiles %ux%u guard=%ux%u spool=%llu bytes bloom=%s hud=%s",
                 outWidth, outHeight, layout.outX, layout.outY, wide, high, nx, layout.ny, guardX, guardY,
                 static_cast<unsigned long long>(tileSize * count), addBloom ? "native layer added" : "tile-rendered", hudLayer.empty() ? "none" : "native layer added");
        panel::log_line(details);
    } catch (const std::bad_alloc &) {
        status = E_OUTOFMEMORY;
    }
    report_capture_cost(started, captureBytes, sumBytes);
    result.store(status);
}
}
