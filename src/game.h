#pragma once
#include "camera.h"
#include <cstddef>
#include <cstdint>

// Engine side of the photo mode for Resident Evil Revelations (addresses from Steam 13298487, rerev.exe 0x65a78e7e).
// No build check: every site is byte-checked before use, so another build loses only the features whose sites differ.
namespace game {
// The address range lies inside the loaded rerev.exe image (based at 0x400000), so its bytes can be read.
bool image_has(uintptr_t address, size_t size);
struct Status {
    bool cameraHooks, tickHook, renderHook; // installed after the byte checks
    bool gameplay;                          // the main viewport has a camera
    bool online;                            // a network session or online play mode: no world freeze
    bool frozen;                            // the engine pause byte is held by the photo mode
    bool override;                          // the photo camera drives the main viewport (free or fixed)
    unsigned ticks, viewHits, projHits;
    const void *camera;                     // the main viewport camera
    const char *cameraClass;
};

// Byte-checks every site and installs what matches; each feature stays off alone when its site differs.
// MinHook must be initialized.
void install();
Status status();

void request_freeze(bool on);

// The game's own camera pose this frame (decoded from its view and projection and checked against the game's
// look-at). False outside gameplay or when the view is not a look-at.
bool game_pose(photo::Pose &out);
// The photo camera pose drives the main viewport while the override is on (render thread).
void set_override(bool on);
// The view matrix the main viewport renders with this frame (the photo camera's while the override is on).
bool rendered_view(float *out);
void set_pose(const photo::Pose &pose);

// The unit render call (0x4b7360) asks engine::skip_unit for every unit while any skip is wanted.
void set_render_skips(bool any);
}
