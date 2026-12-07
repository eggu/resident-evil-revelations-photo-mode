#include "../src/composition.h"
#include "../src/input_route.h"
#include "../src/tile_math.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    const auto portrait = frame_rect(3440, 1440, Aspect::Portrait2x3, 0);
    check(portrait.w == 960 && portrait.h == 1440 && portrait.x == 1240 && portrait.y == 0,
          "2:3 on 3440x1440 is a centred 960x1440 frame");
    const auto left = frame_rect(3440, 1440, Aspect::Portrait2x3, -1), right = frame_rect(3440, 1440, Aspect::Portrait2x3, 1);
    check(left.x == 0 && right.x + right.w == 3440, "the frame slides to either edge");
    const auto threeFour = frame_rect(3440, 1440, Aspect::Portrait3x4, 0);
    check(threeFour.w == 1080 && threeFour.h == 1440, "3:4 portrait uses the full height");
    const auto full = frame_rect(3440, 1440, Aspect::Full, .7f);
    check(full.x == 0 && full.w == 3440 && full.h == 1440, "the full frame ignores the offset");
    const auto square = frame_rect(1080, 1920, Aspect::Square, 0);
    check(square.w == 1080 && square.h == 1080 && square.y == 420, "on a tall screen the frame slides vertically");
    check(guide_fractions(Guide::Thirds)[0] > .33f && guide_fractions(Guide::Golden)[1] > .61f &&
          guide_fractions(Guide::Cross)[0] == .5f, "thirds, golden ratio and centre cross lines");
    Pose level{{0, 100, 0}, {0, 1, 0}, {0, 100, 100}, 60};
    check(std::fabs(pose_roll_degrees(level)) < .01f && horizon_level(pose_roll_degrees(level)), "an upright camera is level");
    Pose tilted = level;
    tilted.up = {-std::sin(.2f), std::cos(.2f), 0}; // right() at yaw 0 is (-1, 0, 0)
    check(std::fabs(pose_roll_degrees(tilted) - 11.459f) < .05f && !horizon_level(pose_roll_degrees(tilted)),
          "a rolled camera reports its roll and is not level");
    const auto strip = fitted_panel(1720, 720, 490, true);
    check(strip.h == 696 && strip.x + strip.w == 1708 && strip.y == 12, "the panel spans the screen height at the right edge");
    check(fitted_panel(1720, 720, 490, false).x == 12 && fitted_panel(800, 200, 490, true).h == 250,
          "the panel can sit on the left and keeps a minimum height");
    for (const auto tab : {PanelTab::Capture}) {
        const auto route = camera_input(true, false, true, tab_routes_camera(tab), false, false, true);
        if (!route.movement || !route.look) check(false, "every photo tab keeps camera control with the window open");
    }
    check(!camera_input(true, false, true, tab_routes_camera(PanelTab::Settings), false, false, true).movement,
          "every photo tab keeps camera control with the window open; Settings reserves input");
    // Portrait 2:3 on 3440x1440: 960x1440 native, 2x = 1920x2880 in two tiles, 3x = 2880x4320 in three.
    const auto two = frame_layout(3440, 1440, 2, portrait.x, portrait.y, portrait.w, portrait.h);
    check(two.outW == 1920 && two.outH == 2880 && two.nx == 1 && two.ny == 2 && layout_valid(two),
          "a 2x portrait renders two tiles for 1920x2880");
    const auto three = frame_layout(3440, 1440, 3, portrait.x, portrait.y, portrait.w, portrait.h);
    check(three.outW == 2880 && three.outH == 4320 && three.nx == 1 && three.ny == 3, "a 3x portrait renders three tiles for 2880x4320");
    // The tiles are centred on the frame and cover it completely.
    const auto first = layout_rect(two, 0), last = layout_rect(two, two.count() - 1);
    check(two.tileX + first.left + two.guardX <= two.outX && two.tileX + last.left + last.width - two.guardX >= two.outX + int(two.outW) &&
          two.tileY + first.top + two.guardY <= two.outY && two.tileY + last.top + last.height - two.guardY >= two.outY + int(two.outH),
          "frame tiles cover the whole output region");
    const auto one = frame_layout(3440, 1440, 1, portrait.x, portrait.y, portrait.w, portrait.h);
    check(one.count() == 1 && one.outX == 1240 && one.outW == 960 && one.tileX == 0 && one.guardX == 0,
          "a 1x frame is one unshifted render cropped to the frame");
    // A frame tile's projection maps the frame centre column to its own window.
    float base[16]{1,0,0,0,0,1,0,0,0,0,1,1,0,0,-1,0}, gridded[16];
    std::copy(base, base + 16, gridded);
    check(tile_projection(base, one, 0, 0, 1) && base[8] == 0 && base[9] == 0, "a 1x frame keeps the native projection");
    check(tile_projection(gridded, grid_layout(3440, 1440, 2), 0, 0, 1) && gridded[0] > 1.9f,
          "the full-screen grid is the special case of the layout");
    check(same_stage(105, 105) && !same_stage(105, 106) && !same_stage(-1, -1) && !same_stage(105, -1),
          "a saved camera loads only on the stage it was saved on");
    check(defaultSections == 0x137, "scene, composition, camera, lens, colour and output start open");
    const auto tall23 = frame_layout(3440, 1440, 1, portrait.x, portrait.y, portrait.w, portrait.h, 1440);
    const auto tall34 = frame_layout(3440, 1440, 2, threeFour.x, threeFour.y, threeFour.w, threeFour.h, 1440);
    check(tall23.outW == 1440 && tall23.outH == 2160 && tall23.count() == 2 && layout_valid(tall23),
          "portrait 1x renders a 1440x2160 output from a 1440-pixel-tall screen");
    check(tall34.outW == 2880 && tall34.outH == 3840 && tall34.count() == 3 && layout_valid(tall34),
          "portrait downsample renders extra tiles for a 1440x1920 output");
    check(tile_projection(base, tall23, 0, 0, 1) && std::abs(base[0] - base[5]) < .002f,
          "portrait magnification preserves proportions");
    std::puts("23 checks passed");
}
