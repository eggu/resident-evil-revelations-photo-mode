#pragma once
#include <d3d9.h>

// Lens samples are summed on the GPU in linear light (a ping-pong pair of float targets), so a
// depth of field photo reads the back buffer once per tile instead of once per sample.
namespace photo {
// Adds the current back buffer; reset starts a new sum.
HRESULT accumulate_back_buffer(IDirect3DDevice9 *device, bool reset);
// Writes the weighted average back into the back buffer (sRGB).
HRESULT show_accumulation(IDirect3DDevice9 *device);
unsigned accumulated_samples();
void release_accumulation();
}
