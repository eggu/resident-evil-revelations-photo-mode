#pragma once
#include <d3d9.h>
#include "grading.h"

namespace photo {
void release_grade_resources();
// Once a frame on the render thread: starts the shader compile (its own thread) and, once it is done, creates the
// shaders and state block for this device, so turning the grade on does not compile or create them.
void warm_grade(IDirect3DDevice9 *device);
// frame: the photo frame in screen uv (x, y, width, height); positional draws vignette and grain.
HRESULT draw_grade(IDirect3DDevice9 *device, const Grade &grade, const float *frame, bool positional);
}
