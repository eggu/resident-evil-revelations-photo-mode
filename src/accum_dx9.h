#pragma once
#include <d3d9.h>

// Lens samples are summed on the GPU in linear light (a ping-pong pair of float targets), so a
// depth of field photo reads the back buffer once per tile instead of once per sample.
namespace photo {
// Per-sample weights of a lens sample: the colour fringe and, for the swirl, the lens position on the
// opening (radius 1, y up) the pixels accept or not, with the tile's window in the whole picture and its aspect.
struct LensWeights {
    float fringeSide = 0, fringeLimit = 1; // 1 green edges, -1 magenta, 0 none; the rim up to which every channel counts
    float lensX = 0, lensY = 0, swirl = 0;
    float reach = 1; // the swirl's widened opening (swirl_reach)
    float highlight = 0; // highlight_strength: expand before the sum, compress the average
    float catEye = 0; // 1: clip the opening at the frame edges (cat-eye bokeh)
    float karis = 1; // 0: plain average, so shaped bokeh keeps its highlights bright
    float window[4] = {0, 0, 1, 1}; // left, top, width, height (0..1, y down)
    float frame[4] = {0, 0, 1, 1};  // the photo frame in the same units (the swirl and cat eye centre)
    float aspect = 1;               // photo frame width / height
};
// Adds the current back buffer; reset starts a new sum.
HRESULT accumulate_back_buffer(IDirect3DDevice9 *device, bool reset, const LensWeights &weights = {});
// Writes the weighted average back into the back buffer (sRGB).
HRESULT show_accumulation(IDirect3DDevice9 *device);
unsigned accumulated_samples();
// Samples the sum keeps exact: 1024 on 32-bit float targets, 192 when only 16-bit float targets exist.
unsigned accumulation_sample_limit();
void release_accumulation();
}
