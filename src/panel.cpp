#include "panel_internal.h"
#include <algorithm>

// RE Revelations hook layer of the panel: the window procedure, the panel's part of the game's Present call
// (main.cpp chains the Present site 0xb6c2ce shared by the RERev mods) and the panel public API.
namespace panel {
LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) game_window_closed();
    if (msg == WM_KILLFOCUS) release_camera_input(true);
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) release_camera_input(false);
    if (msg == WM_LBUTTONDOWN && pickArmed.load() && capturing()) {
        const POINT point{short(LOWORD(lp)), short(HIWORD(lp))};
        AcquireSRWLockShared(&panelBoundsLock);
        const bool over = PtInRect(&panelBounds, point) != FALSE;
        ReleaseSRWLockShared(&panelBoundsLock);
        RECT client{};
        if (!over && GetClientRect(window, &client) && client.right > 0 && client.bottom > 0) {
            focusX.store(std::clamp(point.x / float(client.right), 0.f, 1.f));
            focusY.store(std::clamp(point.y / float(client.bottom), 0.f, 1.f));
            pickArmed.store(false);
            focusRequested.store(true);
            return 0;
        }
    }
    if (capturing()) {
        EnterCriticalSection(&guiLock);
        ImGui_ImplWin32_WndProcHandler(window, msg, wp, lp);
        LeaveCriticalSection(&guiLock);
        const bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST, keys = msg >= WM_KEYFIRST && msg <= WM_KEYLAST;
        if (((keys || msg == WM_INPUT) && (mouseOnPanel.load() || typingInPanel.load())) || (mouse && mouseOnPanel.load()))
            return 0;
    }
    return CallWindowProcW(originalWindowProc, window, msg, wp, lp);
}

// Any window of this process counts as the game being in front (borderless or wrapper windows under Wine).
bool game_in_front() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

// Once a frame at the game's Present, before the next mod in the chain: the photo frame is read first
// (before_present), then the panel and the screen guides are drawn.
void present_frame(IDirect3DDevice9 *device) {
    PERF_SCOPE(perf::parts.present);
    EnterCriticalSection(&guiLock);
    if (!attempted) init_gui(device);
    if (ready) {
        before_present(device);
        presentKeys.next_frame();
        static bool held;
        const bool down = key_down(presentKeys, openKey);
        if (down && !held && game_in_front()) set_open(!open.load());
        held = down;
        const bool panelOpen = capturing();
        // PageDown / PageUp (or LB+RT on the pad) switch the tabs while the panel is open.
        static bool tabHeld;
        const bool nextDown = key_down(presentKeys, nextTabKey);
        const bool tabDown = nextDown || key_down(presentKeys, previousTabKey);
        const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
        if (panelOpen && tabDown && !tabHeld && !typing) switchTab.store(nextDown ? 1 : -1);
        tabHeld = tabDown;
        // Keys and pad actions the panel carries out, open or closed (tab and fold only while open). Letter keys
        // wait while a text field is typed in; the global key state needs the game in front.
        using photo::key_index;
        static constexpr struct { size_t key; unsigned action; } keyed[] = {
            {key_index("CollapsePanel"), Collapse}, {key_index("CameraNext"), CameraNext},
            {key_index("CameraPrevious"), CameraPrevious}, {key_index("HideSelf"), HideSelf},
            {key_index("HidePartner"), HidePartner}, {key_index("CameraSave"), CameraSave}};
        static_assert([] { for (const auto &k : keyed) if (k.key >= photo::keyCount) return false; return true; }());
        static bool keyHeld[std::size(keyed)];
        constexpr unsigned local = panelShortcuts & ~unsigned(Shutter);
        int foregroundSeen = -1; // asked of the window system only when a key or an action needs it
        const auto foreground = [&] {
            if (foregroundSeen < 0) foregroundSeen = game_in_front();
            return foregroundSeen != 0;
        };
        unsigned actions = pendingShortcuts.fetch_and(~local) & local;
        for (size_t i = 0; i < std::size(keyed); ++i) {
            const bool keyDown = key_down(presentKeys, hotkeys[keyed[i].key]);
            if (keyDown && !keyHeld[i] && !typing && foreground()) actions |= keyed[i].action;
            keyHeld[i] = keyDown;
        }
        if ((actions & Panel) && foreground()) set_open(!open.load());
        if (panelOpen && (actions & SwitchTab)) switchTab.store(1);
        if (panelOpen && (actions & Collapse)) collapseToggle.store(true);
        if (actions & HideSelf) request(HideSelf);
        if (actions & HidePartner) request(HidePartner);
        run_shortcuts(actions);
        if (capture_screen_active() || panelOpen || notice_live() || (overlays_wanted() && photo_active(snapshot())))
            render(device, panelOpen);
        const bool context = ImGui::GetCurrentContext() != nullptr;
        mouseOnPanel.store(!panelOpen || (context && ImGui::GetIO().WantCaptureMouse)); // closed: held back from the first frame it opens
        typingInPanel.store(panelOpen && context && ImGui::GetIO().WantTextInput);
    }
    LeaveCriticalSection(&guiLock);
}

HRESULT reset_device(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *params, Reset next) {
    EnterCriticalSection(&guiLock);
    device_reset();
    photo::release_grade_resources();
    photo::release_accumulation();
    previousGradeResult = S_FALSE;
    nativeWidth = nativeHeight = 0;
    clear_capture();
    if (ready) ImGui_ImplDX9_InvalidateDeviceObjects();
    const HRESULT result = next(device, params);
    if (ready && SUCCEEDED(result)) ImGui_ImplDX9_CreateDeviceObjects();
    LeaveCriticalSection(&guiLock);
    return result;
}

bool capturing() { return open.load() && gameWindow && game_in_front(); }
bool panel_open() { return open.load(); }

photo::InputRoute camera_route(bool focus) {
    const unsigned flags = routeFlags.load();
    const bool panelOpen = capturing();
    bool over = flags & cursorOver;
    if (panelOpen) {
        POINT point{};
        if (GetCursorPos(&point) && ScreenToClient(gameWindow, &point)) {
            AcquireSRWLockShared(&panelBoundsLock);
            over = PtInRect(&panelBounds, point) != FALSE;
            ReleaseSRWLockShared(&panelBoundsLock);
        }
    }
    return photo::camera_input(focus, holdPose.load(), panelOpen, flags & shootingTab, over,
                               flags & editingUI, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
}

void preview_grade(IDirect3DDevice9 *device, const State &state) {
    PERF_SCOPE(perf::parts.grade);
    if (grade.applies(state.view != photo::View::Native || state.frozen || state.hudHidden)) {
        // On screen the vignette and grain follow the photo frame; captured frames leave them to the
        // CPU pass over the finished photo, so tiles never show a per-tile vignette.
        const auto frame = photo::frame_rect(nativeWidth, nativeHeight, photo::Aspect(layout.aspect), layout.frameOffset / 100.f);
        const float uv[4] = {nativeWidth ? float(frame.x) / nativeWidth : 0, nativeHeight ? float(frame.y) / nativeHeight : 0,
                             nativeWidth ? float(frame.w) / nativeWidth : 1, nativeHeight ? float(frame.h) / nativeHeight : 1};
        const HRESULT result = photo::draw_grade(device, grade, uv, !screenEffectsHeld);
        if (result != previousGradeResult) {
            char detail[100];
            snprintf(detail, sizeof detail, "Pre-Present color preview (before overlay chain): HRESULT=0x%08lx",
                     static_cast<unsigned long>(result));
            log_line(detail);
            previousGradeResult = result;
        }
    } else if (previousGradeResult != S_FALSE) {
        log_line("Pre-Present color preview inactive");
        previousGradeResult = S_FALSE;
    }
}

void configure_grade(const photo::Grade &initialGrade) { grade = initialGrade; }
void set_version(const char *text) { versionText = text; }
void shortcut(unsigned actions) { pendingShortcuts.fetch_or(actions); }
bool typing() { return capturing() && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput; }
bool holds_keyboard() { return capturing() && (mouseOnPanel.load() || typingInPanel.load()); }
bool holds_mouse() { return capturing() && mouseOnPanel.load(); }
void configure_tab_keys(int next, int previous) {
    nextTabKey = next;
    previousTabKey = previous;
}
void configure_preview_key(int preview) { previewKey = preview; }
void pad_preview(bool held) { padPreviewHeld.store(held); }
void configure_dof(const photo::DofSettings &initial) {
    dof = initial;
    dof.enabled = false;
}

void configure_capture(int key, const wchar_t *folder, photo::TileSettings settings, PanelLayout window) {
    captureSettings = settings;
    layout = window;
    captureKey = key;
    captureDirectory = photo::capture_folder(folder);
    log_line(("Capture folder: " + photo::path_utf8(captureDirectory)).c_str());
}

bool suppress_capture_hud() { return captureHud.load() && captureHidesHud.load(); }
bool still_capture() { return captureHud.load() && stillCapture.load(); }
bool capture_screen_active() {
    return hudDelay || currentShot == Shot::Png || currentShot == Shot::Quality;
}

bool hold_capture_pose() { return holdPose.load(); }

void invalidate_capture() {
    if (captureHud.load()) {
        end_jitter();
        captureAbort.store(true);
    }
}

bool install(int key, const int *keys, size_t count, bool startInKorean) {
    openKey = key;
    hotkeys = keys;
    hotkeyCount = count;
    useKorean = startInKorean;
    InitializeCriticalSection(&guiLock);
    return true;
}
}
