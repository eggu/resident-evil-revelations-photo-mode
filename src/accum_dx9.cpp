#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <array>
#include <cstdio>
#include <cstring>
#include "accum_dx9.h"
#include "panel.h"

namespace photo {
namespace {
IDirect3DDevice9 *owner;
IDirect3DTexture9 *frame, *sums[2], *keptSums[2];
IDirect3DPixelShader9 *addShader, *keptShader, *resolveShader;
IDirect3DStateBlock9 *states;
D3DSURFACE_DESC size{};
D3DFORMAT sumFormat = D3DFMT_UNKNOWN;
unsigned current, count;
float highlight; // the running sum's highlight boost strength
float fringeSide; // of the running sum, for the resolve
HRESULT shaderStatus = S_FALSE;

template<class T> void release(T *&object) {
    if (object) object->Release();
    object = nullptr;
}

// A sample's weight falls with its brightness (a "Karis" average), so a highlight that lands in
// only a few lens samples does not leave bright copies in the blur.
// Swirl: the lens samples cover a widened opening (reach). The picture centre accepts the unit disc (a normal bokeh);
// toward the edges a pixel accepts an ellipse squeezed along the radius and stretched around the centre up to the
// reach, so the bokeh there turns into arcs around the centre (swirly lenses). Shapes are tested on the unit disc.
// Cat eye: toward the edges a pixel accepts only the lens positions inside a second unit circle shifted out along the
// radius (the lens barrel clipping the opening), so the bokeh there is lens-shaped, flattened toward the centre. With
// swirl it clips the swirl's ellipse, which is squeezed that much less: the two together are as thin as the thinner one
// alone (both in full left no lens sample at the corners).
// Tint: the colour fringe drops channels of the samples at the rim of the pixel's own bokeh. How many it drops differs
// over the picture (swirl, cat eye), so the weight those channels keep is summed per pixel too (keptMain).
constexpr char addSource[] = R"(
sampler2D previous : register(s0);
sampler2D scene : register(s1);
float4 control : register(c0); // x: keep the previous sum, y: picture aspect, z: highlight (Karis) weighting, w: cat eye
float4 tint : register(c1);    // x: 1 green edges, -1 magenta, 0 none, y: rim that keeps every channel, w: highlight boost strength
float4 lens : register(c2);    // xy: unit-disc lens position (y up, scaled by the reach), z: swirl, w: reach
float4 window : register(c3);  // the tile in the whole picture: left, top, width, height
float4 frame : register(c4);   // the photo frame in the whole picture (same units)
// The sample's light, its weight (w) and the part of the weight the fringe leaves the channels at the rim.
float4 lensSample(float2 uv, out float kept) {
    float3 srgb = saturate(tex2D(scene, uv).rgb);
    float3 rgb = lerp(srgb / 12.92, pow((srgb + .055) / 1.055, 2.4), step(.04045, srgb));
    float weight = 1.0 / (1.0 + control.z * dot(rgb, float3(.2126, .7152, .0722)));
    float2 picture = (window.xy + uv * window.zw - frame.xy) / frame.zw;
    float2 p = float2((picture.x - .5) * control.y, .5 - picture.y);
    float d = length(p);
    float edge = saturate((d / (.5 * length(float2(control.y, 1))) - .1) / .9), t = lens.z * edge;
    float squash = lerp(1, .12, t), stretch = lerp(1, lens.w, t);
    squash = control.w > 0 ? min(squash / (1 - .65 * edge), 1) : squash;
    float2 n = d > 1e-4 ? p / d : float2(1, 0);
    float2 warped = float2(dot(lens.xy, n) / squash, (lens.x * n.y - lens.y * n.x) / stretch);
    weight *= lens.z > 0 ? saturate((1.04 - dot(warped, warped)) / .08) : 1;
    float2 eye = warped - float2(1.3 * edge, 0);
    weight *= control.w > 0 ? saturate((1.04 - dot(eye, eye)) / .08) : 1;
    rgb /= 1 - tint.w * dot(rgb, float3(.2126, .7152, .0722));
    float keep = tint.x == 0 ? 1 : saturate((tint.y + .03 - length(warped)) / .06);
    kept = weight * keep;
    float3 channels = tint.x > 0 ? float3(keep, 1, keep) : float3(1, keep, 1);
    return float4(rgb * weight * channels, weight);
}
float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float kept;
    float4 light = lensSample(uv, kept);
    return tex2D(previous, uv) * control.x + light;
}
float4 keptMain(float2 uv : TEXCOORD0) : COLOR0 {
    float kept;
    lensSample(uv, kept);
    return tex2D(previous, uv).r * control.x + kept;
}
)";
constexpr char resolveSource[] = R"(
sampler2D sum : register(s0);
sampler2D keptSum : register(s1);
float4 norm : register(c0); // x: colour fringe side (as tint.x), w: highlight boost strength
float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float4 total = tex2D(sum, uv);
    float kept = norm.x == 0 ? total.a : tex2D(keptSum, uv).r;
    float3 weights = norm.x > 0 ? float3(kept, total.a, kept) : float3(total.a, kept, total.a);
    float3 rgb = total.rgb / max(weights, 1e-6);
    rgb = saturate(rgb / (1 + norm.w * dot(rgb, float3(.2126, .7152, .0722))));
    rgb = lerp(rgb * 12.92, 1.055 * pow(rgb, 1.0 / 2.4) - .055, step(.0031308, rgb));
    return float4(rgb, 1);
}
)";
HRESULT compile(IDirect3DDevice9 *device, const char *source, size_t length, IDirect3DPixelShader9 *&shader, const char *entry = "main") {
    using Compile = decltype(&D3DCompile);
    HRESULT result = HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    for (const auto *name : {L"d3dcompiler_47.dll", L"d3dcompiler_43.dll"}) {
        HMODULE library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) continue;
        FARPROC address = GetProcAddress(library, "D3DCompile");
        Compile function{};
        memcpy(&function, &address, sizeof function);
        ID3DBlob *code = nullptr, *errors = nullptr;
        result = function ? function(source, length, "RERev Photo Mode lens", nullptr, nullptr, entry, "ps_3_0",
                                     D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)
                          : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        if (errors && FAILED(result)) panel::log_line(static_cast<const char *>(errors->GetBufferPointer()));
        if (SUCCEEDED(result)) result = device->CreatePixelShader(static_cast<const DWORD *>(code->GetBufferPointer()), &shader);
        release(code);
        release(errors);
        FreeLibrary(library);
        if (SUCCEEDED(result)) return result;
    }
    return result;
}

HRESULT prepare_draw(IDirect3DDevice9 *device) {
    if (owner && owner != device) release_accumulation();
    owner = device;
    return states ? D3D_OK : device->CreateStateBlock(D3DSBT_ALL, &states);
}

void release_sums() {
    for (auto &t : sums) release(t);
    for (auto &t : keptSums) release(t);
}

HRESULT prepare(IDirect3DDevice9 *device, const D3DSURFACE_DESC &desc) {
    const HRESULT prepared = prepare_draw(device);
    if (FAILED(prepared)) return prepared;
    if (shaderStatus == S_FALSE) {
        shaderStatus = compile(device, addSource, sizeof addSource - 1, addShader);
        if (SUCCEEDED(shaderStatus)) shaderStatus = compile(device, addSource, sizeof addSource - 1, keptShader, "keptMain");
        if (SUCCEEDED(shaderStatus)) shaderStatus = compile(device, resolveSource, sizeof resolveSource - 1, resolveShader);
    }
    if (FAILED(shaderStatus)) return shaderStatus;
    if (frame && desc.Width == size.Width && desc.Height == size.Height && desc.Format == size.Format) return D3D_OK;
    release(frame);
    release_sums();
    HRESULT result = device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT,
                                           &frame, nullptr);
    if (FAILED(result)) return result;
    for (const D3DFORMAT format : {D3DFMT_A32B32G32R32F, D3DFMT_A16B16G16R16F}) {
        result = device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &sums[0], nullptr);
        if (SUCCEEDED(result)) result = device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, format,
                                                              D3DPOOL_DEFAULT, &sums[1], nullptr);
        if (SUCCEEDED(result)) {
            sumFormat = format;
            break;
        }
        release(sums[0]);
        release(sums[1]);
    }
    if (FAILED(result)) return result;
    size = desc;
    char line[120];
    if (panel::verbose_log()) {
        snprintf(line, sizeof line, "Lens accumulation targets %ux%u format=%s", desc.Width, desc.Height,
                 sumFormat == D3DFMT_A32B32G32R32F ? "RGBA32F" : "RGBA16F");
        panel::log_line(line);
    }
    return D3D_OK;
}

// Only the colour fringe needs the second pair of sums.
HRESULT prepare_kept(IDirect3DDevice9 *device) {
    const D3DFORMAT format = sumFormat == D3DFMT_A16B16G16R16F ? D3DFMT_R16F : D3DFMT_R32F;
    HRESULT result = D3D_OK;
    for (auto &t : keptSums)
        if (SUCCEEDED(result) && !t)
            result = device->CreateTexture(size.Width, size.Height, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &t, nullptr);
    return result;
}

// Draws one full-screen quad into `target`, then restores the engine's targets and states.
HRESULT draw(IDirect3DDevice9 *device, IDirect3DSurface9 *target, IDirect3DPixelShader9 *shader,
             IDirect3DTexture9 *first, IDirect3DTexture9 *second, const float *constants,
             IDirect3DTexture9 *third = nullptr, unsigned constantCount = 1) {
    D3DVIEWPORT9 viewport{};
    D3DSURFACE_DESC targetSize{};
    HRESULT result = target->GetDesc(&targetSize);
    if (SUCCEEDED(result)) result = device->GetViewport(&viewport);
    if (FAILED(result)) return result;
    result = states->Capture();
    if (FAILED(result)) return result;
    std::array<IDirect3DSurface9 *, 4> rt{};
    device->GetRenderTarget(0, &rt[0]);
    for (DWORD i = 1; i < rt.size(); ++i) device->GetRenderTarget(i, &rt[i]);
    IDirect3DSurface9 *depth = nullptr;
    device->GetDepthStencilSurface(&depth);
    const auto quad = [&]() -> HRESULT {
        HRESULT hr = device->SetDepthStencilSurface(nullptr);
        for (DWORD i = 1; SUCCEEDED(hr) && i < rt.size(); ++i)
            if (rt[i]) hr = device->SetRenderTarget(i, nullptr);
        if (SUCCEEDED(hr)) hr = device->SetRenderTarget(0, target);
        if (FAILED(hr)) return hr;
        D3DVIEWPORT9 full{0, 0, targetSize.Width, targetSize.Height, 0, 1};
        device->SetViewport(&full);
        hr = device->BeginScene();
        if (FAILED(hr)) return hr;
        struct Vertex { float x, y, z, rhw, u, v; };
        const float right = float(targetSize.Width) - .5f, bottom = float(targetSize.Height) - .5f;
        const Vertex vertices[] = {{-.5f,-.5f,0,1,0,0}, {right,-.5f,0,1,1,0}, {-.5f,bottom,0,1,0,1}, {right,bottom,0,1,1,1}};
        const D3DRENDERSTATETYPE off[] = {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE,
                                        D3DRS_ALPHABLENDENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_SRGBWRITEENABLE,
                                        D3DRS_CLIPPLANEENABLE};
        for (auto state : off) device->SetRenderState(state, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
        for (DWORD s = 0; s < (third ? 3u : 2u); ++s) {
            device->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            device->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            device->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            device->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
        }
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        hr = device->SetVertexShader(nullptr);
        if (SUCCEEDED(hr)) hr = device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        if (SUCCEEDED(hr)) hr = device->SetTexture(0, first);
        if (SUCCEEDED(hr)) hr = device->SetTexture(1, second);
        if (SUCCEEDED(hr) && third) hr = device->SetTexture(2, third);
        if (SUCCEEDED(hr)) hr = device->SetPixelShader(shader);
        if (SUCCEEDED(hr) && constants) hr = device->SetPixelShaderConstantF(0, constants, constantCount);
        if (SUCCEEDED(hr)) hr = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Vertex));
        const HRESULT end = device->EndScene();
        return FAILED(hr) ? hr : end;
    };
    result = quad();
    for (DWORD i = 0; i < rt.size(); ++i) {
        if (i == 0 || rt[i]) {
            const HRESULT restored = device->SetRenderTarget(i, rt[i]);
            if (SUCCEEDED(result) && FAILED(restored)) result = restored;
        }
        release(rt[i]);
    }
    HRESULT restored = device->SetDepthStencilSurface(depth);
    if (SUCCEEDED(result) && FAILED(restored)) result = restored;
    release(depth);
    restored = states->Apply();
    if (SUCCEEDED(result) && FAILED(restored)) result = restored;
    restored = device->SetViewport(&viewport);
    return FAILED(result) ? result : restored;
}

HRESULT back_buffer(IDirect3DDevice9 *device, IDirect3DSurface9 *&back, D3DSURFACE_DESC &desc) {
    HRESULT result = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(result)) result = back->GetDesc(&desc);
    if (SUCCEEDED(result)) result = prepare(device, desc);
    return result;
}
}

HRESULT accumulate_back_buffer(IDirect3DDevice9 *device, bool reset, const LensWeights &weights) {
    IDirect3DSurface9 *back = nullptr, *input = nullptr, *output = nullptr;
    D3DSURFACE_DESC desc{};
    HRESULT result = back_buffer(device, back, desc);
    if (SUCCEEDED(result)) result = frame->GetSurfaceLevel(0, &input);
    if (SUCCEEDED(result)) result = device->StretchRect(back, nullptr, input, nullptr, D3DTEXF_NONE);
    const unsigned next = current ^ 1;
    if (SUCCEEDED(result)) result = sums[next]->GetSurfaceLevel(0, &output);
    const float constants[20] = {reset ? 0.f : 1.f, weights.aspect, weights.karis, weights.catEye,
                                 weights.fringeSide, weights.fringeLimit, 0, weights.highlight,
                                 weights.lensX, weights.lensY, weights.swirl, weights.reach,
                                 weights.window[0], weights.window[1], weights.window[2], weights.window[3],
                                 weights.frame[0], weights.frame[1], weights.frame[2], weights.frame[3]};
    if (SUCCEEDED(result)) result = draw(device, output, addShader, sums[current], frame, constants, nullptr, 5);
    if (SUCCEEDED(result) && weights.fringeSide != 0) {
        IDirect3DSurface9 *kept = nullptr;
        result = prepare_kept(device);
        if (SUCCEEDED(result)) result = keptSums[next]->GetSurfaceLevel(0, &kept);
        if (SUCCEEDED(result)) result = draw(device, kept, keptShader, keptSums[current], frame, constants, nullptr, 5);
        release(kept);
    }
    if (SUCCEEDED(result)) {
        current = next;
        count = reset ? 1 : count + 1;
        highlight = weights.highlight;
        fringeSide = weights.fringeSide;
    }
    release(output);
    release(input);
    release(back);
    return result;
}

unsigned accumulation_sample_limit() { return sumFormat == D3DFMT_A16B16G16R16F ? 192 : 1024; }

HRESULT show_accumulation(IDirect3DDevice9 *device) {
    if (!count) return S_FALSE;
    IDirect3DSurface9 *back = nullptr;
    D3DSURFACE_DESC desc{};
    HRESULT result = back_buffer(device, back, desc);
    const float norm[4] = {fringeSide, 0, 0, highlight};
    if (SUCCEEDED(result)) result = draw(device, back, resolveShader, sums[current], fringeSide != 0 ? keptSums[current] : nullptr, norm);
    release(back);
    return result;
}

unsigned accumulated_samples() { return count; }

void release_accumulation() {
    release(frame);
    release_sums();
    release(addShader);
    release(keptShader);
    release(resolveShader);
    release(states);
    owner = nullptr;
    shaderStatus = S_FALSE;
    size = {};
    count = current = 0;
}
}
