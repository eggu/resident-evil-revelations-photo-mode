#pragma once
#include <d3d9.h>
#include <string>
#include "grading.h"

// One photo at a time, driven from the game's Present call (render thread) before any overlay is drawn.
namespace shoot {
struct Request {
    unsigned grid = 1;               // 1 = screen resolution, 2..3 = tiles
    bool dof = false;
    float focus = 400, fNumber = 2.8f, boost = 4; // lens.h units
    unsigned maxSamples = 64;
    photo::Grade grade;
    bool hideHud = true;
    unsigned settleFrames = 2;       // presented frames after the getter used a new projection
    std::wstring folder;
};

// Quality photos (tiles or depth of field) need the world frozen and the free camera on; others never do.
bool needs_free_camera(const Request &r);
// Starts a photo; false with the reason in message() when it cannot.
bool start(const Request &r, bool frozenFreeCamera);
void cancel();
// Once a frame at Present, before the panel. Returns true while the colour preview must stay off
// (frames that are summed get the grade once, afterwards).
void frame(IDirect3DDevice9 *device);
bool busy();
bool preview_allowed();
float progress();        // 0..1 while busy
std::string message();   // last result or failure, UTF-8
}
