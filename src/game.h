#pragma once
#include "camera.h"

// Engine side of the photo mode for Resident Evil Revelations Steam 13298487 (rerev.exe 0x65a78e7e).
namespace game {
struct Status {
    bool cameraHooks, tickHook, hudHook; // installed after the byte checks
    bool gameplay;                       // the main viewport has a camera
    bool online;                         // a network session or online play mode: no world freeze
    bool frozen;                         // the engine pause byte is held by the photo mode
    bool freeCamera;                     // the free camera drives the main viewport
    bool decodeFailed;                   // the game view could not be turned into a free camera pose
    unsigned ticks, viewHits, projHits;  // sCamera updates and getter overrides since start
    const char *cameraClass;             // class of the main viewport camera
};

// Byte-checks every site and installs what matches; each feature stays off alone when its site differs.
// MinHook must be initialized.
void install();
Status status();

void request_freeze(bool on);
void set_hud_hidden(bool on);
bool hud_hidden();

// The free camera starts at the current game view (seed). Fails outside gameplay or when the view cannot be
// decoded; the reason shows in status().
bool start_free_camera(photo::Pose &seed);
void stop_free_camera();
// The free camera's pose for the next frames (render thread).
void set_free_pose(const photo::Pose &pose);

// Projection changes for one photo frame: an aperture sample and a tile of a grid. id 0 means none.
struct Shot {
    unsigned id;
    float lensX, lensY, focusW, jitterX, jitterY;
    unsigned grid, tile, width, height;
    bool flipY; // tile rows of a vertically mirrored pass (the projection probe decides)
};
void set_shot(const Shot &shot);
unsigned applied_shot(); // the last shot id the projection getter used
float projection_p00();  // |P00| of the main camera after the free camera FOV (lens radius)
}
