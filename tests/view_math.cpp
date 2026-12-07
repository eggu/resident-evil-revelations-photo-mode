#include "../src/view_math.h"
#include "../src/lens.h"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <vector>

static void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}
static bool near(float a, float b, float tolerance = 1e-3f) { return std::fabs(a - b) <= tolerance; }

static void perspective(float *m, float fovDegrees, float aspect) {
    const float ys = 1 / std::tan(fovDegrees * photo::rad / 2), zn = 10, zf = 50000, q = zf / (zn - zf);
    const float values[16] = {ys / aspect, 0, 0, 0, 0, ys, 0, 0, 0, 0, q, -1, 0, 0, zn * q, 0};
    for (int i = 0; i < 16; ++i) m[i] = values[i];
}
static void project(const float *view, const float *proj, photo::Vec p, float &x, float &y) {
    float v[4] = {}, c[4] = {};
    const float w[4] = {p.x, p.y, p.z, 1};
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) v[j] += w[i] * view[i * 4 + j];
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) c[j] += v[i] * proj[i * 4 + j];
    x = c[0] / c[3], y = c[1] / c[3];
}

int main() {
    using namespace photo;
    float view[16], proj[16];
    const Vec eye{120, 160, -300}, target{400, 140, 900}, up{0, 1, 0};
    look_at_rh(view, eye, target, up);
    perspective(proj, 50, 2.39f);

    Pose pose;
    check(pose_from_matrices(view, proj, 100, pose), "decode accepts a rigid right-handed view");
    check(near(pose.eye.x, eye.x) && near(pose.eye.y, eye.y) && near(pose.eye.z, eye.z), "decoded eye");
    check(near(pose.fov, 50, 1e-2f), "decoded vertical FOV");
    float again[16];
    look_at_rh(again, pose.eye, pose.target, pose.up);
    check(matrices_close(again, view, 1e-4f), "decoded pose rebuilds the same view");

    Camera camera{};
    Settings settings;
    check(camera.seed(pose, settings), "free camera seeds from the decoded pose");
    const Pose stepped = camera.pose();
    look_at_rh(again, stepped.eye, stepped.target, stepped.up);
    check(matrices_close(again, view, 1e-3f), "seeded free camera keeps the game view");

    float bad[16];
    for (int i = 0; i < 16; ++i) bad[i] = view[i];
    bad[3] = .5f;
    check(!pose_from_matrices(bad, proj, 100, pose), "column-vector or skewed view is refused");

    float zoomed[16];
    for (int i = 0; i < 16; ++i) zoomed[i] = proj[i];
    check(projection_with_fov(zoomed, 25), "FOV change on a perspective");
    check(near(zoomed[5], 1 / std::tan(12.5f * rad), 1e-4f) && near(zoomed[0] / zoomed[5], proj[0] / proj[5], 1e-5f),
          "FOV change keeps the aspect");
    check(zoomed[10] == proj[10] && zoomed[14] == proj[14], "FOV change keeps the clip planes");

    // A 2x2 grid: the top-left tile shows the top-left quarter, enlarged twice.
    const auto layout = plain_grid(1920, 1080, 2);
    check(layout_valid(layout) && layout.count() == 4 && layout.outW == 3840, "plain grid layout");
    const Vec point{300, 200, 600};
    float x, y, tx, ty;
    project(view, proj, point, x, y);
    float tile[16];
    for (int i = 0; i < 16; ++i) tile[i] = proj[i];
    check(tile_projection(tile, layout, 0, 0, 1), "tile projection on the game's matrix");
    project(view, tile, point, tx, ty);
    check(near(tx, 2 * x + 1, 1e-4f) && near(ty, 2 * y - 1, 1e-4f), "top-left tile maps NDC (-1..0, 0..1) to the screen");
    const auto rect = layout_rect(layout, 3);
    check(rect.left == 1920 && rect.top == 1080 && rect.width == 1920 && rect.height == 1080, "tiles meet without guards");

    // The lens keeps the focus plane fixed on the game's right-handed projection.
    float lens[16];
    for (int i = 0; i < 16; ++i) lens[i] = proj[i];
    const float focus = 500;
    check(aperture_projection(lens, 3, -2, focus), "aperture shear accepted");
    const Vec forward = (target - eye) * (1 / std::sqrt((target - eye).dot(target - eye)));
    const Vec focal = eye + forward * focus;
    float fx, fy, lx, ly;
    project(view, proj, focal, fx, fy);
    project(view, lens, focal, lx, ly);
    check(near(fx, lx, 1e-4f) && near(fy, ly, 1e-4f), "focus plane stays on the same pixels");
    // Quadrant probe: a reference with four distinct quarters and a probe that is its top-left quarter, twice as big.
    const unsigned W = 64, H = 32;
    std::vector<std::uint8_t> ref(W * H * 4), probe(W * H * 4);
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x)
            for (unsigned c = 0; c < 4; ++c) ref[(y * W + x) * 4 + c] = std::uint8_t((x * 7 + y * 13 + c * 50 + (x / 32) * 90 + (y / 16) * 40) & 255);
    const auto fill = [&](bool mirrored) {
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const unsigned sy = mirrored ? H / 2 + y / 2 : y / 2;
                for (unsigned c = 0; c < 4; ++c) probe[(y * W + x) * 4 + c] = ref[(sy * W + x / 2) * 4 + c];
            }
    };
    double errors[4];
    fill(false);
    quadrant_errors(ref.data(), probe.data(), W, H, errors);
    check(probe_result(errors) == ProbeResult::Expected, "probe of the top-left quarter is recognised");
    fill(true);
    quadrant_errors(ref.data(), probe.data(), W, H, errors);
    check(probe_result(errors) == ProbeResult::Mirrored, "a vertically mirrored pass is recognised");
    probe = ref;
    std::fill(probe.begin(), probe.end(), 128);
    std::fill(ref.begin(), ref.end(), 128);
    quadrant_errors(ref.data(), probe.data(), W, H, errors);
    check(probe_result(errors) == ProbeResult::NoMatch, "a uniform frame gives no evidence");
    return 0;
}
