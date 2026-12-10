#include <cassert>
#include <cmath>
#include "../src/placement.h"

static bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

int main() {
    // A character facing +X (its Z axis along world X), standing at (100, 0, 50).
    const float world[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 100, 0, 50, 1};
    float out[16];
    // Zero gives the matrix back.
    photo::apply_move(photo::placement_move(world, {}), world, out);
    for (int i = 0; i < 16; ++i) assert(near(out[i], world[i]));
    // An offset moves the translation only.
    photo::Placement shift;
    shift.x = 10, shift.y = -5;
    photo::apply_move(photo::placement_move(world, shift), world, out);
    assert(near(out[12], 110) && near(out[13], -5) && near(out[14], 50) && near(out[8], 1));
    // A yaw turns about the pivot: the pivot stays, a joint 20 cm ahead stays 20 cm away and stays level.
    photo::Placement turn;
    turn.yaw = 90;
    const auto move = photo::placement_move(world, turn);
    photo::apply_move(move, world, out);
    assert(near(out[12], 100) && near(out[14], 50) && near(std::hypot(out[8], out[10]), 1) && near(out[9], 0));
    float joint[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 120, 30, 50, 1};
    photo::apply_move(move, joint, out);
    assert(near(std::hypot(out[12] - 100, out[14] - 50), 20) && near(out[13], 30));
    // A pitch keeps the axes orthonormal.
    photo::Placement tilt;
    tilt.pitch = 30, tilt.roll = 15;
    photo::apply_move(photo::placement_move(world, tilt), world, out);
    for (int r = 0; r < 3; ++r) assert(near(out[r * 4] * out[r * 4] + out[r * 4 + 1] * out[r * 4 + 1] + out[r * 4 + 2] * out[r * 4 + 2], 1));
    assert(near(out[0] * out[4] + out[1] * out[5] + out[2] * out[6], 0));
    return 0;
}
