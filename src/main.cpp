// RERev Photo Mode: world freeze, free camera, HUD hiding, colour grade, depth of field and high-resolution
// photos for Resident Evil Revelations Steam 13298487. The panel (F5) is drawn with Dear ImGui at the game's
// own Present call, shared with the other RERev mods (see install_present).
#include <windows.h>
#include <d3d9.h>
#include <dinput.h>
#include <shellapi.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"
#include "camera.h"
#include "capture_dx9.h"
#include "game.h"
#include "accum_dx9.h"
#include "grade_dx9.h"
#include "panel.h"
#include "settings.h"
#include "shoot.h"
#include "ui.h"
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

extern const char *const kVersion = "RERev Photo Mode 0.1.0";
static char logPath[MAX_PATH];

namespace panel {
void log_line(const char *line) {
    FILE *f = fopen(logPath, "ab");
    if (f) {
        fprintf(f, "[%lu] %s\r\n", GetTickCount(), line);
        fclose(f);
    }
}
bool verbose_log() { return false; }
bool korean() { return settings.korean; }
}
using panel::log_line;

// ---- Input ----
static volatile LONG panel_open = 0, mouseOnPanel = 0, typing = 0;
static std::atomic<bool> freeCamera{};
static std::atomic<int> mouseX{}, mouseY{}, wheel{};
static HWND gameWindow;
static WNDPROC oldWndProc;
static CRITICAL_SECTION guiLock;
static bool guiReady, guiAttempted;
static bool game_in_front() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}
static bool panel_capturing() { return panel_open && gameWindow && game_in_front(); }
static bool right_held() { return (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0; }
// The game reads keyboard and mouse through DirectInput 8. It gets nothing while the cursor is on the panel,
// and nothing while the free camera flies (the keys and the mouse steer the camera instead).
static bool block_keyboard() { return (panel_capturing() && (mouseOnPanel || typing)) || (freeCamera && game_in_front()); }
static bool block_mouse() { return (panel_capturing() && mouseOnPanel) || (freeCamera && game_in_front()); }
static void add_mouse(LONG x, LONG y, LONG z) {
    if (!game_in_front()) return;
    mouseX += x, mouseY += y, wheel += z;
}

typedef HRESULT(WINAPI *StateFn)(IDirectInputDevice8A *, DWORD, LPVOID);
typedef HRESULT(WINAPI *DataFn)(IDirectInputDevice8A *, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
static StateFn originalState;
static DataFn originalData;
// dinput8 gives keyboard and mouse one device vtable, so one hook serves both; the device type tells them apart.
static bool is_mouse(IDirectInputDevice8A *device) {
    static IDirectInputDevice8A *known[8];
    static bool mouse[8];
    static unsigned count;
    for (unsigned i = 0; i < count; ++i)
        if (known[i] == device) return mouse[i];
    DIDEVCAPS caps{};
    caps.dwSize = sizeof caps;
    const bool result = SUCCEEDED(device->GetCapabilities(&caps)) && GET_DIDEVICE_TYPE(caps.dwDevType) == DI8DEVTYPE_MOUSE;
    if (count < 8) known[count] = device, mouse[count++] = result;
    return result;
}
static HRESULT WINAPI input_state(IDirectInputDevice8A *d, DWORD size, LPVOID data) {
    const HRESULT hr = originalState(d, size, data);
    if (SUCCEEDED(hr) && data && size != 256) { // 256 bytes: a keyboard; DIMOUSESTATE(2) is 16 or 20
        const bool mouse = is_mouse(d);
        if (mouse && size >= sizeof(DIMOUSESTATE)) {
            const auto *m = (const DIMOUSESTATE *)data;
            add_mouse(m->lX, m->lY, m->lZ);
        }
        if (mouse ? block_mouse() : block_keyboard()) memset(data, 0, size);
    } else if (SUCCEEDED(hr) && data && block_keyboard()) {
        memset(data, 0, size);
    }
    return hr;
}
static HRESULT WINAPI input_data(IDirectInputDevice8A *d, DWORD size, LPDIDEVICEOBJECTDATA data, LPDWORD count, DWORD flags) {
    const HRESULT hr = originalData(d, size, data, count, flags);
    if (FAILED(hr) || !count) return hr;
    const bool mouse = is_mouse(d);
    if (mouse && data && size >= sizeof(DIDEVICEOBJECTDATA) && !(flags & DIGDD_PEEK))
        for (DWORD i = 0; i < *count; ++i) {
            const auto &e = *(const DIDEVICEOBJECTDATA *)((const BYTE *)data + i * size);
            const LONG v = (LONG)e.dwData;
            add_mouse(e.dwOfs == DIMOFS_X ? v : 0, e.dwOfs == DIMOFS_Y ? v : 0, e.dwOfs == DIMOFS_Z ? v : 0);
        }
    if (mouse ? block_mouse() : block_keyboard()) *count = 0;
    return hr;
}
static bool install_input() {
    IDirectInput8A *di = nullptr;
    if (FAILED(DirectInput8Create(GetModuleHandle(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, (void **)&di, nullptr)))
        return false;
    IDirectInputDevice8A *keyboard = nullptr, *mouse = nullptr;
    bool okay = SUCCEEDED(di->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)) && SUCCEEDED(di->CreateDevice(GUID_SysMouse, &mouse, nullptr));
    if (okay) {
        void **k = *(void ***)keyboard, **m = *(void ***)mouse;
        okay = k[9] == m[9] && k[10] == m[10]; // one hook per function; separate implementations are not expected
        if (!okay) log_line("Keyboard and mouse DirectInput functions differ; input capture disabled");
        okay = okay && MH_CreateHook(k[9], (void *)input_state, (void **)&originalState) == MH_OK &&
               MH_CreateHook(k[10], (void *)input_data, (void **)&originalData) == MH_OK &&
               MH_QueueEnableHook(k[9]) == MH_OK && MH_QueueEnableHook(k[10]) == MH_OK;
    }
    if (keyboard) keyboard->Release();
    if (mouse) mouse->Release();
    di->Release();
    return okay && MH_ApplyQueued() == MH_OK;
}
static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (panel_capturing()) {
        EnterCriticalSection(&guiLock);
        ImGui_ImplWin32_WndProcHandler(window, msg, wp, lp);
        LeaveCriticalSection(&guiLock);
        const bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST, keys = msg >= WM_KEYFIRST && msg <= WM_KEYLAST;
        if ((mouseOnPanel && (mouse || msg == WM_INPUT)) || (typing && keys)) return 0;
    }
    return CallWindowProc(oldWndProc, window, msg, wp, lp);
}

// ---- Photo state (render thread) ----
static photo::Camera camera;
static bool freezeRequested;
static LARGE_INTEGER lastStep;

static bool pressed(int key) {
    static bool down[256];
    const bool now = (GetAsyncKeyState(key) & 0x8000) != 0;
    const bool edge = now && !down[key & 255];
    down[key & 255] = now;
    return edge && game_in_front() && !typing;
}
static bool held(int key) { return game_in_front() && !typing && (GetAsyncKeyState(key) & 0x8000) != 0; }

static void set_freeze(bool on) {
    freezeRequested = on;
    game::request_freeze(on);
}
static void set_free_camera(bool on) {
    if (on == freeCamera.load()) return;
    if (!on) {
        shoot::cancel();
        game::stop_free_camera();
        freeCamera = false;
        return;
    }
    photo::Pose seed;
    if (!game::start_free_camera(seed) || !camera.seed(seed, settings.camera)) return;
    QueryPerformanceCounter(&lastStep);
    mouseX = mouseY = wheel = 0;
    freeCamera = true;
}
static void step_camera() {
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const float seconds = float(now.QuadPart - lastStep.QuadPart) / float(frequency.QuadPart);
    lastStep = now;
    const int dx = mouseX.exchange(0), dy = mouseY.exchange(0), dz = wheel.exchange(0);
    if (!freeCamera) return;
    if (!game::status().freeCamera) { // the game left gameplay
        shoot::cancel();
        set_freeze(false);
        freeCamera = false;
        return;
    }
    photo::Input in{};
    const bool look = !panel_capturing() || (!mouseOnPanel && right_held());
    in.forward = float(held('W') - held('S'));
    in.right = float(held('D') - held('A'));
    in.up = float(held('Z') - held('X'));
    in.roll = float(held('E') - held('Q'));
    in.zoom = 0;
    in.fast = held(VK_SHIFT);
    in.mouseX = look ? dx : 0;
    in.mouseY = look ? dy : 0;
    in.wheel = (panel_capturing() && mouseOnPanel) ? 0 : dz / 120.f; // wheel up zooms in
    if (!shoot::busy()) camera.step(in, seconds, settings.camera);
    game::set_free_pose(camera.pose());
}
static void request_photo() {
    shoot::Request r;
    r.grid = settings.grid;
    r.dof = settings.dof.enabled;
    r.focus = settings.dof.focus, r.fNumber = settings.dof.fNumber, r.boost = settings.dof.boost;
    r.maxSamples = settings.maxSamples;
    r.grade = settings.grade;
    r.hideHud = settings.hideHudInPhotos;
    r.settleFrames = settings.settleFrames;
    r.folder = photo::capture_folder(settings.directory);
    const auto status = game::status();
    shoot::start(r, status.frozen && freeCamera);
}
static void open_folder() {
    const std::wstring folder = photo::capture_folder(settings.directory);
    CreateDirectoryW(folder.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static void poll_keys() {
    const Keys &k = settings.keys;
    if (pressed(k.panel)) InterlockedExchange(&panel_open, !panel_open);
    if (pressed(k.freeze)) set_freeze(!freezeRequested);
    if (pressed(k.camera)) set_free_camera(!freeCamera);
    if (pressed(k.hud)) game::set_hud_hidden(!game::hud_hidden());
    if (pressed(k.shutter)) request_photo();
    if (pressed(VK_ESCAPE)) {
        if (shoot::busy()) shoot::cancel();
        else if (freeCamera) set_free_camera(false), set_freeze(false);
    }
    if (freezeRequested && !game::status().frozen && game::status().online) freezeRequested = false;
}

// ---- Overlay ----
// Under Wine the window can be larger than the back buffer; draw in back-buffer pixels so it is stretched like the game.
static void to_back_buffer(ImDrawData *data, float width, float height) {
    if (width <= 0 || height <= 0 || data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0 ||
        (data->DisplaySize.x == width && data->DisplaySize.y == height))
        return;
    const ImVec2 scale(width / data->DisplaySize.x, height / data->DisplaySize.y);
    for (ImDrawList *list : data->CmdLists)
        for (ImDrawVert &v : list->VtxBuffer) v.pos.x *= scale.x, v.pos.y *= scale.y;
    data->ScaleClipRects(scale);
    data->DisplaySize = ImVec2(width, height);
}
static void render(IDirect3DDevice9 *device) {
    IDirect3DSurface9 *back = nullptr, *target = nullptr, *depth = nullptr;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return;
    D3DSURFACE_DESC desc;
    if (SUCCEEDED(back->GetDesc(&desc))) {
        to_back_buffer(ImGui::GetDrawData(), (float)desc.Width, (float)desc.Height);
        device->GetRenderTarget(0, &target);
        device->GetDepthStencilSurface(&depth);
        device->SetRenderTarget(0, back);
        device->SetDepthStencilSurface(nullptr);
        if (SUCCEEDED(device->BeginScene())) {
            ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
            device->EndScene();
        }
        device->SetRenderTarget(0, target);
        device->SetDepthStencilSurface(depth);
        if (target) target->Release();
        if (depth) depth->Release();
    }
    back->Release();
}
static void apply(const UiActions &a) {
    if (a.toggleFreeze) set_freeze(!freezeRequested);
    if (a.toggleCamera) set_free_camera(!freeCamera);
    if (a.toggleHud) game::set_hud_hidden(!game::hud_hidden());
    if (a.shoot) request_photo();
    if (a.cancel) shoot::cancel();
    if (a.openFolder) open_folder();
    if (a.save) save_settings();
    if (a.fov > 0) camera.set_fov(a.fov);
    if (a.resetCamera && freeCamera) {
        set_free_camera(false);
        set_free_camera(true);
    }
}
static void draw_frame(IDirect3DDevice9 *device) {
    poll_keys();
    step_camera();
    photo::warm_grade(device);
    const auto status = game::status();
    // The colour grade previews whenever a photo feature is on; summed renders get it once, afterwards.
    if (shoot::preview_allowed() && settings.grade.applies(status.frozen || freeCamera || game::hud_hidden())) {
        const float full[4] = {0, 0, 1, 1};
        photo::draw_grade(device, settings.grade, full, true);
    }
    shoot::frame(device); // reads the back buffer before any overlay
    const bool open = panel_capturing();
    if (!open) {
        InterlockedExchange(&mouseOnPanel, 0);
        InterlockedExchange(&typing, 0);
        if (!shoot::busy()) return;
    }
    alignas(16) static unsigned char fpu[512];
    __asm__ volatile("fxsave %0\n\tfninit" : "=m"(fpu));
    ImGui::GetIO().MouseDrawCursor = open;
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    UiActions actions{};
    if (open) {
        if (!draw_panel({status, freezeRequested, camera.fov}, actions)) InterlockedExchange(&panel_open, 0);
    } else {
        ImGui::SetNextWindowPos(ImVec2(16, 16));
        ImGui::Begin("##progress", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
        ImGui::Text("%s %.0f%%", panel::tr("Photo", "사진"), shoot::progress() * 100);
        ImGui::End();
    }
    ImGui::Render();
    render(device);
    InterlockedExchange(&mouseOnPanel, open && ImGui::GetIO().WantCaptureMouse);
    InterlockedExchange(&typing, open && ImGui::GetIO().WantTextInput);
    __asm__ volatile("fxrstor %0" ::"m"(fpu));
    apply(actions);
}

// ---- Font ----
#include "ko_glyphs.h"
static void load_font() {
    ImGuiIO &io = ImGui::GetIO();
    static const char *const fonts[] = {"malgun.ttf", "NanumGothic.ttf", "gulim.ttc", "unifont.ttf"};
    char folder[MAX_PATH], path[MAX_PATH + 32];
    const UINT len = GetWindowsDirectoryA(folder, sizeof folder);
    for (const char *name : fonts) {
        snprintf(path, sizeof path, "%s\\Fonts\\%s", folder, name);
        if (!len || GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        ImFontConfig config;
        config.OversampleH = 1;
        if (io.Fonts->AddFontFromFileTTF(path, 32, &config, kKoGlyphs)) {
            io.FontGlobalScale = .5f;
            char line[MAX_PATH + 16];
            snprintf(line, sizeof line, "Font: %s", path);
            log_line(line);
            return;
        }
    }
    io.Fonts->AddFontDefault();
    log_line("No TTF font in the Windows Fonts folder: default font, no Korean");
}

// ---- D3D9 ----
typedef HRESULT(WINAPI *ResetFn)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
static ResetFn originalReset;
static HRESULT WINAPI reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *p) {
    EnterCriticalSection(&guiLock);
    shoot::cancel();
    photo::release_grade_resources();
    photo::release_accumulation();
    if (guiReady) ImGui_ImplDX9_InvalidateDeviceObjects();
    const HRESULT hr = originalReset(device, p);
    if (guiReady && SUCCEEDED(hr)) ImGui_ImplDX9_CreateDeviceObjects();
    LeaveCriticalSection(&guiLock);
    return hr;
}
static bool replace_slot(void **slot, void *expected, void *next) {
    DWORD old, ignored;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) return false;
    const bool okay = InterlockedCompareExchangePointer(slot, next, expected) == expected;
    VirtualProtect(slot, sizeof(void *), old, &ignored);
    return okay;
}
static void init_gui(IDirect3DDevice9 *device) {
    guiAttempted = true;
    D3DDEVICE_CREATION_PARAMETERS p{};
    if (FAILED(device->GetCreationParameters(&p)) || !p.hFocusWindow) return log_line("No game window from the D3D9 device; overlay disabled");
    void **table = *(void ***)device;
    originalReset = (ResetFn)table[16];
    if (!replace_slot(&table[16], (void *)originalReset, (void *)reset)) return log_line("D3D9 Reset chain failed; overlay disabled");
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    load_font();
    gameWindow = p.hFocusWindow;
    if (!ImGui_ImplWin32_Init(gameWindow) || !ImGui_ImplDX9_Init(device)) return log_line("ImGui initialization failed");
    oldWndProc = (WNDPROC)SetWindowLongPtr(gameWindow, GWLP_WNDPROC, (LONG_PTR)window_proc);
    guiReady = oldWndProc != nullptr;
    log_line(guiReady ? "ImGui D3D9 overlay ready" : "Window procedure hook failed");
    log_line(install_input() ? "DirectInput capture ready" : "DirectInput capture unavailable");
}

// sRender calls Present through `mov ecx,[eax]; mov edx,[ecx+0x44]; ... call edx` at 0xb6c2ce. Each RERev mod
// replaces the first five bytes with `mov edx, its present` and calls the target that was there before, so the
// mod patched last runs first. The photo mode must read the back buffer before other overlays draw: when another
// mod takes the site after it, it takes the site back and that mod's entry is called after it.
typedef HRESULT(WINAPI *PresentFn)(IDirect3DDevice9 *, const RECT *, const RECT *, HWND, const RGNDATA *);
static PresentFn innerNext, outerNext; // the entry that was at the site before us; a later mod we put after us
static BYTE *const kPresentSite = (BYTE *)0xb6c2ce;
static HRESULT WINAPI present(IDirect3DDevice9 *, const RECT *, const RECT *, HWND, const RGNDATA *);
static bool write_site(PresentFn target) {
    BYTE patch[5] = {0xba};
    const uintptr_t address = (uintptr_t)target;
    memcpy(patch + 1, &address, 4);
    DWORD old, ignored;
    if (!VirtualProtect(kPresentSite, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(kPresentSite, patch, 5);
    FlushInstructionCache(GetCurrentProcess(), kPresentSite, 5);
    VirtualProtect(kPresentSite, 5, old, &ignored);
    return true;
}
// A mod that patched the site after us calls us as its next entry, after drawing its overlay. Take the site
// back and call that mod after us; when it calls us again, pass through to the entry that was before us.
static void retake_site() {
    PresentFn current;
    memcpy(&current, kPresentSite + 1, 4);
    if (outerNext || kPresentSite[0] != 0xba || current == present) return;
    outerNext = current;
    if (write_site(present)) log_line("Present site retaken from a later mod; its overlay now draws after the photo is read");
    else outerNext = nullptr;
}
static HRESULT call(PresentFn next, IDirect3DDevice9 *device, const RECT *src, const RECT *dst, HWND window, const RGNDATA *dirty) {
    return next ? next(device, src, dst, window, dirty) : device->Present(src, dst, window, dirty);
}
static bool calling;
static HRESULT WINAPI present(IDirect3DDevice9 *device, const RECT *src, const RECT *dst, HWND window, const RGNDATA *dirty) {
    if (calling) return call(innerNext, device, src, dst, window, dirty); // reached again through the later mod
    calling = true;
    retake_site();
    EnterCriticalSection(&guiLock);
    if (!guiAttempted) init_gui(device);
    if (guiReady) draw_frame(device);
    LeaveCriticalSection(&guiLock);
    const HRESULT hr = call(outerNext ? outerNext : innerNext, device, src, dst, window, dirty);
    calling = false;
    return hr;
}
static bool install_present() {
    const BYTE *base = (const BYTE *)GetModuleHandle(nullptr);
    if (base != (const BYTE *)0x400000) return false;
    const auto *pe = (const IMAGE_NT_HEADERS32 *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    if (pe->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 || pe->FileHeader.TimeDateStamp != 0x65a78e7e ||
        pe->OptionalHeader.SizeOfImage != 0xe1a000)
        return false;
    static const BYTE original[] = {0x8b, 0x08, 0x8b, 0x51, 0x44};
    if (kPresentSite[0] == 0xba) memcpy(&innerNext, kPresentSite + 1, sizeof innerNext);
    else if (memcmp(kPresentSite, original, sizeof original)) return false;
    return write_site(present);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(instance);
    InitializeCriticalSection(&guiLock);
    const DWORD len = GetModuleFileNameW(instance, iniPath, MAX_PATH);
    wchar_t *slash = wcsrchr(iniPath, L'\\');
    if (!len || len >= MAX_PATH || !slash || slash - iniPath + 24 >= MAX_PATH) return TRUE;
    wcscpy(slash + 1, L"RERev.PhotoMode.ini");
    WideCharToMultiByte(CP_ACP, 0, iniPath, -1, logPath, MAX_PATH, nullptr, nullptr);
    strcpy(strrchr(logPath, '\\') + 1, "RERev.PhotoMode.log");
    DeleteFileA(logPath);
    log_line(kVersion);
    load_settings();
    if (!install_present()) return log_line("Unsupported build or Present site conflict; disabled"), TRUE;
    log_line("Present hook ready");
    if (MH_Initialize() != MH_OK) return log_line("MinHook unavailable; engine features and input capture disabled"), TRUE;
    game::install();
    return TRUE;
}
