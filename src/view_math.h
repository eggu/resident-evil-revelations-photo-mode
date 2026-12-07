#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "camera.h"
#include "tile_math.h"

// Matrices of Resident Evil Revelations (MT Framework 2): row vectors (clip = world * view * proj), right-handed
// (the perspective builder 0x8f0e40 writes P[2][3] = -1 from the constant at 0xfebbe4).
namespace photo {
// Reference right-handed look-at (D3DXMatrixLookAtRH layout); the game's own 0x8f1f60 is used in game, this one
// only checks that the decode below and the game agree.
inline void look_at_rh(float *m, Vec eye, Vec target, Vec up) {
    const auto normalize = [](Vec v) { const float l = std::sqrt(v.dot(v)); return l > 0 ? v * (1 / l) : v; };
    const Vec z = normalize(eye - target), x = normalize(up.cross(z)), y = z.cross(x);
    const float values[16] = {x.x, y.x, z.x, 0, x.y, y.y, z.y, 0, x.z, y.z, z.z, 0, -x.dot(eye), -y.dot(eye), -z.dot(eye), 1};
    for (int i = 0; i < 16; ++i) m[i] = values[i];
}

// Camera pose from a rigid row-vector view matrix and a perspective projection: the eye, a target `distance`
// ahead, the view's up axis and the vertical FOV in degrees (P[1][1] = cot(FOV / 2)).
inline bool pose_from_matrices(const float *v, const float *p, float distance, Pose &out) {
    if (std::fabs(v[3]) > 1e-3f || std::fabs(v[7]) > 1e-3f || std::fabs(v[11]) > 1e-3f || std::fabs(v[15] - 1) > 1e-3f ||
        !(p[5] > 0) || !std::isfinite(p[5]))
        return false;
    const Vec right{v[0], v[4], v[8]}, up{v[1], v[5], v[9]}, back{v[2], v[6], v[10]};
    for (const Vec &axis : {right, up, back})
        if (std::fabs(axis.dot(axis) - 1) > 1e-2f) return false;
    const Vec eye = (right * v[12] + up * v[13] + back * v[14]) * -1;
    out = {eye, up, eye - back * distance, 2 * std::atan(1 / p[5]) / rad};
    return std::isfinite(eye.x) && std::isfinite(eye.y) && std::isfinite(eye.z) && out.fov > 0 && out.fov < 180;
}

inline bool matrices_close(const float *a, const float *b, float tolerance) {
    for (int i = 0; i < 16; ++i)
        if (!(std::fabs(a[i] - b[i]) <= tolerance * (1 + std::fabs(b[i])))) return false;
    return true;
}

// The game's projection with the free camera's vertical FOV: column 0 and 1 scale together, so the aspect, the
// clip planes and any engine offset stay as the game built them.
inline bool projection_with_fov(float *m, float fovDegrees) {
    if (!(m[5] > 0) || !(fovDegrees > 0 && fovDegrees < 180) || m[15] != 0 || std::fabs(m[11]) != 1) return false;
    const float scale = 1 / std::tan(fovDegrees * rad * .5f) / m[5];
    for (int row = 0; row < 4; ++row) m[row * 4] *= scale, m[row * 4 + 1] *= scale;
    return true;
}

// The projection probe renders the top-left quarter enlarged twice. Mean abs difference (BGRA, per channel)
// between the probe shrunk by half and each quarter of the reference (0 top-left, 1 top-right, 2 bottom-left,
// 3 bottom-right). The top-left quarter matching best means the tile rows run as expected; the bottom-left
// means the pass is mirrored vertically.
inline void quadrant_errors(const std::uint8_t *reference, const std::uint8_t *probe, unsigned width, unsigned height, double *errors) {
    const unsigned hw = width / 2, hh = height / 2;
    for (unsigned q = 0; q < 4; ++q) {
        const unsigned ox = (q & 1) * hw, oy = (q >> 1) * hh;
        std::uint64_t sum = 0, count = 0;
        for (unsigned y = 0; y < hh; y += 2)
            for (unsigned x = 0; x < hw; x += 2) {
                const std::uint8_t *r = reference + (std::size_t(oy + y) * width + ox + x) * 4;
                for (unsigned c = 0; c < 3; ++c) {
                    unsigned p = 0;
                    for (unsigned dy = 0; dy < 2; ++dy)
                        for (unsigned dx = 0; dx < 2; ++dx) p += probe[(std::size_t(2 * y + dy) * width + 2 * x + dx) * 4 + c];
                    const int d = int(r[c]) - int((p + 2) / 4);
                    sum += unsigned(d < 0 ? -d : d);
                }
                count += 3;
            }
        errors[q] = count ? double(sum) / count : 1e9;
    }
}
enum class ProbeResult { Expected, Mirrored, NoMatch };
inline ProbeResult probe_result(const double *errors) {
    unsigned best = 0;
    for (unsigned q = 1; q < 4; ++q)
        if (errors[q] < errors[best]) best = q;
    double second = 1e18;
    for (unsigned q = 0; q < 4; ++q)
        if (q != best && errors[q] < second) second = errors[q];
    // The match must stand out: a static or uniform scene gives no evidence either way.
    if (!(errors[best] * 1.5 + 1 < second)) return ProbeResult::NoMatch;
    return best == 0 ? ProbeResult::Expected : best == 2 ? ProbeResult::Mirrored : ProbeResult::NoMatch;
}

// Tiles without guard bands: tile `index` (row-major from the top left) of a grid x grid enlargement maps
// one to one onto output pixels.
inline TileLayout plain_grid(unsigned width, unsigned height, unsigned grid) {
    TileLayout l;
    l.width = width, l.height = height, l.scale = l.nx = l.ny = grid;
    l.outW = width * grid, l.outH = height * grid;
    return l;
}
}
