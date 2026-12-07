#include "../src/camera_slots.h"
#include <cstdio>
#include <cstdlib>

static void check(bool passed, const char *name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(1);
    }
    std::printf("PASS %s\n", name);
}

int main() {
    using photo::camera_save_slot;
    using photo::step_camera_slot;
    const bool none[5]{}, all[5]{true, true, true, true, true}, some[5]{true, false, true, false, false};
    check(camera_save_slot(3, all) == 3 && camera_save_slot(2, none) == 2, "the selected slot is saved over");
    check(camera_save_slot(0, some) == 2 && camera_save_slot(0, none) == 1, "without a selection the first empty slot");
    check(camera_save_slot(0, all) == 1 && camera_save_slot(9, all) == 1, "all full and none selected: slot 1");
    check(step_camera_slot(0, none, 1) == 0 && step_camera_slot(2, none, -1) == 0, "no usable camera: nothing (the notice says so)");
    check(step_camera_slot(0, some, 1) == 1 && step_camera_slot(0, some, -1) == 3, "no selection: next from the first, previous from the last");
    check(step_camera_slot(1, some, 1) == 3 && step_camera_slot(3, some, 1) == 1 && step_camera_slot(1, some, -1) == 3,
          "next / previous skip other stages' and empty slots and wrap");
    check(step_camera_slot(2, some, 1) == 1 && step_camera_slot(2, some, -1) == 3, "a selected slot that is not usable starts over");
    const bool one[5]{false, false, false, true, false};
    check(step_camera_slot(4, one, 1) == 4 && step_camera_slot(4, one, -1) == 4, "a single usable camera loads again");
}
