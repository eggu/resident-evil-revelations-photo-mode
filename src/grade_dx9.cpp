#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#include "grade_dx9.h"
#include "glow.h"
#include "panel.h"

namespace photo {
namespace {
IDirect3DDevice9 *owner;
IDirect3DTexture9 *scene;
IDirect3DPixelShader9 *shader;
IDirect3DStateBlock9 *states;
D3DSURFACE_DESC dimensions{};
HRESULT shaderStatus = S_FALSE;
DWORD targets;
// Glow (glow.h): its own status, so a glow failure only drops the glow from the preview.
IDirect3DPixelShader9 *brightShader, *downShader, *blurShader, *compositeShader;
HRESULT glowStatus = S_FALSE;
D3DFORMAT glowFormat = D3DFMT_UNKNOWN;
struct GlowLevel { IDirect3DTexture9 *texture, *scratch; unsigned width, height; };
GlowLevel levels[maxGlowLevel + 1]; // 1 = half size
IDirect3DTexture9 *fields[2];        // blurred diffusion (r) and halation (g) at their level
unsigned fieldLevel[2];

template<class T> void release(T *&object) {
    if (object) object->Release();
    object = nullptr;
}

using Compile = decltype(&D3DCompile);
// Compiles one ps_3_0 shader through the system d3dcompiler into bytecode (no device: runs off the render thread).
HRESULT compile_bytecode(const char *source, std::size_t length, const char *name, std::vector<DWORD> *out) {
    HRESULT result = HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    for (const auto *dll : {L"d3dcompiler_47.dll", L"d3dcompiler_43.dll"}) {
        HMODULE library = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) continue;
        FARPROC address = GetProcAddress(library, "D3DCompile");
        Compile compile{};
        static_assert(sizeof compile == sizeof address);
        memcpy(&compile, &address, sizeof compile);
        ID3DBlob *code = nullptr, *errors = nullptr;
        result = compile ? compile(source, length, name, nullptr, nullptr, "main", "ps_3_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                   &code, &errors)
                         : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        if (errors && FAILED(result)) panel::log_line(static_cast<const char *>(errors->GetBufferPointer()));
        release(errors);
        // Copy the bytecode before the compiler DLL goes: the blob's methods live in it, and a blob kept past
        // FreeLibrary crashed on its first use (0.22.11, GetBufferPointer into the unloaded d3dcompiler).
        if (SUCCEEDED(result) && code) {
            const auto *words = static_cast<const DWORD *>(code->GetBufferPointer());
            out->assign(words, words + code->GetBufferSize() / sizeof(DWORD));
        }
        release(code);
        FreeLibrary(library);
        if (SUCCEEDED(result)) return out->empty() ? E_FAIL : result;
    }
    return result;
}

// Compiled bytecode, kept for the session (device resets only recreate the shaders from it).
struct Bytecode {
    std::vector<DWORD> code; // owned copy: the D3DCompile blob dies with its DLL
    HRESULT status = S_FALSE;
};
Bytecode gradeCode;
Bytecode glowCode[4]; // bright, down, blur, composite
HRESULT compile_grade_bytecode(std::vector<DWORD> *out);
HRESULT compile_glow_bytecode(unsigned index, std::vector<DWORD> *out);

HRESULT create_ps(IDirect3DDevice9 *device, const Bytecode &bytecode, IDirect3DPixelShader9 **out) {
    if (FAILED(bytecode.status)) return bytecode.status;
    return device->CreatePixelShader(bytecode.code.data(), out);
}

double elapsed_ms(const LARGE_INTEGER &start) {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return 1000.0 * double(now.QuadPart - start.QuadPart) / double(frequency.QuadPart);
}

// D3DCompile of the grade shader took about 200 ms on the first frame the grade turned on (PerfLog 0.22.10). It now
// runs once on its own thread when the overlay starts; the render thread waits for it only if the grade is wanted
// before it is done.
HANDLE compiler;
LONG compileStarted;
bool compileJoined; // render thread

DWORD WINAPI compile_all(void *) {
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    gradeCode.status = compile_grade_bytecode(&gradeCode.code);
    for (unsigned i = 0; i < std::size(glowCode); ++i) {
        glowCode[i].status = i && FAILED(glowCode[i - 1].status) ? glowCode[i - 1].status : compile_glow_bytecode(i, &glowCode[i].code);
    }
    char line[120];
    snprintf(line, sizeof line, "Grade shaders compiled off the render thread in %.0f ms (grade 0x%08lx, glow 0x%08lx)",
             elapsed_ms(start), static_cast<unsigned long>(gradeCode.status), static_cast<unsigned long>(glowCode[3].status));
    panel::log_line(line);
    return 0;
}

void start_compile() {
    if (InterlockedExchange(&compileStarted, 1)) return;
    compiler = CreateThread(nullptr, 0, compile_all, nullptr, 0, nullptr);
    if (!compiler) compile_all(nullptr); // no thread: compile here, as before
}

// wait: block until the bytecode is ready (first use before the thread finished). Render thread only.
bool compiled(bool wait) {
    start_compile();
    if (compileJoined) return true;
    if (compiler) {
        if (WaitForSingleObject(compiler, wait ? INFINITE : 0) != WAIT_OBJECT_0) return false;
        CloseHandle(compiler);
        compiler = nullptr;
    }
    compileJoined = true;
    return true;
}

// The glow steps of glow.h on the GPU; constants are filled from the same functions.
constexpr char brightSource[] = R"(
sampler2D scene : register(s0);
float4 size : register(c0);       // source width, height; output width, height
float4 thresholds : register(c1); // diffusion, halation, knee
float luma(float2 uv) {
    float3 s = saturate(tex2D(scene, uv).rgb);
    float3 l = lerp(s / 12.92, pow((s + .055) / 1.055, 2.4), step(.04045, s));
    return dot(l, float3(.2126, .7152, .0722));
}
float2 source(float l) {
    float k = thresholds.z;
    float2 soft = clamp(l - thresholds.xy + k, 0, 2 * k);
    return max(soft * soft / (4 * k), l - thresholds.xy);
}
float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float2 texel = 1 / size.xy;
    float2 base = uv * size.zw * 2 - .5; // centre of source pixel (2x, 2y)
    float2 sum = source(luma(base * texel)) + source(luma((base + float2(1, 0)) * texel)) +
                 source(luma((base + float2(0, 1)) * texel)) + source(luma((base + float2(1, 1)) * texel));
    return float4(sum * .25, 0, 1);
}
)";
constexpr char downSource[] = R"(
sampler2D source : register(s0);
float4 scale : register(c0); // output uv to the shared corner of the 2x2 source pixels
float4 main(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(source, uv * scale.xy); }
)";
constexpr char blurSource[] = R"(
sampler2D source : register(s0);
float4 direction : register(c0); // one texel along the blur, in uv
float4 weights[4] : register(c1);
float4 offsets[4] : register(c5);
float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float4 sum = tex2D(source, uv) * weights[0].x;
    [unroll] for (int i = 1; i <= 12; ++i) {
        float2 d = direction.xy * offsets[i / 4][i % 4];
        sum += weights[i / 4][i % 4] * (tex2D(source, uv + d) + tex2D(source, uv - d));
    }
    return sum;
}
)";
// Film grain on the GPU (film_grain.h on the CPU): float hashes instead of integer ones, the same
// fine + rotated smooth field + clump structure, re-seeded every frame through c11.
#define GRAIN_HLSL R"(
float4 grainSeed : register(c11);
float3 grainHash3(float3 p3) {
    p3 = frac(p3 * float3(.1031, .1030, .0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return frac((p3.xxy + p3.yxx) * p3.zyx);
}
float grainHash1(float3 p3) {
    p3 = frac(p3 * .1031);
    p3 += dot(p3, p3.zyx + 31.32);
    return frac((p3.x + p3.y) * p3.z);
}
float grainGauss(float2 p, float s) {
    float3 h = grainHash3(float3(p, s));
    return (h.x + h.y + h.z - 1.5) * 2;
}
float grainField(float2 q, float s) {
    float2 i = floor(q), f = q - i, w = f * f * (3 - 2 * f);
    float4 k = float4((1 - w.x) * (1 - w.y), w.x * (1 - w.y), (1 - w.x) * w.y, w.x * w.y);
    float4 g = float4(grainGauss(i, s), grainGauss(i + float2(1, 0), s), grainGauss(i + float2(0, 1), s), grainGauss(i + 1, s));
    return dot(k, g) / sqrt(dot(k, k));
}
float grainClump(float2 q, float s) {
    float2 i = floor(q), f = q - i, w = f * f * (3 - 2 * f);
    float a = grainHash1(float3(i, s)), b = grainHash1(float3(i + float2(1, 0), s));
    float c = grainHash1(float3(i + float2(0, 1), s)), d = grainHash1(float3(i + 1, s));
    return lerp(lerp(a, b, w.x), lerp(c, d, w.x), w.y) * 2 - 1;
}
float filmGrain(float2 px, float feature, float s) {
    float fine = grainGauss(floor(px), s);
    float2 r = float2(.8 * px.x - .6 * px.y, .6 * px.x + .8 * px.y);
    float size = max(feature, 1), coarseWeight = saturate(feature - 1), fineWeight = .35 + .65 * (1 - coarseWeight);
    float base = (fineWeight * fine + coarseWeight * grainField(r / size, s + 101)) /
                 sqrt(fineWeight * fineWeight + coarseWeight * coarseWeight);
    return base * (1 + .25 * grainClump(r / (3 * size), s + 211));
}
)"

constexpr char compositeSource[] = GRAIN_HLSL R"(
sampler2D scene : register(s0);
sampler2D diffusion : register(s1);
sampler2D halation : register(s2);
float4 glow : register(c0);      // diffusion and halation strength, halation threshold, knee
float4 tint : register(c1);      // halation colour, share of the local highlight removed
float4 veil : register(c2);      // contrast lowered by full diffusion
float4 vignette : register(c7);  // amount, radius, softness, grain
float4 frame : register(c8);
float4 pixels : register(c9);
float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float4 pixel = tex2D(scene, uv);
    float3 s = saturate(pixel.rgb);
    float3 rgb = lerp(s / 12.92, pow((s + .055) / 1.055, 2.4), step(.04045, s));
    float luma = dot(rgb, float3(.2126, .7152, .0722));
    float soft = clamp(luma - glow.z + glow.w, 0, 2 * glow.w);
    float local = max(soft * soft / (4 * glow.w), luma - glow.z);
    rgb += max(glow.x * tex2D(diffusion, uv).r, 0) * (1 - rgb);
    rgb += glow.y * max(tex2D(halation, uv).g - tint.w * local, 0) * tint.rgb * (1 - rgb);
    rgb = saturate(.18 + (rgb - .18) * (1 - veil.x * max(glow.x, 0)));
    rgb = lerp(rgb * 12.92, 1.055 * pow(rgb, 1.0 / 2.4) - .055, step(.0031308, rgb));
    float2 f = (uv - frame.xy) / frame.zw;
    float2 p = float2((f.x - .5) * pixels.z, f.y - .5);
    float d = length(p) / (.5 * sqrt(pixels.z * pixels.z + 1));
    float t = saturate((d - vignette.y) / max(vignette.z, .01));
    rgb *= 1 - vignette.x * t * t * (3 - 2 * t);
    float grainLuma = dot(saturate(rgb), float3(.2126, .7152, .0722));
    rgb += vignette.w * .29 * (.2 + 3.2 * grainLuma * (1 - grainLuma)) * filmGrain(f * pixels.xy, pixels.w, grainSeed.x);
    return float4(saturate(rgb), pixel.a);
}
)";

HRESULT compile_glow_bytecode(unsigned index, std::vector<DWORD> *out) {
    static constexpr struct { const char *source; std::size_t length; const char *name; } glow[] = {
        {brightSource, sizeof brightSource - 1, "RERev Photo Mode glow source"},
        {downSource, sizeof downSource - 1, "RERev Photo Mode glow down"},
        {blurSource, sizeof blurSource - 1, "RERev Photo Mode glow blur"},
        {compositeSource, sizeof compositeSource - 1, "RERev Photo Mode glow composite"}};
    return compile_bytecode(glow[index].source, glow[index].length, glow[index].name, out);
}

void create_glow_shaders(IDirect3DDevice9 *device) {
    compiled(true);
    IDirect3DPixelShader9 **shaders[] = {&brightShader, &downShader, &blurShader, &compositeShader};
    glowStatus = D3D_OK;
    for (unsigned i = 0; i < std::size(shaders) && SUCCEEDED(glowStatus); ++i) glowStatus = create_ps(device, glowCode[i], shaders[i]);
    panel::log_line(SUCCEEDED(glowStatus) ? "Glow shaders ready" : "Glow shaders unavailable; diffusion and halation not previewed");
}

void release_glow() {
    for (auto &level : levels) {
        release(level.texture);
        release(level.scratch);
        level = {};
    }
    for (auto &field : fields) release(field);
}

HRESULT prepare_glow(IDirect3DDevice9 *device, const D3DSURFACE_DESC &desc) {
    if (glowStatus == S_FALSE) create_glow_shaders(device);
    if (FAILED(glowStatus)) return glowStatus;
    if (levels[1].width != std::max(1u, desc.Width / 2) || levels[1].height != std::max(1u, desc.Height / 2)) {
        release_glow();
        HRESULT result = E_FAIL;
        for (const auto format : {D3DFMT_G16R16F, D3DFMT_A16B16G16R16F, D3DFMT_A8R8G8B8}) {
            IDirect3DTexture9 *probe = nullptr;
            result = device->CreateTexture(1, 1, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &probe, nullptr);
            release(probe);
            if (SUCCEEDED(result)) {
                glowFormat = format;
                break;
            }
        }
        if (FAILED(result)) return result;
        for (unsigned l = 1; l <= maxGlowLevel; ++l) {
            auto &level = levels[l];
            level.width = glow_level_size(desc.Width, l);
            level.height = glow_level_size(desc.Height, l);
            result = device->CreateTexture(level.width, level.height, 1, D3DUSAGE_RENDERTARGET, glowFormat, D3DPOOL_DEFAULT,
                                           &level.texture, nullptr);
            if (SUCCEEDED(result))
                result = device->CreateTexture(level.width, level.height, 1, D3DUSAGE_RENDERTARGET, glowFormat, D3DPOOL_DEFAULT,
                                               &level.scratch, nullptr);
            if (FAILED(result)) {
                release_glow();
                return result;
            }
        }
        char line[96];
        if (panel::verbose_log()) {
            snprintf(line, sizeof line, "Glow targets %ux%u format %lu", levels[1].width, levels[1].height, static_cast<unsigned long>(glowFormat));
            panel::log_line(line);
        }
    }
    return D3D_OK;
}

// A full-target quad (pixel-centre aligned like the grade pass).
HRESULT draw_quad(IDirect3DDevice9 *device, unsigned width, unsigned height) {
    struct Vertex { float x, y, z, rhw, u, v; };
    const float right = float(width) - .5f, bottom = float(height) - .5f;
    const Vertex vertices[] = {{-.5f, -.5f, 0, 1, 0, 0}, {right, -.5f, 0, 1, 1, 0}, {-.5f, bottom, 0, 1, 0, 1}, {right, bottom, 0, 1, 1, 1}};
    return device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Vertex));
}

HRESULT draw_into(IDirect3DDevice9 *device, IDirect3DTexture9 *target, unsigned width, unsigned height) {
    IDirect3DSurface9 *surface = nullptr;
    HRESULT hr = target->GetSurfaceLevel(0, &surface);
    if (SUCCEEDED(hr)) hr = device->SetRenderTarget(0, surface);
    release(surface);
    return SUCCEEDED(hr) ? draw_quad(device, width, height) : hr;
}

void sampler(IDirect3DDevice9 *device, DWORD stage, IDirect3DBaseTexture9 *texture, bool linear) {
    device->SetTexture(stage, texture);
    const DWORD filter = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
    device->SetSamplerState(stage, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(stage, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(stage, D3DSAMP_MAGFILTER, filter);
    device->SetSamplerState(stage, D3DSAMP_MINFILTER, filter);
    device->SetSamplerState(stage, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(stage, D3DSAMP_SRGBTEXTURE, FALSE);
}

// Source, pyramid and blur of one effect (r: diffusion, g: halation), leaving the field in `fields[slot]`.
HRESULT blur_field(IDirect3DDevice9 *device, unsigned slot, float radius, unsigned frameHeight) {
    const float sigma = glow_sigma_pixels(radius, frameHeight);
    const unsigned level = glow_level(sigma);
    const auto kernel = glow_kernel(sigma / float(1u << level));
    float weights[16]{}, offsets[16]{};
    for (unsigned i = 0; i <= glowTaps; ++i) {
        weights[i] = kernel.weight[i];
        offsets[i] = kernel.offset[i];
    }
    auto &l = levels[level];
    if (fieldLevel[slot] != level || !fields[slot]) {
        release(fields[slot]);
        HRESULT hr = device->CreateTexture(l.width, l.height, 1, D3DUSAGE_RENDERTARGET, glowFormat, D3DPOOL_DEFAULT, &fields[slot], nullptr);
        if (FAILED(hr)) return hr;
        fieldLevel[slot] = level;
    }
    HRESULT hr = device->SetPixelShader(blurShader);
    for (unsigned pass = 0; pass < 2 && SUCCEEDED(hr); ++pass) {
        const float direction[4] = {pass ? 0 : 1.f / l.width, pass ? 1.f / l.height : 0, 0, 0};
        sampler(device, 0, pass ? l.scratch : l.texture, true);
        hr = device->SetPixelShaderConstantF(0, direction, 1);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(1, weights, 4);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(5, offsets, 4);
        if (SUCCEEDED(hr)) hr = draw_into(device, pass ? fields[slot] : l.scratch, l.width, l.height);
    }
    return hr;
}

// After the grade: back -> scene copy -> sources -> pyramid -> blurs -> composite (with vignette and grain) -> back.
HRESULT draw_glow(IDirect3DDevice9 *device, IDirect3DSurface9 *back, const D3DSURFACE_DESC &desc, const Grade &grade,
                  const float *positional, const float *extra, const float *seed) {
    IDirect3DSurface9 *input = nullptr;
    HRESULT hr = scene->GetSurfaceLevel(0, &input);
    if (SUCCEEDED(hr)) hr = device->StretchRect(back, nullptr, input, nullptr, D3DTEXF_NONE);
    release(input);
    if (SUCCEEDED(hr)) hr = device->BeginScene();
    if (FAILED(hr)) return hr;
    const float size[4] = {float(desc.Width), float(desc.Height), float(levels[1].width), float(levels[1].height)};
    const float thresholds[4] = {grade.hdfThreshold, grade.halationThreshold, glowKnee, 0};
    sampler(device, 0, scene, false);
    hr = device->SetPixelShader(brightShader);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(0, size, 1);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(1, thresholds, 1);
    if (SUCCEEDED(hr)) hr = draw_into(device, levels[1].texture, levels[1].width, levels[1].height);
    const float hdfSigma = glow_sigma_pixels(grade.hdfRadius, desc.Height), haloSigma = glow_sigma_pixels(grade.halationRadius, desc.Height);
    const unsigned deepest = std::max(grade.hdf > 0 ? glow_level(hdfSigma) : 1u, grade.halation > 0 ? glow_level(haloSigma) : 1u);
    if (SUCCEEDED(hr)) hr = device->SetPixelShader(downShader);
    for (unsigned l = 1; l < deepest && SUCCEEDED(hr); ++l) {
        const float scale[4] = {2.f * levels[l + 1].width / levels[l].width, 2.f * levels[l + 1].height / levels[l].height, 0, 0};
        sampler(device, 0, levels[l].texture, true);
        hr = device->SetPixelShaderConstantF(0, scale, 1);
        if (SUCCEEDED(hr)) hr = draw_into(device, levels[l + 1].texture, levels[l + 1].width, levels[l + 1].height);
    }
    if (SUCCEEDED(hr) && grade.hdf > 0) hr = blur_field(device, 0, grade.hdfRadius, desc.Height);
    if (SUCCEEDED(hr) && grade.halation > 0) hr = blur_field(device, 1, grade.halationRadius, desc.Height);
    const float glow[4] = {grade.hdf > 0 ? grade.hdf : 0, grade.halation > 0 ? grade.halation : 0, grade.halationThreshold, glowKnee};
    const float tint[4] = {halationTint[0], halationTint[1], halationTint[2], halationEdge};
    const float veil[4] = {hdfVeil, 0, 0, 0};
    if (SUCCEEDED(hr)) {
        sampler(device, 0, scene, false);
        sampler(device, 1, grade.hdf > 0 ? static_cast<IDirect3DBaseTexture9 *>(fields[0]) : scene, true);
        sampler(device, 2, grade.halation > 0 ? static_cast<IDirect3DBaseTexture9 *>(fields[1]) : scene, true);
        hr = device->SetPixelShader(compositeShader);
    }
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(0, glow, 1);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(1, tint, 1);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(2, veil, 1);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(7, positional, 1);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(8, extra, 2);
    if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(11, seed, 1);
    if (SUCCEEDED(hr)) hr = device->SetRenderTarget(0, back);
    if (SUCCEEDED(hr)) hr = draw_quad(device, desc.Width, desc.Height);
    device->SetTexture(1, nullptr);
    device->SetTexture(2, nullptr);
    const HRESULT end = device->EndScene();
    return FAILED(hr) ? hr : end;
}

HRESULT compile_grade_bytecode(std::vector<DWORD> *out) {
    static constexpr char source[] = GRAIN_HLSL R"(
sampler2D screen : register(s0);
float4 factors : register(c0);
float4 tint : register(c1);
float4 tones : register(c10);
float4 m0 : register(c2);
float4 m1 : register(c3);
float4 m2 : register(c4);
float4 shadowTone : register(c5);
float4 highTone : register(c6);
float4 vignette : register(c7);   // amount, radius, softness, grain
float4 frame : register(c8);      // frame origin and size in screen uv
float4 pixels : register(c9);     // frame width and height in pixels, aspect, grain cell

float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float4 pixel = tex2D(screen, uv);
    float3 srgb = saturate(pixel.rgb);
    float3 rgb = lerp(srgb / 12.92, pow((srgb + .055) / 1.055, 2.4), step(.04045, srgb));
    rgb *= factors.x * tint.rgb;
    rgb = (rgb - .18) * factors.y + .18;
    float luma = dot(rgb, float3(.2126, .7152, .0722));
    float v = sqrt(saturate(luma));
    float hi = smoothstep(.42, .83, v);
    float lo = 1 - smoothstep(.18, .62, v);
    float white = smoothstep(.72, 1, v);
    float black = 1 - smoothstep(0, .27, v);
    float delta = tones.x * hi * .16 + tones.y * lo * .10 + tones.z * white * .22 + tones.w * black * .05;
    rgb += delta;
    luma += delta;
    float chroma = saturate(max(rgb.r, max(rgb.g, rgb.b)) - min(rgb.r, min(rgb.g, rgb.b)));
    float sat = max(0, factors.w * (1 + tint.w * (1 - chroma)));
    rgb = saturate(lerp(luma.xxx, rgb, sat));
    rgb = float3(dot(m0.xyz, rgb), dot(m1.xyz, rgb), dot(m2.xyz, rgb)) + float3(m0.w, m1.w, m2.w);
    rgb *= lerp(shadowTone.rgb, highTone.rgb, saturate(dot(rgb, float3(.2126, .7152, .0722)) * 2));
    rgb = pow(saturate(rgb), factors.z);
    rgb = lerp(rgb * 12.92, 1.055 * pow(rgb, 1.0 / 2.4) - .055, step(.0031308, rgb));
    float2 f = (uv - frame.xy) / frame.zw;
    float2 p = float2((f.x - .5) * pixels.z, f.y - .5);
    float d = length(p) / (.5 * sqrt(pixels.z * pixels.z + 1));
    float t = saturate((d - vignette.y) / max(vignette.z, .01));
    rgb *= 1 - vignette.x * t * t * (3 - 2 * t);
    float grainLuma = dot(saturate(rgb), float3(.2126, .7152, .0722));
    rgb += vignette.w * .29 * (.2 + 3.2 * grainLuma * (1 - grainLuma)) * filmGrain(f * pixels.xy, pixels.w, grainSeed.x);
    return float4(saturate(rgb), pixel.a);
}
)";
    // Previous shader (grade only): used if the effects shader does not compile on this system.
    static constexpr char legacy[] = R"(
sampler2D screen : register(s0);
float4 factors : register(c0);
float4 tint : register(c1);
float4 tones : register(c10);

float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float4 pixel = tex2D(screen, uv);
    float3 srgb = saturate(pixel.rgb);
    float3 rgb = lerp(srgb / 12.92, pow((srgb + .055) / 1.055, 2.4), step(.04045, srgb));
    rgb *= factors.x * tint.rgb;
    rgb = (rgb - .18) * factors.y + .18;
    float luma = dot(rgb, float3(.2126, .7152, .0722));
    float v = sqrt(saturate(luma));
    float hi = smoothstep(.42, .83, v);
    float lo = 1 - smoothstep(.18, .62, v);
    float white = smoothstep(.72, 1, v);
    float black = 1 - smoothstep(0, .27, v);
    float delta = tones.x * hi * .16 + tones.y * lo * .10 + tones.z * white * .22 + tones.w * black * .05;
    rgb += delta;
    luma += delta;
    float chroma = saturate(max(rgb.r, max(rgb.g, rgb.b)) - min(rgb.r, min(rgb.g, rgb.b)));
    float sat = max(0, factors.w * (1 + tint.w * (1 - chroma)));
    rgb = pow(saturate(lerp(luma.xxx, rgb, sat)), factors.z);
    rgb = lerp(rgb * 12.92, 1.055 * pow(rgb, 1.0 / 2.4) - .055, step(.0031308, rgb));
    return float4(saturate(rgb), pixel.a);
}
)";
    using Compile = decltype(&D3DCompile);
    HRESULT result = HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    for (const auto *name : {L"d3dcompiler_47.dll", L"d3dcompiler_43.dll"}) {
        HMODULE library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) continue;
        FARPROC address = GetProcAddress(library, "D3DCompile");
        Compile compile{};
        static_assert(sizeof compile == sizeof address);
        memcpy(&compile, &address, sizeof compile);
        ID3DBlob *code = nullptr, *errors = nullptr;
        result = compile ? compile(source, sizeof source - 1, "RERev Photo Mode", nullptr, nullptr,
                                          "main", "ps_3_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)
                                 : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        if (errors && FAILED(result)) panel::log_line(static_cast<const char *>(errors->GetBufferPointer()));
        if (FAILED(result) && compile) {
            release(errors);
            result = compile(legacy, sizeof legacy - 1, "RERev Photo Mode legacy", nullptr, nullptr, "main", "ps_3_0",
                             D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            panel::log_line(SUCCEEDED(result) ? "Effects shader unavailable; colour adjustments only" :
                                                "Legacy colour shader also failed to compile");
        }
        release(errors);
        // Copy the bytecode before the compiler DLL goes: the blob's methods live in it, and a blob kept past
        // FreeLibrary crashed on its first use (0.22.11, GetBufferPointer into the unloaded d3dcompiler).
        if (SUCCEEDED(result) && code) {
            const auto *words = static_cast<const DWORD *>(code->GetBufferPointer());
            out->assign(words, words + code->GetBufferSize() / sizeof(DWORD));
        }
        release(code);
        FreeLibrary(library);
        if (SUCCEEDED(result)) return out->empty() ? E_FAIL : result;
    }
    return result;
}

// The device part of the grade: owner, shader (from the bytecode) and the state block.
HRESULT prepare_device(IDirect3DDevice9 *device) {
    if (owner != device) {
        release_grade_resources();
        owner = device;
    }
    if (shaderStatus == S_FALSE) {
        compiled(true);
        shaderStatus = create_ps(device, gradeCode, &shader);
    }
    if (FAILED(shaderStatus)) return shaderStatus;
    if (!states) {
        D3DCAPS9 caps{};
        HRESULT result = device->GetDeviceCaps(&caps);
        if (FAILED(result)) return result;
        targets = (std::min)(caps.NumSimultaneousRTs, DWORD(4));
        result = device->CreateStateBlock(D3DSBT_ALL, &states);
        if (FAILED(result)) return result;
    }
    return D3D_OK;
}

bool warmed; // render thread: the device part is ready (or failed) for this device

HRESULT prepare(IDirect3DDevice9 *device, const D3DSURFACE_DESC &desc) {
    const HRESULT ready = prepare_device(device);
    if (FAILED(ready)) return ready;
    if (!scene || desc.Width != dimensions.Width || desc.Height != dimensions.Height || desc.Format != dimensions.Format) {
        release(scene);
        HRESULT result = device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                              D3DPOOL_DEFAULT, &scene, nullptr);
        if (FAILED(result)) return result;
        dimensions = desc;
    }
    return D3D_OK;
}

HRESULT grade_back_buffer(IDirect3DDevice9 *device, IDirect3DSurface9 *back, const Grade &grade, const float *frame,
                          bool positional) {
    D3DSURFACE_DESC desc{};
    HRESULT result = back->GetDesc(&desc);
    if (FAILED(result)) return result;
    result = prepare(device, desc);
    if (FAILED(result)) return result;
    // Screen only, like the vignette: photos get the glow on the CPU over the finished image.
    const bool glow = positional && grade.glow() && SUCCEEDED(prepare_glow(device, desc));

    IDirect3DSurface9 *input = nullptr;
    result = scene->GetSurfaceLevel(0, &input);
    if (FAILED(result)) return result;
    result = device->StretchRect(back, nullptr, input, nullptr, D3DTEXF_NONE);
    release(input);
    if (FAILED(result)) return result;
    D3DVIEWPORT9 viewport{};
    result = device->GetViewport(&viewport);
    if (FAILED(result)) return result;
    result = states->Capture();
    if (FAILED(result)) return result;

    std::array<IDirect3DSurface9 *, 4> rt{};
    result = device->GetRenderTarget(0, &rt[0]);
    if (FAILED(result)) return result;
    for (DWORD i = 1; i < targets; ++i) device->GetRenderTarget(i, &rt[i]);
    IDirect3DSurface9 *depth = nullptr;
    device->GetDepthStencilSurface(&depth);
    const auto draw = [&]() -> HRESULT {
        HRESULT hr = device->SetDepthStencilSurface(nullptr);
        if (FAILED(hr)) return hr;
        for (DWORD i = 1; i < targets; ++i) {
            if (!rt[i]) continue;
            hr = device->SetRenderTarget(i, nullptr);
            if (FAILED(hr)) return hr;
        }
        hr = device->SetRenderTarget(0, back);
        if (FAILED(hr)) return hr;
        hr = device->BeginScene();
        if (FAILED(hr)) return hr;
        struct Vertex { float x, y, z, rhw, u, v; };
        const float right = float(desc.Width) - .5f, bottom = float(desc.Height) - .5f;
        const Vertex vertices[] = {{-.5f,-.5f,0,1,0,0}, {right,-.5f,0,1,1,0},
                                   {-.5f,bottom,0,1,0,1}, {right,bottom,0,1,1,1}};
        const D3DRENDERSTATETYPE off[] = {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE,
                                        D3DRS_ALPHABLENDENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_SRGBWRITEENABLE,
                                        D3DRS_CLIPPLANEENABLE};
        for (auto state : off) device->SetRenderState(state, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
        device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        auto constants = grade_constants(grade);
        // c7: vignette and grain only on screen; photos get them once over the whole output (CPU).
        constants[7] = grade.vibrance;
        const float tones[4] = {grade.highlights, grade.shadows, grade.whites, grade.blacks};
        // With the glow on, vignette and grain move to its composite so they come after it, as in photos.
        const float screen[4] = {positional ? grade.vignette : 0, grade.vignetteRadius, grade.vignetteSoftness, positional ? grade.grain : 0};
        for (unsigned i = 0; i < 4; ++i) constants[28 + i] = screen[i];
        if (glow) constants[28] = constants[31] = 0;
        const float frameWidth = frame[2] * desc.Width, frameHeight = frame[3] * desc.Height;
        const float extra[8] = {frame[0], frame[1], frame[2], frame[3], frameWidth, frameHeight,
                                frameHeight > 0 ? frameWidth / frameHeight : 1, grain_feature_pixels(grade.grainSize, unsigned(frameHeight))};
        // A new grain field every frame on screen (photos use one fixed seed, film_grain.h).
        static unsigned frameCount;
        const float seed[4] = {float(++frameCount % 256) * 7.13f, 0, 0, 0};
        hr = device->SetVertexShader(nullptr);
        if (SUCCEEDED(hr)) hr = device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        if (SUCCEEDED(hr)) hr = device->SetTexture(0, scene);
        if (SUCCEEDED(hr)) hr = device->SetPixelShader(shader);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(0, constants.data(), 8);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(8, extra, 2);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(10, tones, 1);
        if (SUCCEEDED(hr)) hr = device->SetPixelShaderConstantF(11, seed, 1);
        if (SUCCEEDED(hr)) hr = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Vertex));
        const HRESULT end = device->EndScene();
        if (FAILED(hr) || FAILED(end)) return FAILED(hr) ? hr : end;
        if (glow) {
            const HRESULT glowed = draw_glow(device, back, desc, grade, screen, extra, seed);
            if (FAILED(glowed)) {
                char line[96];
                snprintf(line, sizeof line, "Glow preview failed HRESULT=0x%08lx; preview continues without it",
                         static_cast<unsigned long>(glowed));
                panel::log_line(line);
                glowStatus = glowed;
                release_glow();
            }
        }
        return hr;
    };
    result = draw();

    for (DWORD i = 0; i < targets; ++i) {
        HRESULT restored = device->SetRenderTarget(i, rt[i]);
        if (SUCCEEDED(result) && FAILED(restored)) result = restored;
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
}

void release_grade_resources() {
    release_glow();
    release(brightShader);
    release(downShader);
    release(blurShader);
    release(compositeShader);
    glowStatus = S_FALSE;
    fieldLevel[0] = fieldLevel[1] = 0;
    release(scene);
    release(shader);
    release(states);
    owner = nullptr;
    shaderStatus = S_FALSE;
    warmed = false;
}

void warm_grade(IDirect3DDevice9 *device) {
    if (warmed && owner == device) return; // every frame after the first: this test only
    if (!compiled(false)) return;
    warmed = true;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    const HRESULT result = prepare_device(device);
    if (SUCCEEDED(result) && glowStatus == S_FALSE) create_glow_shaders(device);
    static bool reported;
    if (reported) return;
    reported = true;
    char line[100];
    snprintf(line, sizeof line, "Grade shaders and state block created up front in %.1f ms (HRESULT=0x%08lx)", elapsed_ms(start),
             static_cast<unsigned long>(result));
    panel::log_line(line);
}

HRESULT draw_grade(IDirect3DDevice9 *device, const Grade &grade, const float *frame, bool positional) {
    static bool timed; // the first draw: scene texture, glow targets and the driver's first use of the shader
    LARGE_INTEGER start{};
    if (!timed) QueryPerformanceCounter(&start);
    IDirect3DSurface9 *back = nullptr;
    HRESULT result = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(result)) result = grade_back_buffer(device, back, grade, frame, positional);
    release(back);
    if (!timed) {
        timed = true;
        char line[80];
        snprintf(line, sizeof line, "First colour preview draw took %.1f ms", elapsed_ms(start));
        panel::log_line(line);
    }
    return result;
}
}
