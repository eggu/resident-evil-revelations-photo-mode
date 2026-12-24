#pragma once
// Shared state of the F5 panel, its capture state machine and the depth of field preview.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <xinput.h>
#include "key_defaults.h"
#include "camera_slots.h"
#include "frame_input.h"
#include <cstdarg>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>
#include <memory>
#include <thread>
#include <system_error>
#include <shellapi.h>
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"
#include "panel.h"
#include "grade_dx9.h"
#include "capture.h"
#include "capture_dx9.h"
#include "tile_capture.h"
#include "engine_filters.h"
#include "perf.h"
#include "lens.h"
#include "accum_dx9.h"
#include "composition.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace panel {
using Reset = HRESULT (WINAPI *)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
inline WNDPROC originalWindowProc;
inline HWND gameWindow;
inline CRITICAL_SECTION guiLock;
inline std::atomic<bool> open{};
inline bool ready, attempted, useKorean;
inline ImFont *koFont;
inline int openKey;
inline const int *hotkeys;
inline size_t hotkeyCount;
inline photo::Grade grade;
inline HRESULT previousGradeResult = S_FALSE;
inline std::atomic<bool> captureHud{};
inline std::atomic<bool> captureHidesHud{true}; // this capture renders without the game HUD
inline std::atomic<bool> stillCapture{};        // a combined (quality) capture: the HUD line is frozen too
inline photo::Image hudFrame;                   // native frame with the HUD, read before a quality capture hides it
inline unsigned hudDelay;
// From the shutter until the photo is done the screen-only effects (vignette, grain, glow) stay off,
// so every frame the capture reads or compares (the HUD frame included) is drawn the same way.
inline bool screenEffectsHeld{};
inline photo::FrameDifference captureNoise{};   // the frozen scene's own two-frame difference
inline std::atomic<bool> holdPose{};
// RE Revelations: frames beyond RE5's warmup before a photo frame is read. The projection getter and the filter
// writes act at the game's camera tick; 0.1 proved "getter applied + 2 presented frames" in game.
constexpr unsigned kEngineSettle = 2;
enum class Shot { None, Png, Stability, Quality, Focus };
inline Shot requestedShot{}, currentShot{};
inline unsigned captureWarmup;
inline photo::Image firstFrame;
inline photo::Pose firstPose;
inline const void *firstCamera;
inline photo::View firstView;
inline int captureKey;
inline HRESULT captureResult = S_FALSE;
inline std::wstring captureDirectory;
inline std::atomic<bool> captureAbort{};
inline std::atomic<std::uint32_t> jitterCode{};
inline std::atomic<const void *> jitterCamera{};
inline std::atomic<unsigned> jitterHits{};
inline std::atomic<uintptr_t> jitterCaller{};
inline std::wstring lastPhoto;
inline photo::TileSettings captureSettings;
inline std::shared_ptr<photo::TileCapture> tiles;
inline bool encoding{};
inline IDirect3DTexture9 *capturePreview{};
inline unsigned nativeWidth{}, nativeHeight{};
inline std::atomic<unsigned> routeFlags{};
constexpr unsigned shootingTab = 1, cursorOver = 2, editingUI = 4;
inline SRWLOCK panelBoundsLock = SRWLOCK_INIT;
inline RECT panelBounds{};
inline PanelLayout layout;
inline bool applyLayout = true, selectTab = true, fitRequested = false;
inline std::atomic<unsigned> jitterTile{};
inline std::atomic<unsigned> projectionConsumers[4], blurDrawn{}, blurSkipped{};
inline std::atomic<bool> skipBlur{};
enum class Probe { None, Identity, BloomOff, PlaneOff, Early, Settled, FilterOff };
inline Probe probe{};
inline photo::Image probeFrame;
inline photo::TileFallback lastFallback{};
inline unsigned onPasses{};
inline photo::DofSettings dof, previewDof;
inline bool dofSliderActive{}, halfShutter{};
inline DWORD dofEditedAt{};
inline bool apertureSession{};
inline std::atomic<unsigned> jitterSample{};
// Fast lens photos: the game thread steps through the samples (sampleRun of them, 0: the capture sets them itself).
inline std::atomic<unsigned> sampleRun{}, gameFrames{}, gameThread{}, foreignProjections{};
inline bool fastLens{}, runLens{}; // this shot
inline unsigned runStart{};
// Weighted fast photos (cat eye, swirl, fringe): which game frame each picture shows, found with one shifted frame.
inline std::atomic<unsigned> markTick{};                                // the shifted game frame, 0: none
inline std::atomic<bool> markNow{};                                    // this game frame is the shifted one
inline std::atomic<bool> pathOn{};                                      // jitterSample counts along lensPath
inline std::array<std::atomic<std::uint16_t>, photo::maxLensSamples> lensPath{};
inline unsigned presents{}, pictureOffset{}, runTick{}, syncStep{};     // picture's game frame: presents + pictureOffset
inline bool synced{};
inline unsigned picture_tick() { return presents + pictureOffset; }
// Lens state read by the projection hook: aperture samples or the two-eye focus probe.
inline std::atomic<bool> lensActive{}, focusProbe{};
inline std::atomic<float> lensFNumber{2.8f}, lensBoost{4}, lensFocus{}, probeSign{}, probeBaseline{}, probeP00{};
inline std::atomic<unsigned> lensCount{1};
// The bokeh of the running lens session, read by the projection hook on the game thread.
inline std::atomic<int> lensShape{0}, lensBlades{5};
inline std::atomic<float> lensRotation{0}, lensRoundness{0}, lensSqueeze{1}, lensSqueezeAngle{0}, lensFringe{0}, lensSwirl{0}, lensHighlight{0};
inline void store_lens_bokeh(const photo::BokehSettings &b) {
    lensShape.store(b.shape), lensBlades.store(b.blades), lensRotation.store(b.rotation), lensRoundness.store(b.roundness),
        lensSqueeze.store(b.squeeze), lensSqueezeAngle.store(b.squeezeAngle), lensFringe.store(b.fringe), lensSwirl.store(b.swirl),
        lensHighlight.store(b.highlight);
}
inline photo::BokehSettings lens_bokeh() {
    return {lensShape.load(), lensBlades.load(), lensRotation.load(), lensRoundness.load(), lensSqueeze.load(),
            lensSqueezeAngle.load(), lensFringe.load(), lensSwirl.load(), lensHighlight.load()};
}
// The accumulation weights of lens sample `index` of `count` (colour fringe, swirl) for a tile of the picture.
photo::LensWeights lens_weights(unsigned index, unsigned count, const photo::BokehSettings &bokeh, const photo::TileWindow &window,
                                const photo::TileWindow &frame);
// The photo camera's unmodified projection scale (P00 = cot(horizontal FOV / 2)).
inline std::atomic<const void *> lensCamera{};
inline std::atomic<float> cameraP00{}, cameraAspect{};
// GPU lens accumulation for photos: sample index inside the current tile and the per-tile count.
inline unsigned gpuSample{}, sessionSamples{};
// Pillarbox of the running capture (read_scene): checked on its first frame, cut off every frame.
inline bool pillarChecked{};
inline unsigned capturePillar{};
inline bool seamRetried;                       // a rejected seam re-renders once (equal guard bands)
inline ULONGLONG stageArm, stageTiles, stageEncode; // quality capture stage start times
inline double captureEstimateMs, lastEstimateMs, lastActualMs; // this and the last capture: estimated and measured
inline double frameMs = 16.7;
// Progressive preview while frozen: inputs, frames to discard after a restart, last input change.
struct Preview {
    bool active;
    photo::Pose pose;
    float focus, fNumber, boost;
    photo::BokehSettings bokeh;
    unsigned discard, target, samples;
    DWORD changed;
};
inline Preview preview{};
inline const char *versionText = "";
// Seam lab: after a rejected vertical seam the same capture measures the upper and lower tile of
// one column under each variant (guards, vertical shift, flipped offset, each engine filter off).
struct SeamVariant {
    enum Kind { Baseline, EqualGuards, Shift, FlipY, FilterOff } kind;
    float shiftY;
    void *unit;
    const char *name;
    double error;
};
struct SeamLab {
    bool active = false, ran = false;
    std::vector<SeamVariant> variants;
    unsigned current = 0, phase = 0, upperIndex = 0, lowerIndex = 0;
    bool unitWasDrawn = false;
    photo::TileLayout layout;
    photo::Image upper;
};
inline SeamLab lab;
// Projection adjustments: the lab's current variant plus the correction it chose for this photo.
inline std::atomic<float> extraShiftY{0};
inline std::atomic<bool> extraFlipY{};
// Screen-space overlays (uImagePlaneFilter) switched off while tiles render; restored with the jitter.
inline std::vector<void *> overlaysOff;
void set_overlays(bool off);
// Shortcuts: pad chords queued by the game thread, the tab switch and the keys that trigger it.
inline std::atomic<unsigned> pendingShortcuts{};
inline std::atomic<int> switchTab{};
inline int nextTabKey = VK_NEXT, previousTabKey = VK_PRIOR;
// Preview key or pad held (the panel is hidden meanwhile); fold requests from the key or the pad.
inline int previewKey = 'B';
inline std::atomic<bool> padPreviewHeld{}, heldPreview{}, collapseToggle{};
// A [Keys] value is down: SHIFT+key needs Shift, and a plain key whose SHIFT+ variant is bound waits for Shift's release.
// Each render-thread caller keeps a snapshot (Present, before Present) and starts its frame, so a key is read once a frame.
inline photo::KeySnapshot presentKeys, shotKeys;
inline bool key_down(photo::KeySnapshot &keys, int key) {
    const auto read = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const bool base = keys.down(key, read), shift = keys.down(VK_SHIFT, read);
    return photo::binding_down(key, base, shift, hotkeys && photo::has_shift_variant(hotkeys, hotkeyCount, key));
}
inline const char *key_name(int key) {
    static char text[8][16];
    static unsigned slot;
    char *out = text[slot++ & 7];
    if (key & 0x100) {
        snprintf(out, 16, "Shift+%s", key_name(key & 0xff));
        return out;
    }
    if (key == VK_OEM_3) return "`";
    if (key == VK_OEM_4) return "[";
    if (key == VK_OEM_6) return "]";
    if (key == VK_OEM_COMMA) return ",";
    if (key == VK_OEM_PERIOD) return ".";
    if (key == VK_OEM_2) return "/";
    if (key == VK_OEM_1) return ";";
    if (key == VK_OEM_7) return "'";
    if (key == VK_OEM_5) return "\\";
    if (key >= VK_F1 && key <= VK_F24) snprintf(out, 16, "F%d", key - VK_F1 + 1);
    else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) snprintf(out, 16, "%c", key);
    else if (key == VK_PRIOR) return "PageUp";
    else if (key == VK_NEXT) return "PageDown";
    else if (key == VK_HOME) return "Home";
    else if (key == VK_END) return "End";
    else if (key == VK_INSERT) return "Insert";
    else if (key == VK_DELETE) return "Delete";
    else if (key == VK_RETURN) return "Enter";
    else if (key == VK_SHIFT) return "Shift";
    else snprintf(out, 16, "0x%02X", key);
    return out;
}
inline std::atomic<bool> pickArmed{}, focusRequested{};
// The mouse goes on to the game while it is off the panel, and so does the keyboard unless a text field of the panel is
// being typed in (copy, paste, a value). Set after each panel frame; true while closed so the first open frame holds.
inline std::atomic<bool> mouseOnPanel{true}, typingInPanel{};
inline std::atomic<float> focusX{.5f}, focusY{.5f};
inline photo::Image focusLeft;
inline unsigned focusStage{};
inline const char *focusMessage{};
inline float focusMeasured{};
inline DWORD lastDofReport{};
inline bool afPending{}, trackingFound{};
inline DWORD lastPhotoTick{};
// Tile layout read by the projection hook (written before jitterCode is set).
inline photo::TileLayout jitterLayout{};
// The photo frame (aspect ratio) on a width x height screen, rendered at `scale`.
inline photo::TileLayout photo_layout(unsigned width, unsigned height, unsigned scale) {
    const auto aspect = photo::Aspect(layout.aspect);
    const auto frame = photo::frame_rect(width, height, aspect, layout.frameOffset / 100.f);
    return photo::frame_layout(width, height, scale, frame.x, frame.y, unsigned(frame.w), unsigned(frame.h),
                               photo::portrait_aspect(aspect) ? height : 0);
}
inline std::wstring aspect_label() {
    const char *tag = photo::aspect_tag(photo::Aspect(layout.aspect));
    return L"-" + std::wstring(tag, tag + strlen(tag));
}


struct LensPlan { float focal, radius, coc; unsigned samples; };

// UI (panel_ui.cpp)
bool korean();
const char *T(const char *en, const char *ko);
void play_shutter();
void set_open(bool value);
void init_gui(IDirect3DDevice9 *device);
void draw_controls();
void render(IDirect3DDevice9 *device, bool panelOpen);
bool overlays_wanted();
void draw_capture_estimate(const State &state);
double capture_estimate_ms(const State &state);
void draw_capture_status();
void draw_depth_of_field(const State &state, int &result);
void draw_settings_tab(State state, int &result);
// Capture state machine (panel_capture.cpp)
void end_jitter();
void clear_capture();
void queue_frame(const photo::TileLayout &tileLayout, unsigned index, unsigned samples, unsigned sample, unsigned warmup);
void queue_native(unsigned warmup);
void queue_tile();
void publish_png(const photo::Image &image, const wchar_t *label);
bool same_capture_view(const State &state, const photo::Image &image);
void abort_capture(HRESULT status, const char *reason);
void start_encoding(photo::TileFallback fallback = photo::TileFallback::None, const char *reason = nullptr);
void accept_tile(photo::Image &image);
void start_lens_tiles();
void apply_variant(const SeamVariant &v, bool on);
bool request_photo(const State &state);
void start_seam_lab();
void retry_seam_once();
void report_stages();
void start_plain_tiles();
void seam_lab_frame(photo::Image &image);
void lens_capture_frame(IDirect3DDevice9 *device, const State &state);
void capture_tile_frame(photo::Image &image);
void focus_frame(const State &state, photo::Image &image);
// Depth of field (panel_dof.cpp)
bool photo_active(const State &state);
inline photo::TileSettings lens_shot_settings(bool aperture, bool fast) { return aperture && fast ? captureSettings.fast_lens() : captureSettings; }
LensPlan lens_plan(unsigned width);
// One frame per lens sample, and no downsample tiles.
inline bool fast_lens_shot() { return captureSettings.lensMode == photo::TileSettings::Fast; }
unsigned shot_lens_samples(unsigned width, const photo::TileLayout &shot, bool fast);
photo::DofMode current_dof_mode(const State &state);
void update_dof(const State &state, Shot shot);
bool half_preview();
bool preview_available(const State &state); // the Preview button's conditions, for the key and pad too
void run_shortcuts(unsigned actions);
bool game_in_front();
void present_frame(IDirect3DDevice9 *device);
HRESULT reset_device(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *params, Reset next);
bool notice_live();                    // a camera notice is on screen (drawn even with the panel closed)
void draw_status_text(const char *text);
void stop_preview(const char *reason);
void update_preview(IDirect3DDevice9 *device, const State &state);
// Vignette and grain for the CPU pass over a photo (only while the colour preview applies).
inline photo::Grade photo_effects() {
    photo::Grade effects{};
    if (!grade.enabled) return effects;
    effects.vignette = grade.vignette;
    effects.vignetteRadius = grade.vignetteRadius;
    effects.vignetteSoftness = grade.vignetteSoftness;
    effects.grain = grade.grain;
    effects.grainSize = grade.grainSize;
    effects.hdf = grade.hdf;
    effects.hdfThreshold = grade.hdfThreshold;
    effects.hdfRadius = grade.hdfRadius;
    effects.halation = grade.halation;
    effects.halationThreshold = grade.halationThreshold;
    effects.halationRadius = grade.halationRadius;
    return effects;
}
// Hooks (panel.cpp)
LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp);
void preview_grade(IDirect3DDevice9 *device, const State &state);
}
