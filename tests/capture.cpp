#include "../src/capture.h"
#include "../src/tile_math.h"
#include "../src/input_route.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    check(capture_size(3840, 2160) && !capture_size(7680, 4320) && !capture_size(0, 12),
          "capture dimensions are bounded for a 32-bit process");
    const auto scene = scene_extent({3446, 1472}, {3440, 1440});
    const auto croppedLayout = frame_layout(scene.width, scene.height, 2, 760, 0, 1920, 1440);
    check(scene.width == 3440 && scene.height == 1440 && croppedLayout.height == 1440 &&
          croppedLayout.outW / 2 == 1920 && croppedLayout.outH / 2 == 1440 &&
          scene_extent({3446, 1472}, {2560, 1440}).width == 3446 &&
          scene_extent({3440, 1440}, {3840, 2160}).height == 1440 &&
          scene_extent({3440, 1440}, {}).width == 3440,
          "window padding is excluded from the tile projection and 4:3 output");
    const std::uint8_t bgra[] = {1,2,3,4,5,6,7,8};
    std::uint8_t bgr[6];
    bgr_row(bgr, bgra, 2);
    check(bgr[0] == 1 && bgr[2] == 3 && bgr[3] == 5 && bgr[5] == 7,
          "PNG rows retain color order and discard unspecified alpha");
    check(capture_frame(true, false, true) == CaptureFrame::Arm &&
          capture_frame(false, true, true) == CaptureFrame::Read,
          "capture waits one frame for native HUD suppression");
    check(capture_frame(true, false, false) == CaptureFrame::Idle &&
          capture_frame(false, true, false) == CaptureFrame::Cancel,
          "capture aborts if gameplay ends");
    check(capture_frame(false, true, true, false) == CaptureFrame::Idle,
          "a queued engine buffer is discarded before readback");
    const std::uint8_t second[] = {1,2,3,252,15,6,27,7};
    const auto diff = frame_difference(bgra, second, 2);
    check(diff.meanError == 5 && diff.changed == 1 && diff.large == 1 && diff.maximum == 20,
          "frozen-frame metric ignores alpha and reports RGB error");
    check(frame_difference(bgra, bgra, 2).changed == 0, "identical samples have no change");
    {
        // The widened-cutscene line: 6 black rows in a picture are filled; a black frame or a black top band is not.
        const unsigned w = 64, h = 64;
        std::vector<std::uint8_t> picture(std::size_t(w) * h * 4, 100);
        for (unsigned y = 40; y < 46; ++y) std::fill(picture.begin() + std::size_t(y) * w * 4, picture.begin() + std::size_t(y + 1) * w * 4, 0);
        std::vector<std::uint8_t> black(picture.size(), 0), top(picture.size(), 100);
        std::fill(top.begin(), top.begin() + std::size_t(20) * w * 4, 0);
        unsigned bandStart = 0, bandRows = 0;
        check(find_black_band(picture.data(), w, h, bandStart, bandRows) && bandStart == 40 && bandRows == 6 &&
                  !find_black_band(black.data(), w, h, bandStart, bandRows),
              "the black line probe finds the 6-row line and nothing in a black frame");
        const unsigned filled = fill_black_bands(picture.data(), w, h);
        check(filled == 6 && picture[std::size_t(42) * w * 4] == 100 && fill_black_bands(black.data(), w, h) == 0 &&
                  fill_black_bands(top.data(), w, h) == 0,
              "a thin full-width black line is filled from the rows around it; black frames and bands are left alone");
    }
    {
        // A 2.35:1 cutscene on a 21:9 screen: 26 black columns at both sides; a dark scene is not a pillarbox.
        const unsigned w = 344, h = 40;
        std::vector<std::uint8_t> frame(std::size_t(w) * h * 4, 90);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < 26; ++x)
                for (unsigned c = 0; c < 3; ++c) frame[(std::size_t(y) * w + x) * 4 + c] = frame[(std::size_t(y) * w + w - 1 - x) * 4 + c] = 0;
        std::vector<std::uint8_t> dark(frame.size(), 0), plain(frame.size(), 90);
        auto cropped = frame;
        unsigned cw = w;
        crop_columns(cropped, cw, h, pillarbox_width(frame.data(), w, h));
        auto graded = frame;
        for (std::size_t i = 0; i < graded.size(); i += 4)
            if (!graded[i] && !graded[i + 1] && !graded[i + 2]) graded[i] = graded[i + 1] = graded[i + 2] = 14; // lifted blacks
        check(pillarbox_width(graded.data(), w, h) == 26, "a pillarbox lifted to a flat grey by the colour grade is still found");
        check(cutscene_pillarbox(3440, 1440) == 26 && cutscene_pillarbox(2560, 1440) == 0 && cutscene_pillarbox(3446, 1440) == 29,
              "a cutscene's 40:17 pillarbox follows from the screen size (26 px on 3440x1440, none on 16:9)");
        check(pillarbox_width(frame.data(), w, h) == 26 && pillarbox_width(dark.data(), w, h) == 0 &&
                  pillarbox_width(plain.data(), w, h) == 0 && cw == w - 52 && cropped.size() == std::size_t(cw) * h * 4 && cropped[0] == 90,
              "a cutscene pillarbox is found and cut off; a dark or full frame is left alone");
    }
    {
        // 0.22.42 cutscene log: TV noise over the whole frame passes; one region far above the rest (a character) fails.
        const unsigned px = 4953600;
        FrameDifference noise{};
        noise.meanError = 3.59, noise.large = 163024;
        const std::array<double, 16> spread{3.99, 1.03, .80, 3.56, 4.36, 3.19, 3.71, 4.59, 4.93, 4.13, 4.61, 3.99, 3.45, 3.60, 3.99, 3.52};
        auto local = spread;
        local[5] = 30;
        check(!stable_for_aa(noise, px) && frame_noise_only(noise, px, spread) && !frame_noise_only(noise, px, local),
              "frame noise spread over the picture is accepted, a local change is not");
    }
    check(stable_for_aa({}, 3440 * 1440) && !stable_for_aa(diff, 2),
          "multi-frame capture requires a stable frozen pair");
    float matrix[16]{1,0,0,0,0,1,0,0,0,0,1,-1,0,0,-1,0};
    check(tile_projection(matrix, 200, 100, 1, 0, 0, 4) && matrix[8] == .0025f &&
          matrix[9] == .005f && matrix[11] == -1 && matrix[14] == -1,
          "jitter adds a quarter-pixel shift without changing clip depth");
    check(!tile_projection(matrix, 200, 100, 1, 0, 4, 4) && !tile_projection(matrix, 0, 100, 1, 0, 0, 1),
          "invalid sample index or dimensions are rejected");
    check(tiled_size(3440, 1440, 3) && !tiled_size(7680, 4320, 3),
          "ultrawide 3x3 fits the streaming limit and oversized output is rejected");
    const auto first = tile_rect(3440,1440,3,0), middle = tile_rect(3440,1440,3,4);
    check(first.left == -48 && first.top == -48 && first.width == 3536 && first.height == 1536 &&
          middle.left == 3392 && middle.top == 1392, "virtual tiles cover the exact output with matching 48-pixel guards");
    const auto blend = tile_axis(3440, 3440, 3, 48);
    check(blend.first == 0 && blend.second == 1 && blend.weight >= 126 && blend.weight <= 132 &&
          tile_axis(3430, 3440, 3, 48).weight < blend.weight &&
          tile_axis(3450, 3440, 3, 48).weight > blend.weight, "guard blend crosses the tile boundary smoothly");
    {
        // The crossfade spans the whole guard band with a cosine: near 0 and 256 at its ends, monotonic.
        unsigned previous = 0;
        bool monotonic = true;
        for (unsigned x = 3440 - 48; x < 3440 + 48; ++x) {
            const auto a = tile_axis(x, 3440, 3, 48);
            if (a.weight < previous) monotonic = false;
            previous = a.weight;
        }
        check(monotonic && tile_axis(3440 - 48, 3440, 3, 48).weight < 2 && tile_axis(3440 + 47, 3440, 3, 48).weight > 254 &&
              tile_axis(3440 - 49, 3440, 3, 48).weight == 0 && tile_axis(3440 + 48, 3440, 3, 48).weight == 0,
              "the cosine crossfade covers the 96-pixel band across the boundary");
    }
    float corner[16]{1,0,0,0,0,1,0,0,0,0,1,-1,0,0,-1,0};
    check(tile_projection(corner,3440,1440,2,0,0,1) && corner[0] > 1.9f && corner[8] < 0 &&
          corner[9] > 0 && corner[10] == 1 && corner[11] == -1,
          "upper-left off-center tile scales the full view and preserves clip depth");
    check(std::fabs(render_coord(3440 - 1,3440,3440) - (3440 - 1)) < .001f,
          "screen resolution sampling preserves native pixel centers");
    const std::uint8_t edgeTest[]{32, 2, 3};
    RGBDifference overlap;
    overlap.add(bgra, second);
    overlap.add(bgra + 4, second + 4);
    check(overlap.count == 2 && overlap.changed == 1 && overlap.maximum == 20 && overlap.mean() == 5 &&
          edge_pixel(bgra, bgra, edgeTest), "overlap records mean, maximum and changed pixels");
    std::array<std::uint8_t, 36> center{};
    center[0] = 17;
    std::array<std::uint8_t, 36> white{};
    white.fill(255);
    std::array<std::uint16_t, 27> sums{};
    const LinearSamples linear;
    linear.add(sums.data(), center.data(), 9);
    linear.add(sums.data(), center.data(), 9);
    linear.add(sums.data(), white.data(), 9);
    linear.add(sums.data(), white.data(), 9);
    linear.finish(center.data(), sums.data(), 3, 3, 4, true);
    check(center[0] == 17 && center[16] == 188,
          "AA averages in linear light and preserves the unshifted guard band");
    sums.fill(0);
    for (int i = 0; i < 8; ++i) linear.add(sums.data(), white.data(), 9);
    linear.finish(center.data(), sums.data(), 3, 3, 8, false);
    check(center[0] == 255 && center[16] == 255, "eight white samples accumulate without overflow");
    auto route = camera_input(true, false, true, true, false, false, false);
    check(route.movement && route.pad && route.wheel && !route.look, "outside shooting tab routes controls except mouse look");
    route = camera_input(true, false, true, true, false, false, true);
    check(route.look, "right drag outside shooting tab rotates camera");
    check(!camera_input(true, false, true, true, true, false, true).wheel &&
          !camera_input(true, false, true, true, false, true, true).movement &&
          !camera_input(true, false, true, false, false, false, true).pad,
          "hover, widget editing and the Settings tab each reserve input for the panel");
    check(camera_input(true, false, false, false, false, false, false).look &&
          !camera_input(false, false, false, false, false, false, true).look &&
          !camera_input(true, true, false, false, false, false, true).pad,
          "closed panel preserves free look while focus loss and capture lock suppress camera input");
    float identity[16]{1,0,0,0,0,1,0,0,0,0,1,-1,0,0,-1,0};
    check(tile_projection(identity,3440,1440,1,0,0,1) && identity[0] == 1 && identity[5] == 1 &&
          identity[8] == 0 && identity[9] == 0 && identity[14] == -1,
          "forced zero-offset 1x1 projection is the native transform");
    {
        // Tile b is 6% brighter plus 3 levels over a textured overlap: the fit recovers it and removes the step.
        OverlapMoments m;
        std::vector<OverlapMoments> blocks(4);
        for (unsigned i = 0; i < 4096; ++i) {
            const std::uint8_t base = std::uint8_t(40 + (i * 37) % 160);
            const std::uint8_t a[3] = {base, base, base};
            const std::uint8_t v = std::uint8_t(std::lround(base * 1.06 + 3));
            const std::uint8_t b[3] = {v, v, v};
            m.add(a, b);
            blocks[i / 1024].add(a, b);
        }
        const auto g = fit_gain(m);
        check(std::fabs(g[0].gain - 1 / 1.06f) < .01f && std::fabs(g[0].offset + 3 / 1.06f) < .6f,
              "least squares recovers the brightness gain and offset between tiles");
        const auto seam = check_seam(m, blocks, TileGain{}, g);
        check(seam.stepBefore > 8 && seam.stepAfter < .5 && seam.rms < 1 && !seam.visible,
              "after the gains the boundary step is gone and the seam passes");
        TileGain none{};
        check(check_seam(m, blocks, TileGain{}, none).stepBefore > 8, "the step before the gains is reported");
    }
    {
        // A mean error of 1 to 2 (AA, sub-pixel noise) passes; a ghost (30-level detail mismatch) fails.
        OverlapMoments mild, ghost;
        std::vector<OverlapMoments> mildBlocks(2), ghostBlocks(2);
        for (unsigned i = 0; i < 4096; ++i) {
            const std::uint8_t base = std::uint8_t(60 + (i * 53) % 120);
            const std::uint8_t a[3] = {base, base, base};
            const int noise = int(i % 5) - 2;
            const std::uint8_t b[3] = {std::uint8_t(base + noise), std::uint8_t(base - noise), std::uint8_t(base)};
            mild.add(a, b);
            mildBlocks[i / 2048].add(a, b);
            const std::uint8_t shifted = std::uint8_t(60 + ((i + 7) * 53) % 120);
            const std::uint8_t c[3] = {shifted, shifted, shifted};
            ghost.add(a, c);
            ghostBlocks[i / 2048].add(a, c);
        }
        const auto mildGain = fit_gain(mild);
        check(!check_seam(mild, mildBlocks, TileGain{}, mildGain).visible, "a seam with a mean error of 1 to 2 passes");
        check(check_seam(ghost, ghostBlocks, TileGain{}, fit_gain(ghost)).visible, "a double image at the seam is rejected");
        check(check_seam({}, {}, TileGain{}, TileGain{}).visible, "a seam without overlap cannot pass");
    }
    {
        // 2x2 grid: tile 1 (right) is brighter by 8; tile 2 (below) is fine; tile 3 follows both.
        std::vector<std::array<OverlapMoments, 2>> pairs(4);
        for (unsigned i = 0; i < 2048; ++i) {
            const std::uint8_t v = std::uint8_t(50 + (i * 29) % 150);
            const std::uint8_t p[3] = {v, v, v}, bright[3] = {std::uint8_t(v + 8), std::uint8_t(v + 8), std::uint8_t(v + 8)};
            pairs[1][0].add(p, bright); // 0 -> 1
            pairs[2][1].add(p, p);      // 0 -> 2
            pairs[3][0].add(p, p);      // 2 -> 3
            pairs[3][1].add(bright, p); // 1 -> 3 (raw tile 1 is brighter than tile 3)
        }
        const auto gains = solve_gains(2, 2, pairs);
        check(std::fabs(gains[1][0].offset + 8) < 1 && std::fabs(gains[2][0].offset) < .5 && std::fabs(gains[3][0].offset) < .5 &&
              std::fabs(gains[1][0].gain - 1) < .02f, "the grid solve matches every tile to its corrected neighbours");
        const auto table = gain_tables(gains[1]);
        check(table[0][100] == 92 && table[0][0] == 0 && table[0][255] == 247, "the gain table applies and clamps the correction");
    }
    const TileSettings layout;
    check(layout.character_region(.53f, .52f) && !layout.character_region(.05f, .50f),
          "foreground diagnostics use the chosen normalized rectangle");
    const std::int16_t layer[]{0,0,0, 100,200,-50, 0,0,0, 100,200,-50};
    check(bloom_layer_sample(layer, 2, 2, 0, 0, 0) == 0 && bloom_layer_sample(layer, 2, 2, 1, 1, 1) == 200 &&
          bloom_layer_sample(layer, 2, 2, .5f, 0, 0) == 50 && bloom_layer_sample(layer, 2, 2, -3, 9, 2) == 0,
          "bloom layer sampling interpolates at native pixel centres and clamps outside");
    const LinearSamples lut;
    check(lut.add_linear(128, 0) == 128 && lut.add_linear(255, 500) == 255 && lut.add_linear(10, -9000) == 0 &&
          lut.add_linear(64, 200) > 64,
          "bloom add-back works in linear light and saturates");
    float up[16]{1,0,0,0,0,1,0,0,0,0,1,1,0,0,-1,0}, down[16];
    std::copy(up, up + 16, down);
    check(tile_projection(up, 3440, 1440, 2, 0, 0, 1) && tile_projection(down, 3440, 1440, 2, 0, 0, 1, true) &&
          up[8] == down[8] && up[9] == -down[9] && up[0] == down[0],
          "a vertically mirrored pass gets the opposite vertical tile window and the same horizontal one");
    {
        // Seam lab: two renders of one smooth scene through the vertical tile pair agree in the overlap,
        // and a render that is vertically mis-scaled does not.
        const auto lab = grid_layout(344, 144, 2);
        const auto scene = [](float gx, float gy) { return 128 + 60 * std::sin(gx * .05f) + 50 * std::cos(gy * .07f); };
        const auto render = [&](unsigned index, float yScale) {
            std::vector<std::uint8_t> image(344 * 144 * 4);
            const auto r = layout_rect(lab, index);
            for (unsigned py = 0; py < 144; ++py)
                for (unsigned px = 0; px < 344; ++px) {
                    const float gx = r.left + (px + .5f) * r.width / 344 - .5f;
                    const float gy = r.top + ((py - 72.f) * yScale + 72.f + .5f) * r.height / 144 - .5f;
                    for (unsigned c = 0; c < 3; ++c) image[(py * 344 + px) * 4 + c] = std::uint8_t(scene(gx, gy));
                }
            return image;
        };
        const auto upper = render(0, 1), lower = render(2, 1), stretched = render(2, 1.04f);
        const double good = vertical_seam_error(lab, 0, upper.data(), 2, lower.data(), 1);
        const double bad = vertical_seam_error(lab, 0, upper.data(), 2, stretched.data(), 1);
        check(good >= 0 && good < 1 && bad > 4 * std::max(good, .25), "the seam lab measures vertical overlap agreement");
        const auto equal = layout_guards(3440, 1440, 4, GuardMode::Equal), aspect = layout_guards(3440, 1440, 4);
        const auto window = grid_layout(3440, 1440, 2);
        const auto r0 = layout_rect(window, 0);
        check(equal.x == 48 && equal.y == 48 && aspect.x == 43 && aspect.y == 18 &&
              float(r0.width) / r0.height == 3440.f / 1440.f,
              "aspect guards keep each tile window at the screen ratio (equal horizontal and vertical scale)");
    }
    {
        // A vertical colour gradient overlay (alpha blend) is recovered from a native on/off pair.
        const unsigned w = 320, h = 160;
        std::vector<std::uint8_t> off(w * h * 4), on(w * h * 4);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                for (unsigned c = 0; c < 3; ++c) {
                    const float scene = 40 + 150 * (.5f + .5f * std::sin(x * .31f + y * .17f + c));
                    const float alpha = .45f * y / h, colour = c == 0 ? 220 : c == 1 ? 120 : 40;
                    off[(y * w + x) * 4 + c] = std::uint8_t(scene);
                    on[(y * w + x) * 4 + c] = std::uint8_t(std::lround(alpha * colour + (1 - alpha) * std::uint8_t(scene)));
                }
        const auto layer = fit_plane_layer(on.data(), off.data(), w, h);
        double error = 0;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                for (unsigned c = 0; c < 3; ++c) {
                    std::uint8_t value = off[(y * w + x) * 4 + c];
                    layer.apply(&value, x + .5f, y + .5f, c);
                    error += std::abs(int(value) - int(on[(y * w + x) * 4 + c]));
                }
        check(error / (w * h * 3) < 1.5, "a screen-space colour overlay is refitted from the native frame for tiles");
    }
    check(grade_before_lens_sum(false, false) && !grade_before_lens_sum(true, false) && !grade_before_lens_sum(false, true),
          "the colour grade follows the lens average in the preview and in photos");
    check(arm_warmup(true) > arm_warmup(false) && arm_warmup(false) == 1,
          "a capture that stops the preview waits for the unshifted frame before the stability check");
    check(capture_draws_hud(false, false) && !capture_draws_hud(true, false) && !capture_draws_hud(false, true),
          "a photo shows the HUD as the screen does; combined renders add it back afterwards");
    for (const unsigned width : {2560u, 3440u}) {
        const unsigned height = 1440, pixels = width * height;
        // A frozen scene whose frames differ by +-1 in most pixels (0.12.9 log: mean 1.0, max 11).
        std::vector<std::uint8_t> native(std::size_t(pixels) * 4, 100), again = native, identity = native, shifted = native;
        for (unsigned i = 0; i < pixels; ++i)
            for (unsigned c = 0; c < 3; ++c) {
                again[i * 4 + c] = std::uint8_t(100 + (i + c) % 3 - 1);
                identity[i * 4 + c] = std::uint8_t(100 + (i * 7 + c) % 5 - 2);
                // A projection error moves edges: every 8th column jumps by 60.
                shifted[i * 4 + c] = std::uint8_t((i % width) % 8 ? 100 : 160);
            }
        const auto noise = frame_difference(native.data(), again.data(), pixels);
        check(identity_matches(frame_difference(native.data(), identity.data(), pixels), noise, pixels),
              "the identity render passes within the frozen scene's own frame noise (2560 and 3440 wide)");
        check(!identity_matches(frame_difference(native.data(), shifted.data(), pixels), noise, pixels),
              "a projection error still fails the identity check (2560 and 3440 wide)");
        {
            FrameDifference cutsceneNoise{}, cutsceneIdentity{};
            cutsceneNoise.meanError = .680, cutsceneNoise.large = 939;
            cutsceneIdentity.meanError = 1.393, cutsceneIdentity.large = 900;
            check(identity_matches(cutsceneIdentity, cutsceneNoise, 4878720), "a noisy cutscene identity passes (0.22.50 log)");
            FrameDifference sparkle{}, sparkleIdentity{};
            sparkle.meanError = 2.483, sparkle.large = 9966;
            sparkleIdentity.meanError = 2.722, sparkleIdentity.large = 120000;
            check(identity_matches(sparkleIdentity, sparkle, 4878720), "a cutscene with more noise sparkles in the identity render passes (0.22.52 log)");
        }
        check(identity_matches(frame_difference(native.data(), native.data(), pixels), FrameDifference{}, pixels),
              "a noiseless identity passes");
        // HUD: a 200x60 block in the bottom-left cell, drawn over the scene.
        std::vector<std::uint8_t> hud = again;
        for (unsigned y = height - 100; y < height - 40; ++y)
            for (unsigned x = 40; x < 240; ++x)
                for (unsigned c = 0; c < 3; ++c) hud[(std::size_t(y) * width + x) * 4 + c] = 230;
        std::vector<std::int16_t> layer;
        check(hud_layer(hud.data(), native.data(), pixels, 12, layer) == 200 * 60 && layer.size() == std::size_t(pixels) * 3,
              "the HUD layer keeps the HUD pixels and drops the frame noise");
        const auto cells = grid_errors(native.data(), hud.data(), width, height);
        check(cells[12] > 1 && cells[3] < 1 && cells[15] < 1, "the grid places a HUD difference in its screen region");
        check(hud_layer(again.data(), native.data(), pixels, 12, layer) == 0 && layer.empty(), "no HUD on screen, no layer");
        for (const unsigned scale : {2u, 3u})
            check(layout_valid(grid_layout(width, height, scale)), "2x and 3x tiles are valid at 2560x1440 and 3440x1440");
    }
    {
        CapturePlan plain;
        plain.tiles = 4;
        plain.nativeMegapixels = 3440 * 1440 / 1e6;
        plain.outputMegapixels = 4 * plain.nativeMegapixels;
        const double ms = estimate_capture_ms(plain, 16.7);
        // 0.13.0 at 3440x1440, 2x, no seam lab: armed to tiles done 2.6 s, encode about 4.4 s.
        check(ms > 5000 && ms < 10000, "a 2x photo at 3440x1440 is estimated at 5 to 10 s");
        CapturePlan withHud = plain, diag = plain, two = plain;
        withHud.hudLayer = true;
        diag.diagnostics = true;
        two.nativeMegapixels = 2560 * 1440 / 1e6;
        two.outputMegapixels = 4 * two.nativeMegapixels;
        check(estimate_capture_ms(withHud, 16.7) > ms && estimate_capture_ms(diag, 16.7) > ms && estimate_capture_ms(two, 16.7) < ms,
              "the HUD frame, the diagnostic probes and a larger screen add time");
        CapturePlan lens = plain;
        lens.lensSamples = 48;
        check(estimate_capture_ms(lens, 16.7) > ms + 4 * 48 * 2 * 16.7 * .9, "lens samples count two frames each");
        CapturePlan quick = lens;
        quick.lensFrames = 1;
        check(std::abs(estimate_capture_ms(lens, 16.7) - estimate_capture_ms(quick, 16.7) - 4 * 48 * 16.7) < 1, "a fast lens photo saves one frame per sample");
        TileSettings down;
        down.downsample = true, down.grid = 1;
        const auto fast = down.fast_lens();
        check(fast.render_grid() == 1 && !fast.downsample && down.render_grid() == 2, "a fast lens photo replaces the 2x downsample");
        for (const unsigned portrait : {0u, 1440u}) {
            const auto a = frame_layout(3440, 1440, 1, 1240, 0, 960, 1440, portrait), b = frame_layout(3440, 1440, 2, 1240, 0, 960, 1440, portrait);
            check(a.outW == b.outW / 2 && a.outH == b.outH / 2, "the fast photo has the size of the downsampled one");
        }
        TileSettings large;
        large.grid = 3;
        check(large.fast_lens().render_grid() == 3, "2x and 3x photos keep their tiles");
        check(calibrated_estimate(6000, 5000, 15000) == 18000 && calibrated_estimate(6000, 5000, 100000) == 24000 &&
              calibrated_estimate(6000, 0, 0) == 6000, "the last measured capture corrects the estimate within 0.5x to 4x");
    }
    {
        const auto whole = tile_window(grid_layout(1920, 1080, 1), 0);
        const auto l = grid_layout(1920, 1080, 2);
        const auto first = tile_window(l, 0), last = tile_window(l, l.count() - 1);
        check(whole.x == 0 && whole.y == 0 && whole.w == 1 && whole.h == 1 && first.x < .01f && first.y < .01f &&
              first.w > .4f && first.w < .7f && last.x + last.w > .99f && last.y + last.h > .99f,
              "a tile window places each tile inside the whole picture (the swirl centre is the picture's)");
        const auto crop = photo_frame(frame_layout(3440, 1440, 1, 640, 0, 2160, 1440, 0)), full = photo_frame(grid_layout(1920, 1080, 2));
        check(std::fabs(crop.x - 640.f / 3440) < 1e-4f && std::fabs(crop.w - 2160.f / 3440) < 1e-4f && crop.y == 0 && crop.h == 1 &&
                  full.x == 0 && full.w == 1,
              "the photo frame of a 3:2 crop on a 21:9 screen is its own part of the picture (swirl strength follows the photo)");
    }
    std::puts("64 checks passed");
}
