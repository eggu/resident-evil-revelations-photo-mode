#include "../src/tracking.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    // Standing figure: feet, knee, hip, chest, neck, head near the axis; a raised hand off the axis.
    const float up[] = {5, 50, 95, 120, 150, 168, 190};
    const float axis[] = {10, 12, 3, 4, 3, 2, 60};
    check(pick_track_joint(up, axis, 7, true) == 5, "head tracking picks the highest joint near the body axis");
    check(pick_track_joint(up, axis, 7, false) == 2, "body tracking picks the joint near 62% of the head height");
    check(pick_track_joint(up, axis, 0, true) == -1, "no joints means no tracking point");
    Pose pose{{0, 150, 0}, {0, 1, 0}, {0, 150, 10}, 60};
    check(std::fabs(view_depth(pose, {30, 160, 400}) - 400) < 1e-3f, "focus is the distance along the view axis");
    check(!focus_changed(400, 401) && focus_changed(400, 410), "tiny focus changes are ignored");
    check(blurPresets[0].fNumber > blurPresets[4].fNumber && blurPresets[0].boost < blurPresets[4].boost,
          "blur presets go from weak to strong");
    float last = 0;
    bool increasing = true;
    for (const auto &preset : blurPresets) {
        const float coc = coc_pixels(lens_radius(1.6f, preset.fNumber, preset.boost), 1.6f, 3440, 200, 0);
        increasing &= coc > last;
        last = coc;
    }
    check(increasing, "each blur preset gives a larger background blur than the previous one");
    std::puts("7 checks passed");
}
