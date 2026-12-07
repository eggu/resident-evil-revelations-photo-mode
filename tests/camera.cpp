#include "../src/camera.h"
#include "../src/lens.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

static void check(bool passed, const char *name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(1);
    }
    std::printf("PASS %s\n", name);
}

static bool near(float a, float b) { return std::fabs(a - b) < 0.001f; }
static bool near(photo::Vec a, photo::Vec b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}

int main() {
    using namespace photo;
    const Settings settings;
    const Pose initial{{10, 20, 30}, {0, 1, 0}, {10, 20, 430}, 55};
    Camera camera{};
    check(camera.seed(initial, settings) && near(camera.pose().eye, initial.eye) &&
          near(camera.pose().target, initial.target) && near(camera.pose().up, initial.up) &&
          near(camera.fov, initial.fov), "seed eye, direction, up and field of view");

    Pose invalid = initial;
    invalid.target = invalid.eye;
    check(!camera.seed(invalid, settings), "reject zero-length aim");
    invalid = initial;
    invalid.eye.x = std::numeric_limits<float>::quiet_NaN();
    check(!camera.seed(invalid, settings), "reject non-finite aim");

    camera.step({1, 0, 0, 0, 0, 0, 0, false}, 0.1f, settings);
    check(near(camera.eye, Vec{10, 20, 65}), "move forward in the viewing direction");
    camera.step({0, 1, -1, 0, 0, 0, 0, false}, 0.1f, settings);
    Vec delta = camera.eye - Vec{10, 20, 65};
    check(delta.x < 0 && delta.y < 0 && near(delta.dot(delta), 35 * 35),
          "move right and down at normalized diagonal speed");

    Vec before = camera.eye;
    camera.step({0, 0, 1, 0, 0, 0, 0, true}, 0.4f, settings);
    check(near(camera.eye - before, Vec{0, 105, 0}), "fast climb with a capped frame time");
    camera.step({0, 0, 0, 0, 0, 200, -200, false}, 0.02f, settings);
    check(near(camera.yaw, -30 * rad) && near(camera.pitch, 30 * rad),
          "mouse right and up turn the view right and up");

    camera.step({0, 0, 0, 1, 0, 0, 0, false}, 0.1f, settings);
    auto up = camera.pose().up;
    check(near(camera.roll, 6.5f * rad) && near(up.dot(up), 1) && near(up.dot(camera.forward()), 0) &&
          up.dot(camera.right()) > 0, "roll keeps an orthonormal basis");
    Pose rolled = camera.pose();
    check(camera.seed(rolled, settings) && near(camera.pose().up, rolled.up),
          "seed preserves the native roll");

    for (int i = 0; i < 64; ++i) camera.step({0, 0, 0, 0, 1, 2048, -2048, false}, 0.1f, settings);
    check(near(camera.pitch, 89 * rad) && std::fabs(camera.yaw) <= 180 * rad &&
          near(camera.fov, settings.maxFov), "cap upward pitch and wide FOV and wrap yaw");
    for (int i = 0; i < 64; ++i) camera.step({0, 0, 0, 0, -1, 0, 2048, false}, 0.1f, settings);
    check(near(camera.pitch, -89 * rad) && near(camera.fov, settings.minFov),
          "cap downward pitch and narrow FOV");
    Settings custom = settings;
    custom.initialFov = 95;
    custom.maxFov = 85;
    check(camera.seed(initial, custom) && near(camera.fov, 85), "saved initial FOV respects limits");
    Camera lens{};
    check(lens.seed(initial, settings), "seed lens for wheel zoom");
    Input wheel{};
    wheel.wheel = 1;
    lens.step(wheel, 0.016f, settings);
    check(lens.fov > lens.targetFov && lens.fov < initial.fov, "wheel sets a zoom target and interpolates");
    for (int i = 0; i < 30; ++i) lens.step({}, 0.1f, settings);
    check(near(zoom_ratio(lens.referenceFov, lens.fov), std::exp(settings.zoomStep)), "one wheel step changes optical power");
    check(stick_axis(4000, .2f) == 0 && near(stick_axis(32767, .2f), 1) &&
          near(stick_axis(-32768, .2f), -1), "pad deadzone and signed endpoints");
    auto normal = lens, inverted = lens;
    Input pad{};
    pad.padY = 1;
    normal.step(pad, .1f, settings);
    Settings invertedSettings = settings;
    invertedSettings.invertPadY = true;
    inverted.step(pad, .1f, invertedSettings);
    check(normal.pitch > 0 && inverted.pitch < 0, "pad vertical look supports inversion");
    const Pose movedGameplay{{50, 80, 110}, {0, .8f, .6f}, {450, 80, 110}, 66};
    check(lens.reset(movedGameplay, nullptr, custom) && near(lens.pose().eye, movedGameplay.eye) &&
          near(lens.pose().target, movedGameplay.target) && near(lens.pose().up, movedGameplay.up),
          "camera reset adopts the current native eye, direction and roll");
    check(near(lens.fov, 66) && near(lens.targetFov, 66) && near(zoom_ratio(lens.referenceFov, lens.fov), 1),
          "camera reset clears zoom and restores native FOV despite a configured initial FOV");
    check(lens.reset(movedGameplay, &initial, custom) && near(lens.pose().eye, initial.eye) &&
          near(lens.pose().up, initial.up) && near(lens.fov, initial.fov),
          "frozen camera reset uses the pose saved before the world stopped");
    check(!lens.reset(invalid, nullptr, settings) && near(lens.pose().eye, initial.eye),
          "invalid reset pose leaves camera undisturbed");
    auto tele = settings;
    const float projectionAspect = 3440.f / 1440;
    tele.minFov = vertical_fov_for_focal_length(150, projectionAspect);
    check(lens.seed(initial, tele), "seed the camera for continuous telephoto zoom");
    for (int i = 0; i < 100; ++i) lens.step(wheel, .1f, tele);
    const float p00 = 1.f / (projectionAspect * std::tan(lens.fov / 114.591559f));
    check(near(focal_length_35mm(p00), 150) && lens.targetFov == tele.minFov,
          "repeated wheel input reaches 150mm and stops there");
    std::puts("23 checks passed");
}
