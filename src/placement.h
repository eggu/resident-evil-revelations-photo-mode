#pragma once
#include <cmath>

// Character placement while the world is frozen: a rigid move of every world matrix of a character (model,
// joints, attached units). Matrices are row-vector 4x4 (rows: X, Y, Z axes, translation), as the engine keeps them.
namespace photo {
// Centimetres along the world axes; degrees about the character's own up (yaw), right (pitch) and forward (roll).
struct Placement { float x = 0, y = 0, z = 0, yaw = 0, pitch = 0, roll = 0; };
constexpr float placementMoveLimit = 300, placementAngleLimit = 180;
inline bool placement_zero(const Placement &p) { return !p.x && !p.y && !p.z && !p.yaw && !p.pitch && !p.roll; }

struct Mat3 { float m[3][3]; };
inline Mat3 mul(const Mat3 &a, const Mat3 &b) {
    Mat3 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

// The move for one character: world rotation about the pivot, then the offset.
struct RigidMove { Mat3 rotation; float pivot[3], offset[3]; };

// `world` is the character's own world matrix before the move: its axes give the local frame and its
// translation the pivot.
inline RigidMove placement_move(const float *world, const Placement &p) {
    constexpr float k = 3.14159265f / 180;
    Mat3 basis{};
    for (int r = 0; r < 3; ++r) {
        const float *row = world + r * 4;
        const float length = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
        for (int c = 0; c < 3; ++c) basis.m[r][c] = length > 0 ? row[c] / length : float(r == c);
    }
    Mat3 inverse{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) inverse.m[r][c] = basis.m[c][r];
    const float cy = std::cos(p.yaw * k), sy = std::sin(p.yaw * k), cp = std::cos(p.pitch * k), sp = std::sin(p.pitch * k);
    const float cr = std::cos(p.roll * k), sr = std::sin(p.roll * k);
    const Mat3 yaw{{{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}}}, pitch{{{1, 0, 0}, {0, cp, sp}, {0, -sp, cp}}},
               roll{{{cr, sr, 0}, {-sr, cr, 0}, {0, 0, 1}}};
    RigidMove move{mul(mul(inverse, mul(mul(roll, pitch), yaw)), basis), {world[12], world[13], world[14]}, {p.x, p.y, p.z}};
    return move;
}

inline void apply_move(const RigidMove &move, const float *in, float *out) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            out[r * 4 + c] = in[r * 4] * move.rotation.m[0][c] + in[r * 4 + 1] * move.rotation.m[1][c] + in[r * 4 + 2] * move.rotation.m[2][c];
        out[r * 4 + 3] = in[r * 4 + 3];
    }
    const float d[3] = {in[12] - move.pivot[0], in[13] - move.pivot[1], in[14] - move.pivot[2]};
    for (int c = 0; c < 3; ++c)
        out[12 + c] = d[0] * move.rotation.m[0][c] + d[1] * move.rotation.m[1][c] + d[2] * move.rotation.m[2][c] + move.pivot[c] + move.offset[c];
    out[15] = in[15];
}
}
