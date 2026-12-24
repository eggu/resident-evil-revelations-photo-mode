#include "panel_internal.h"
#include "tracking.h"
#include <cfloat>
#include <cmath>
#include <algorithm>
#include <string>

// Dear ImGui panel: fonts, tabs and drawing.
namespace panel {
bool korean() { return useKorean && koFont; }
const char *T(const char *en, const char *ko) { return korean() ? ko : en; }

// A one-line notice under the status (camera saved, loaded, nothing to load), for a few seconds.
char noticeText[160];
DWORD noticeTick;
bool notice_live() { return noticeText[0] && GetTickCount() - noticeTick < 3000; }
void notice(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(noticeText, sizeof noticeText, format, args);
    va_end(args);
    noticeTick = GetTickCount();
}

// Saved cameras as the Shoot tab shows them; the keys and pad step through the ones saved on this stage and save
// into the selected slot (the last one loaded or saved), which the status line and the list show.
CameraSlot cameraSlots[6];
char cameraNames[6][40];
bool cameraSlotsRead = false, cameraWithLens = true;
int cameraMessage = 0, cameraMessageSlot = 0, selectedCamera = 0;

void read_camera_slots() {
    for (int i = 1; i <= 5; ++i) read_camera_slot(i, cameraSlots[i]);
    if (!cameraSlotsRead)
        for (int i = 1; i <= 5; ++i) snprintf(cameraNames[i], sizeof cameraNames[i], "%s", cameraSlots[i].name);
    cameraSlotsRead = true;
}

void load_camera(int slot) {
    CameraExtras extras;
    const char *reason = nullptr;
    cameraMessageSlot = slot;
    if (load_camera_slot(slot, extras, reason)) {
        cameraMessage = 2;
        selectedCamera = slot;
        if (extras.lens) {
            dof.focus = extras.focus;
            dof.fNumber = extras.fNumber;
            dof.boost = extras.boost;
            layout.aspect = extras.aspect;
            layout.frameOffset = extras.frameOffset;
        }
        notice(T("Camera %d loaded", "카메라 %d을 불러왔습니다"), slot);
    } else {
        cameraMessage = reason && !strcmp(reason, "stage") ? -3 : -2;
        notice(cameraMessage == -3 ? T("Camera %d was saved on another stage", "카메라 %d은 다른 스테이지에서 저장했습니다") :
                                     T("Camera %d is empty", "카메라 %d이 비어 있습니다"), slot);
    }
}

// The panel's Save button and the save key: an unnamed slot gets "Camera N".
void save_camera(int slot) {
    CameraExtras extras;
    extras.lens = cameraWithLens;
    extras.focus = dof.focus;
    extras.fNumber = dof.fNumber;
    extras.boost = dof.boost;
    extras.aspect = layout.aspect;
    extras.frameOffset = layout.frameOffset;
    char *name = cameraNames[slot];
    if (!name[0]) snprintf(name, sizeof cameraNames[slot], T("Camera %d", "카메라 %d"), slot);
    cameraMessage = save_camera_slot(slot, name, extras) ? 1 : -1;
    cameraMessageSlot = slot;
    read_camera_slot(slot, cameraSlots[slot]);
    if (cameraMessage == 1) {
        selectedCamera = slot;
        notice(T("Camera %d saved", "카메라 %d을 저장했습니다"), slot);
    } else notice("%s", T("Turn on the free or fixed camera to save", "자유 또는 고정 카메라를 켜야 저장할 수 있습니다"));
}

void set_open(bool value) {
    if (open.exchange(value) == value) return;
    log_line(value ? "Photo Mode panel opened" : "Photo Mode panel closed");
    static photo::PanelAuto automatic;
    const auto state = snapshot();
    const auto r = photo::panel_auto(value, layout.autoFreeze, layout.autoFree, state.frozen, state.view, automatic);
    if (r.freeze) request(Freeze);
    if (r.free) request(Free);
    if (r.release) request(ReleaseCamera);
}

void load_font() {
    auto &io = ImGui::GetIO();
    io.Fonts->AddFontDefault();
    char windows[MAX_PATH], path[MAX_PATH + 32];
    if (GetWindowsDirectoryA(windows, sizeof windows)) {
        for (const char *font : {"malgun.ttf", "malgunsl.ttf", "NanumGothic.ttf", "gulim.ttc", "batang.ttc", "unifont.ttf"}) {
            snprintf(path, sizeof path, "%s\\Fonts\\%s", windows, font);
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
            ImFontConfig config;
            config.OversampleH = 1;
            config.PixelSnapH = true;
            koFont = io.Fonts->AddFontFromFileTTF(path, 16, &config, io.Fonts->GetGlyphRangesKorean());
            if (koFont) {
                log_line("Korean Photo Mode font ready");
                return;
            }
        }
    }
    log_line("Korean Photo Mode font unavailable, using English");
}

std::vector<photo::NamedGrade> gradeLibrary; // render thread: read from the INI once (init_gui), then edited here

// What the first panel frame used to do (one 138 ms frame): build the font atlas (the Korean ranges rasterise about
// 11,000 glyphs) and upload it, and read the colour presets from the INI. Done here, at the first
// Present of the session, on the render thread that owns the ImGui context.
void prepare_first_open() {
    LARGE_INTEGER hz, t0, t1, t2;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&t0);
    const bool fonts = ImGui_ImplDX9_CreateDeviceObjects();
    QueryPerformanceCounter(&t1);
    gradeLibrary = read_grade_presets();
    QueryPerformanceCounter(&t2);
    const int width = ImGui::GetIO().Fonts->TexWidth, height = ImGui::GetIO().Fonts->TexHeight;
    char line[200];
    snprintf(line, sizeof line, "Panel prepared before first open: font atlas %dx%d %s in %.1f ms, favourites and presets %.1f ms",
             width, height, fonts ? "built and uploaded" : "upload failed",
             1000.0 * double(t1.QuadPart - t0.QuadPart) / double(hz.QuadPart),
             1000.0 * double(t2.QuadPart - t1.QuadPart) / double(hz.QuadPart));
    log_line(line);
}

void init_gui(IDirect3DDevice9 *device) {
    attempted = true;
    D3DDEVICE_CREATION_PARAMETERS parameters{};
    if (FAILED(device->GetCreationParameters(&parameters)) || !parameters.hFocusWindow) {
        log_line("Photo Mode D3D9 window unavailable");
        return;
    }
    gameWindow = parameters.hFocusWindow;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    load_font();
    if (!ImGui_ImplWin32_Init(gameWindow) || !ImGui_ImplDX9_Init(device)) {
        log_line("Photo Mode ImGui initialization failed");
        return;
    }
    // Publish the forwarding target before our window procedure becomes reachable.
    originalWindowProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(gameWindow, GWLP_WNDPROC));
    if (originalWindowProc) {
        auto previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(gameWindow, GWLP_WNDPROC, LONG_PTR(window_proc)));
        if (previous) {
            originalWindowProc = previous;
            ready = true;
        }
    }
    log_line(ready ? "Photo Mode ImGui D3D9 overlay ready" : "Photo Mode window procedure hook failed");
    if (ready) prepare_first_open();
}

void show_key(int key) {
    if (key == VK_SHIFT) ImGui::TextUnformatted(T("Shift", "Shift 키"));
    else ImGui::TextUnformatted(key_name(key));
}

void unavailable_note(photo::Unavailable reason) {
    using Reason = photo::Unavailable;
    const char *text = nullptr;
    switch (reason) {
        case Reason::Signature: text = T("Game signatures did not match.", "게임 시그니처가 일치하지 않습니다."); break;
        case Reason::Hooks: text = T("The gameplay hooks could not be installed.", "게임플레이 후크를 설치하지 못했습니다."); break;
        case Reason::PauseMenu: text = T("Close the game's pause menu first.", "게임 일시정지 메뉴를 먼저 닫으세요."); break;
        case Reason::NoCamera: text = T("A gameplay camera is required.", "게임플레이 카메라가 필요합니다."); break;
        case Reason::SoloOnly: text = T("Available during solo gameplay.", "싱글 게임플레이 중에 사용할 수 있습니다."); break;
        case Reason::Scene: text = T("Unavailable during loading or a scene transition.", "로딩 또는 장면 전환 중에는 사용할 수 없습니다."); break;
        case Reason::None: break;
    }
    if (text) ImGui::TextWrapped("%s", text);
}

// Puts the next item on the same line when it still fits, otherwise wraps (narrow windows).
void same_line_if_fits(float nextWidth) {
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + nextWidth <= right) ImGui::SameLine();
}
float checkbox_width(const char *label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label, nullptr, true).x;
}
// A one-line choice (radio buttons) that wraps when the window is narrow.
bool radio_row(const char *label, int &value, const char *const *names, int count) {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    for (int i = 0; i < count; ++i) {
        same_line_if_fits(checkbox_width(names[i]));
        if (ImGui::RadioButton(names[i], value == i)) {
            value = i;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}
bool checkbox_inline(const char *label, bool *value, bool first) {
    if (!first) same_line_if_fits(checkbox_width(label));
    return ImGui::Checkbox(label, value);
}
bool button_inline(const char *label, bool first) {
    if (!first) same_line_if_fits(ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2);
    return ImGui::Button(label);
}

// "Label (key)###id": the control's [Keys] binding as it is now, the way the shutter button shows its key; no key, no
// parentheses. The ###id keeps the ImGui id stable when the binding or the language changes.
struct KeyedLabel { char text[128]; };
KeyedLabel keyed(const char *label, int key, const char *id) {
    KeyedLabel out;
    if (key) snprintf(out.text, sizeof out.text, "%s (%s)###%s", label, key_name(key), id);
    else snprintf(out.text, sizeof out.text, "%s###%s", label, id);
    return out;
}
int bound_key(size_t index) { return hotkeys && index < hotkeyCount ? hotkeys[index] : 0; }
// The [Keys] entries whose action is the same as a panel control's.
constexpr size_t freezeKey = photo::key_index("WorldFreeze"), hudKey = photo::key_index("HideHUD"),
                 hideSelfKey = photo::key_index("HideSelf"), hidePartnerKey = photo::key_index("HidePartner"),
                 freeKey = photo::key_index("FreeCamera"), fixedKey = photo::key_index("FixedCamera"),
                 releaseKey = photo::key_index("CameraRelease"), resetKey = photo::key_index("ResetCamera");
static_assert(freezeKey < photo::keyCount && hudKey < photo::keyCount && hideSelfKey < photo::keyCount &&
              hidePartnerKey < photo::keyCount && freeKey < photo::keyCount && fixedKey < photo::keyCount &&
              releaseKey < photo::keyCount && resetKey < photo::keyCount);

void group(const char *heading, const char *description) {
    ImGui::SeparatorText(heading);
    ImGui::SetItemTooltip("%s", description);
}

// A collapsible section whose open state is remembered in the layout (INI).
bool section(int id, const char *label) {
    const bool wasOpen = (layout.sections >> id) & 1;
    ImGui::SetNextItemOpen(wasOpen, ImGuiCond_Always);
    const bool open = ImGui::CollapsingHeader(label);
    if (open != wasOpen) layout.sections ^= 1 << id;
    return open;
}
// A tree node inside a section, remembered the same way; call ImGui::TreePop() when it returns true.
bool subsection(int id, const char *label) {
    const bool wasOpen = (layout.sections >> id) & 1;
    ImGui::SetNextItemOpen(wasOpen, ImGuiCond_Always);
    const bool open = ImGui::TreeNode(label);
    if (open != wasOpen) layout.sections ^= 1 << id;
    return open;
}

// FOV stays in degrees in the settings and INI; the panel shows the 35 mm equivalent focal length.
float view_aspect() {
    const float aspect = cameraAspect.load();
    if (aspect > 0) return aspect;
    const auto size = ImGui::GetIO().DisplaySize;
    return size.x > 0 && size.y > 0 ? size.x / size.y : 16.f / 9;
}
float fov_to_mm(float fov) { return photo::focal_length_for_vertical_fov(fov, view_aspect()); }
float mm_to_fov(float mm) { return photo::vertical_fov_for_focal_length(mm, view_aspect()); }


float capture_progress() {
    if (lab.active && !lab.variants.empty())
        return float(lab.current * 2 + lab.phase) / (lab.variants.size() * 2);
    if (!tiles) return -1;
    if (encoding) {
        const unsigned height = tiles->fallback.load() == photo::TileFallback::None ?
                                tiles->output_height() : tiles->height;
        const unsigned rows = tiles->rows.load();
        return height && rows ? std::min(float(rows) / height, 1.f) : -1.f;
    }
    const unsigned perTile = apertureSession && sessionSamples ? sessionSamples : 1;
    const unsigned done = tiles->frames * perTile + (perTile > 1 ? gpuSample : 0);
    const unsigned total = tiles->total() * perTile;
    return total ? std::min(float(done) / total, 1.f) : -1.f;
}

void draw_capture_status() {
    if (captureHud.load() || hudDelay) {
        if (lab.active && !lab.variants.empty()) {
            char status[120];
            snprintf(status, sizeof status, T("Checking the tile seam %u / %u", "타일 이음새 진단 %u / %u"),
                     lab.current + 1, unsigned(lab.variants.size()));
            ImGui::ProgressBar(capture_progress(), ImVec2(-1, 0), status);
            return;
        }
        if (tiles) {
            char status[170];
            const double estimate = std::ceil(captureEstimateMs / 1000);
            const float progress = capture_progress();
            if (encoding)
                snprintf(status, sizeof status, T("Encoding %.0f%% · estimated %.0f s", "인코딩 %.0f%% · 예상 %.0f초"),
                         100 * std::max(progress, 0.f), estimate);
            else if (apertureSession && sessionSamples) {
                snprintf(status, sizeof status, T("Tile %u / %u · lens %u / %u · estimated %.0f s",
                                                  "타일 %u / %u · 렌즈 %u / %u · 예상 %.0f초"),
                         tiles->frames + 1, tiles->total(), gpuSample, sessionSamples, estimate);
            } else
                snprintf(status, sizeof status, T("Rendering %u / %u · estimated %.0f s", "렌더링 %u / %u · 예상 %.0f초"),
                         tiles->frames, tiles->total(), estimate);
            ImGui::ProgressBar(progress < 0 ? -float(ImGui::GetTime()) : progress, ImVec2(-1, 0), status);
        } else {
            char status[96];
            if (hudDelay || currentShot == Shot::Png || currentShot == Shot::Quality)
                snprintf(status, sizeof status, T("Preparing · estimated %.0f s", "촬영 준비 중 · 예상 %.0f초"),
                         std::ceil(captureEstimateMs / 1000));
            else
                snprintf(status, sizeof status, "%s", T("Preparing capture", "촬영 준비 중"));
            ImGui::ProgressBar(-1.f * float(ImGui::GetTime()), ImVec2(-1, 0), status);
        }
    } else if (captureResult != S_FALSE) {
        if (lastFallback != photo::TileFallback::None && SUCCEEDED(captureResult)) {
            const char *reason = T("tile overlap exceeded the error limit", "타일 겹침 오차가 기준을 초과했습니다");
            if (lastFallback == photo::TileFallback::Identity)
                reason = T("the 1×1 projection differed from the native frame", "1×1 타일 투영이 기본 프레임과 달랐습니다");
            if (lastFallback == photo::TileFallback::Projection)
                reason = T("the gameplay projection was not updated", "게임플레이 투영이 갱신되지 않았습니다");
            ImGui::TextWrapped(T("Saved at screen resolution: %s.", "화면 해상도로 저장했습니다. %s."), reason);
        } else ImGui::TextUnformatted(SUCCEEDED(captureResult) ? T("Completed", "완료") :
                               T("Capture failed. See log.", "촬영에 실패했습니다. 로그를 확인하세요."));
    }
    if (!lastPhoto.empty())
        ImGui::TextWrapped(T("Last file: %s", "마지막 파일: %s"),
                           photo::path_utf8(lastPhoto.substr(lastPhoto.find_last_of(L"\\/") + 1)).c_str());
    ImGui::BeginDisabled(captureDirectory.empty());
    if (ImGui::SmallButton(T("Open photo folder", "사진 폴더 열기"))) {
        if (INT_PTR(ShellExecuteW(gameWindow, L"open", captureDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            log_line("Photo folder could not be opened");
    }
    ImGui::EndDisabled();
}


void draw_depth_of_field(const State &state, int &result) {
    const bool active = photo_active(state);
    ImGui::BeginDisabled(!active || hold_capture_pose());
    if (checkbox_inline(T("Enable##dof", "켜기##dof"), &dof.enabled, true)) {
        log_line(dof.enabled ? "Depth of field ON" : "Depth of field OFF");
        if (dof.enabled) filters::report_native_dof("enabled");
        result = 0;
    }
    ImGui::EndDisabled();
    checkbox_inline(T("Live preview", "실시간 미리 보기"), &layout.liveDof, false);
    if (!active) {
        ImGui::TextWrapped("%s", T("Enable a camera mode, freeze the world, or turn off Show HUD.",
                                    "카메라 모드를 켜거나, 월드를 정지하거나, 'HUD 표시하기'를 해제하세요."));
        return;
    }
    if (!dof.enabled) return;
    bool changed = false;
    const auto lensSlider = [](const char *label, float *value, float min, float max, const char *format, ImGuiSliderFlags flags) {
        const bool edited = ImGui::SliderFloat(label, value, min, max, format, flags);
        dofSliderActive |= ImGui::IsItemActive();
        if (edited || ImGui::IsItemDeactivatedAfterEdit()) dofEditedAt = GetTickCount();
        return edited;
    };
    const char *methods[] = {T("Auto", "자동"), T("Engine", "엔진"), T("Lens samples", "렌즈 누적")};
    if (radio_row(T("Method", "방식"), dof.method, methods, int(std::size(methods)))) {
        log_line(dof.method == 1 ? "Depth of field method: engine" : dof.method == 2 ? "Depth of field method: lens samples" : "Depth of field method: auto");
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Engine: the game's own real-time depth of field, also outside cutscenes. "
                                  "Lens samples: several renders of a frozen photo, with bokeh shapes. Auto picks the engine where it can.",
                                  "엔진: 게임 자체의 실시간 피사계 심도(컷신 밖에서도). "
                                  "렌즈 누적: 정지한 사진을 여러 번 렌더링하며 보케 모양을 고를 수 있습니다. 자동은 가능하면 엔진을 씁니다."));
    if (dof.method == int(photo::DofMethod::Engine) && !filters::native_dof().ready)
        ImGui::TextDisabled("%s", T("The engine depth of field is not available in this scene yet", "이 장면에는 아직 엔진 피사계 심도가 없습니다"));
    ImGui::TextUnformatted(T("Background blur", "배경 흐림"));
    const char *levels[] = {T("Subtle", "약하게"), T("Soft", "조금"), T("Medium", "보통"), T("Strong", "강하게"), T("Maximum", "최대")};
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine();
        const auto &preset = photo::blurPresets[i];
        const bool current = dof.fNumber == preset.fNumber && dof.boost == preset.boost;
        if (current) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(levels[i])) {
            dof.fNumber = preset.fNumber;
            dof.boost = preset.boost;
            changed = true;
        }
        if (current) ImGui::PopStyleColor();
    }
    const char *modes[] = {T("Manual", "수동"), T("One-shot AF", "한 번 AF"), T("Lock-On tracking", "추적(Lock-On)")};
    if (radio_row(T("Focus mode", "초점 방식"), dof.focusMode, modes, int(std::size(modes)))) {
        afPending = dof.focusMode == int(photo::FocusMode::AutoOnce);
        changed = true;
    }
    const auto focusMode = photo::FocusMode(dof.focusMode);
    if (focusMode == photo::FocusMode::Track) {
        const char *points[] = {T("My character: eyes", "내 캐릭터 눈"), T("My character: body", "내 캐릭터 몸"),
                                T("Partner: eyes", "파트너 눈"), T("Partner: body", "파트너 몸")};
        changed |= ImGui::Combo(T("Track", "추적 대상"), &dof.trackPoint, points, std::size(points));
        ImGui::Text(trackingFound ? T("Focus %.0f (following)", "초점 %.0f (따라가는 중)")
                                  : T("Focus %.0f (target not found)", "초점 %.0f (대상을 찾지 못함)"), dof.focus);
    } else {
        changed |= lensSlider(T("Focus distance", "초점 거리"), &dof.focus, photo::minFocus, photo::maxFocus, "%.0f",
                                      ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if (focusMode == photo::FocusMode::AutoOnce)
            ImGui::SetItemTooltip("%s", T("When the camera stops, focus is measured once at the centre of the photo frame.",
                                        "카메라가 멈추면 사진 프레임 가운데에서 한 번 초점을 맞춥니다."));
    }
    if (focusMode == photo::FocusMode::Manual) {
        const bool frozenCamera = state.frozen && state.camera;
        ImGui::BeginDisabled(!frozenCamera || hold_capture_pose() || focusMode == photo::FocusMode::Track);
        if (ImGui::Button(T("Focus on frame centre", "프레임 중앙에 초점"))) {
            // The photo frame's centre (it can be narrower than the screen and shifted by the frame offset).
            const auto frame = photo::frame_rect(nativeWidth, nativeHeight, photo::Aspect(layout.aspect), layout.frameOffset / 100.f);
            focusX.store(nativeWidth ? (frame.x + frame.w * .5f) / nativeWidth : .5f);
            focusY.store(nativeHeight ? (frame.y + frame.h * .5f) / nativeHeight : .5f);
            focusRequested.store(true);
        }
        if (button_inline(pickArmed.load() ? T("Click the scene...", "장면을 클릭하세요...") : T("Focus on a clicked point", "클릭한 지점에 초점"), false))
            pickArmed.store(!pickArmed.load());
        if (!frozenCamera && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("Requires world freeze and a free or fixed camera.", "월드 정지와 자유 또는 고정 카메라가 필요합니다."));
        ImGui::EndDisabled();
        if (focusMessage) {
            if (!strcmp(focusMessage, "ok")) ImGui::Text(T("Measured focus: %.0f", "측정한 초점 거리: %.0f"), focusMeasured);
            else if (!strcmp(focusMessage, "wide"))
                ImGui::TextWrapped(T("Measured focus: %.0f (from a wider area around the point)", "측정한 초점 거리: %.0f (지점 주변을 넓혀 측정)"), focusMeasured);
            else if (!strcmp(focusMessage, "near"))
                ImGui::TextWrapped(T("Measured focus: %.0f (from a nearby point; the clicked spot had no detail)",
                                     "측정한 초점 거리: %.0f (클릭한 곳에 무늬가 없어 가까운 지점으로 측정)"), focusMeasured);
            else if (!strcmp(focusMessage, "flat"))
                ImGui::TextWrapped(T("No detail to measure there; focus kept at %.0f. Pick a textured point or use the slider.",
                                     "그 지점은 측정할 무늬가 없어 초점 %.0f를 유지했습니다. 질감이 있는 곳을 고르거나 슬라이더를 쓰세요."), dof.focus);
            else ImGui::TextWrapped("%s", T("The focus probe could not render.", "초점 측정 렌더링에 실패했습니다."));
        }
    }
    changed |= lensSlider(T("Aperture (f-number)", "조리개(f값)"), &dof.fNumber, photo::minFNumber, photo::maxFNumber,
                                  "f/%.1f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Smaller f-numbers blur more, as on a real lens.", "실제 렌즈처럼 f값이 작을수록 더 흐려집니다."));
    changed |= lensSlider(T("Blur multiplier", "흐림 배율"), &dof.boost, 1, photo::maxBoost, "x%.1f",
                                  ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    {
        const auto plan = lens_plan(nativeWidth ? nativeWidth : 1920);
        ImGui::TextWrapped(T("%.0f mm (35 mm equivalent) · background blur about %.0f px · %u lens samples",
                             "35mm 환산 %.0fmm · 배경 흐림 원 약 %.0fpx · 렌즈 샘플 %u개"),
                           plan.focal, plan.coc, plan.samples);
        if (photo::lens_copy_spacing(plan.coc, plan.samples) > 2 * photo::lensCopySpacing)
            ImGui::TextWrapped("%s", T("The blur is larger than the lens samples can fill: point lights may break into dots. "
                                       "Lower the blur multiplier or raise the f-number.",
                                       "흐림이 렌즈 샘플로 채울 수 있는 크기보다 큽니다. 점광원이 점 무리로 갈라질 수 있으니 흐림 배율을 낮추거나 f값을 올리세요."));
    }
    const bool native = current_dof_mode(state) == photo::DofMode::Native;
    if (!native) {
        auto &b = dof.bokeh;
        using photo::Bokeh;
        // Menu order (the INI keeps the enum values).
        const Bokeh order[] = {Bokeh::Circle, Bokeh::Smooth, Bokeh::Bubble, Bokeh::Onion, Bokeh::CatEye, Bokeh::Blades, Bokeh::Star, Bokeh::Heart};
        const char *names[] = {T("Circle", "원형"), T("Smooth", "부드러운"), T("Bubble", "버블"), T("Onion rings", "양파 링"),
                               T("Cat eye", "고양이 눈"), T("Blades", "조리개 날"), T("Star", "별"), T("Heart", "하트")};
        int item = 0;
        for (int i = 0; i < int(std::size(order)); ++i) if (int(order[i]) == b.shape) item = i;
        if (ImGui::Combo(T("Bokeh", "보케"), &item, names, int(std::size(names)))) {
            b.shape = int(order[item]);
            changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("Shape of out-of-focus highlights. Smooth fades to its edge, bubble has a bright rim, onion rings show "
                                      "concentric lines, ring is a mirror lens; blades, star and heart are shaped openings.",
                                      "초점 밖 밝은 점의 모양입니다. 부드러운은 가장자리로 갈수록 옅어지고, 버블은 테두리가 밝고, 양파 링은 "
                                      "동심원 줄무늬, 링은 미러 렌즈입니다. 조리개 날·별·하트는 그 모양의 조리개입니다."));
        const Bokeh shape = Bokeh(b.shape);
        if (shape == Bokeh::Blades || shape == Bokeh::Star) {
            changed |= ImGui::SliderInt(shape == Bokeh::Star ? T("Points", "꼭짓점") : T("Blades", "날 수"), &b.blades, 5, 9, "%d",
                                        ImGuiSliderFlags_AlwaysClamp);
            changed |= lensSlider(shape == Bokeh::Star ? T("Star depth", "별 깊이") : T("Blade roundness", "날 둥글기"), &b.roundness, 0, 1,
                                  "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        if (shape == Bokeh::Blades || shape == Bokeh::Star || shape == Bokeh::Heart)
            changed |= lensSlider(T("Rotation", "회전"), &b.rotation, 0, 360, "%.0f°", ImGuiSliderFlags_AlwaysClamp);
        changed |= lensSlider(T("Anamorphic", "아나모픽"), &b.squeeze, 1, 2, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        if (b.squeeze > 1.001f)
            changed |= lensSlider(T("Anamorphic angle", "아나모픽 각도"), &b.squeezeAngle, 0, 180, "%.0f°", ImGuiSliderFlags_AlwaysClamp);
        changed |= lensSlider(T("Colour fringe", "색 번짐"), &b.fringe, -1, 1, b.fringe < 0 ? "magenta %.2f" : "green %.2f",
                              ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("Coloured bokeh rims (left magenta, right green), as lenses with axial chromatic aberration show.",
                                      "보케 테두리에 색이 번집니다(왼쪽 마젠타, 오른쪽 초록). 축상 색수차가 있는 렌즈처럼 보입니다."));
        changed |= lensSlider(T("Highlight boost", "하이라이트 부스트"), &b.highlight, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("Bright points keep their brightness when blurred, so bokeh discs stand out. In-focus areas are unchanged.",
                                      "밝은 점이 흐려져도 밝기를 유지해 보케 원판이 또렷해집니다. 초점이 맞은 곳은 바뀌지 않습니다."));
        changed |= lensSlider(T("Swirl", "회오리"), &b.swirl, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("Bokeh toward the picture edges stretches around the centre, like a Helios 44. Takes more lens samples.",
                                      "화면 가장자리의 보케가 중심을 도는 방향으로 늘어납니다(Helios 44 같은 회오리 보케). 렌즈 샘플이 더 필요합니다."));
        if (preview.active)
            ImGui::Text(T("Preview: %u / %u lens samples", "미리 보기: 렌즈 샘플 %u / %u"), preview.samples, preview.target);
        else if (layout.liveDof && state.frozen && state.camera)
            ImGui::TextDisabled("%s", T("Waiting for the camera to settle", "카메라 정지 대기 중"));
        if (!state.frozen || !state.camera) {
            ImGui::TextDisabled("%s", T("Aperture preview unavailable", "렌즈 미리 보기 제한"));
            ImGui::SetItemTooltip("%s", T("Requires world freeze and a free or fixed camera.", "월드 정지와 자유 또는 고정 카메라가 필요합니다."));
        }
    }
    if (changed) {
        dofEditedAt = GetTickCount();
        result = 0;
    }
}

// Pause is the world freeze; the timeline and frame steps move the cutscene's scheduler.
void draw_cutscene_player(const State &state) {
    if (!state.cutsceneLength) return;
    group(T("Cutscene", "컷신"), T("Pause, step and scrub the running cutscene. Voices pause with it and stay silent while slowed or after a jump.",
                                  "진행 중인 컷신을 멈추고, 프레임 단위로 넘기고, 원하는 지점으로 옮깁니다. 음성은 함께 멈추고, 느리게 재생하거나 이동한 뒤에는 그 대사가 생략됩니다."));
    if (ImGui::Button(state.frozen ? T("Play", "재생") : T("Pause", "일시 정지"))) request(Freeze);
    const float frame = state.cutsceneFrame;
    const auto step = [&](const char *label, float delta) {
        ImGui::SameLine();
        if (ImGui::Button(label)) cutscene_seek(photo::cutscene_seek(frame, delta, state.cutsceneLength));
    };
    step("|<##cs", -frame);
    step("-1s##cs", -photo::cutsceneFps);
    step("-1f##cs", -1);
    step("+1f##cs", 1);
    step("+1s##cs", photo::cutsceneFps);
    float scrub = frame;
    char label[48];
    snprintf(label, sizeof label, "%.1f / %.1f s", photo::cutscene_time(frame), photo::cutscene_time(float(state.cutsceneLength)));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##cutscene-time", &scrub, 0, float(state.cutsceneLength), label, ImGuiSliderFlags_AlwaysClamp))
        cutscene_seek(scrub);
    float speed = state.cutsceneSpeed;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .6f);
    if (ImGui::SliderFloat(T("Speed##cs", "속도##cs"), &speed, .25f, 2, "%.2fx", ImGuiSliderFlags_AlwaysClamp)) cutscene_speed(speed);
    ImGui::SameLine();
    if (ImGui::SmallButton("1x##cs-speed")) cutscene_speed(1);
}

// Moves the player or the partner while the world is frozen; the freeze ending puts them back.
void draw_placement(const State &state) {
    group(T("Position", "위치"), T("Move and turn a character while the world is frozen. Unfreezing puts it back.",
                                  "월드 정지 중에 캐릭터를 옮기고 돌립니다. 정지를 풀면 제자리로 돌아갑니다."));
    static int who;
    ImGui::BeginDisabled(!state.frozen);
    ImGui::RadioButton(T("Player##place", "플레이어##place"), &who, 0);
    ImGui::SameLine();
    ImGui::BeginDisabled(!state.partnerAvailable);
    ImGui::RadioButton(T("Partner##place", "파트너##place"), &who, 1);
    ImGui::EndDisabled();
    const bool partner = who == 1 && state.partnerAvailable;
    photo::Placement p = placement(partner);
    bool changed = false;
    const float move = photo::placementMoveLimit, turn = photo::placementAngleLimit;
    changed |= ImGui::SliderFloat(T("X (cm)##place", "X (cm)##place"), &p.x, -move, move, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Y (cm)##place", "Y (cm)##place"), &p.y, -move, move, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Z (cm)##place", "Z (cm)##place"), &p.z, -move, move, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Yaw##place", "좌우 회전##place"), &p.yaw, -turn, turn, "%.0f°", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Pitch##place", "앞뒤 기울기##place"), &p.pitch, -turn, turn, "%.0f°", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Roll##place", "옆 기울기##place"), &p.roll, -turn, turn, "%.0f°", ImGuiSliderFlags_AlwaysClamp);
    if (changed) request_placement(partner, p);
    ImGui::BeginDisabled(photo::placement_zero(p));
    if (ImGui::Button(T("Reset position##place", "위치 초기화##place"))) request_placement(partner, {});
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!state.frozen) ImGui::TextWrapped("%s", T("Freeze the world to move a character.", "캐릭터를 옮기려면 월드를 정지하세요."));
}

void draw_scene_tab(State state) {
    group(T("World", "월드"), T("Pause the scene and choose what is shown.", "장면을 멈추고 화면에 보일 요소를 고릅니다."));
    ImGui::BeginDisabled(state.freezeReason != photo::Unavailable::None);
    if (checkbox_inline(keyed(T("Freeze world", "월드 정지"), bound_key(freezeKey), "freeze").text, &state.frozen, true)) request(Freeze);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(state.cameraReason != photo::Unavailable::None);
    bool showHud = !state.hudHidden;
    if (checkbox_inline(keyed(T("Show HUD", "HUD 표시하기"), bound_key(hudKey), "hud").text, &showHud, false)) request(Hud);
    ImGui::EndDisabled();
    unavailable_note(state.freezeReason);
    draw_cutscene_player(state);
    if (state.freezeReason != state.cameraReason) unavailable_note(state.cameraReason);
    group(T("Characters", "캐릭터"), T("Hide the player or the partner, with shadow, weapon, laser and light.",
                                      "플레이어나 파트너를 그림자, 무기, 레이저, 조명과 함께 숨깁니다."));
    const bool free = state.view == photo::View::Free, fixed = state.view == photo::View::Fixed;
    const bool hideAvailable = state.cameraReason == photo::Unavailable::None &&
                               (free || fixed || state.frozen || state.hudHidden);
    ImGui::BeginDisabled(!hideAvailable || hold_capture_pose());
    if (checkbox_inline(keyed(T("Hide my character", "내 캐릭터 숨기기"), bound_key(hideSelfKey), "hideself").text,
                        &state.selfHidden, true)) request(HideSelf);
    if (checkbox_inline(T("Hide my weapon", "내 무기 숨기기"), &state.selfWeaponHidden, false)) request(HideSelfWeapon);
    ImGui::BeginDisabled(!state.partnerAvailable && !state.partnerHidden && !state.partnerWeaponHidden);
    if (checkbox_inline(keyed(T("Hide partner", "파트너 숨기기"), bound_key(hidePartnerKey), "hidepartner").text,
                        &state.partnerHidden, true)) request(HidePartner);
    if (checkbox_inline(T("Hide partner weapon", "파트너 무기 숨기기"), &state.partnerWeaponHidden, false)) request(HidePartnerWeapon);
    ImGui::EndDisabled();
    if (checkbox_inline(T("Turn off character light", "캐릭터 조명 끄기"), &state.lightHidden, true)) request(HideLight);
    ImGui::EndDisabled();
    if (!hideAvailable && state.cameraReason == photo::Unavailable::None)
        ImGui::TextWrapped("%s", T("Enable a camera mode, freeze the world, or turn off Show HUD.",
                                    "카메라 모드를 켜거나, 월드를 정지하거나, 'HUD 표시하기'를 해제하세요."));
    else if (hideAvailable && !state.partnerAvailable)
        ImGui::TextWrapped("%s", T("No partner in the current player slots.", "현재 플레이어 슬롯에 파트너가 없습니다."));
    draw_placement(state);
}

void draw_camera_section(State state, int &result) {
    auto &s = state.settings;
    ImGui::BeginDisabled(state.cameraReason != photo::Unavailable::None);
    bool free = state.view == photo::View::Free, fixed = state.view == photo::View::Fixed;
    if (checkbox_inline(keyed(T("Free camera", "자유 카메라"), bound_key(freeKey), "free").text, &free, true)) request(Free);
    if (checkbox_inline(keyed(T("Fixed camera", "고정 카메라"), bound_key(fixedKey), "fixed").text, &fixed, false)) request(Fixed);
    ImGui::BeginDisabled(!free && !fixed);
    if (button_inline(keyed(T("Release", "해제"), bound_key(releaseKey), "release").text, false)) request(ReleaseCamera);
    if (button_inline(keyed(T("Reset camera", "카메라 리셋"), bound_key(resetKey), "reset").text, false)) request(ResetCamera);
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    unavailable_note(state.cameraReason);

    // Larger mm is a narrower view: the slider runs from the widest FOV to the telephoto limit.
    const float minimum = zoom_fov_limit(s);
    const float fov = std::clamp(state.fov > 0 ? state.fov : 60, minimum, s.maxFov);
    float mm = fov_to_mm(fov);
    if (ImGui::SliderFloat(T("Field of view", "시야각"), &mm, fov_to_mm(s.maxFov), fov_to_mm(minimum),
                           T("%.0f mm (35 mm eq.)", "35mm 환산 %.0fmm"),
                           ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat | ImGuiSliderFlags_Logarithmic)) {
        s.initialFov = std::clamp(mm_to_fov(mm), minimum, s.maxFov);
        update_settings(s, true);
        result = 0;
    }
    ImGui::SameLine();
    ImGui::Text(T("Zoom x%.1f", "줌 x%.1f"), state.zoom);
}

// Five saved cameras (pose, FOV and zoom; optionally lens and frame), bound to the stage they were saved on.
void draw_camera_slots(const State &state) {
    auto &slots = cameraSlots;
    auto &names = cameraNames;
    int &message = cameraMessage, &messageSlot = cameraMessageSlot;
    if (!cameraSlotsRead) read_camera_slots();
    int chapter = -1;
    const int stage = current_stage(&chapter);
    ImGui::Checkbox(T("Include lens and frame", "렌즈와 프레임도 저장"), &cameraWithLens);
    const bool busy = hold_capture_pose();
    for (int i = 1; i <= 5; ++i) {
        ImGui::PushID(i);
        auto &slot = slots[i];
        // The selected slot (saved over by the save key) is marked; the keys skip other stages' cameras.
        const bool selected = i == selectedCamera;
        ImGui::TextColored(selected ? ImVec4(1.f, .78f, .3f, 1.f) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), selected ? ">%d" : " %d", i);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        if (ImGui::InputTextWithHint("##name", slot.present ? T("Name", "이름") : T("Empty", "비어 있음"), names[i], sizeof names[i],
                                     ImGuiInputTextFlags_EnterReturnsTrue) && slot.present)
            rename_slot("Camera", i, names[i]);
        ImGui::SameLine();
        ImGui::BeginDisabled(busy || !state.camera);
        if (ImGui::SmallButton(T("Save", "저장"))) save_camera(i);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(busy || !slot.present || state.cameraReason != photo::Unavailable::None);
        if (ImGui::SmallButton(T("Load", "불러오기"))) load_camera(i);
        ImGui::EndDisabled();
        if (slot.present && slot.nameLost)
            ImGui::TextDisabled("%s", T("  The old name was damaged before 0.12.3; type it again and press Enter.",
                                         "  이전 이름은 0.12.3 이전 저장 방식 때문에 깨져 복구할 수 없습니다. 다시 입력하고 Enter를 누르세요."));
        if (slot.present)
            ImGui::TextDisabled(T("  %s · stage %d%s%s", "  %s · 스테이지 %d%s%s"), slot.saved, slot.stage,
                                slot.stage != stage ? T(" (other stage)", " (다른 스테이지)") : "",
                                slot.extras.lens ? T(" · lens and frame", " · 렌즈·프레임 포함") : "");
        ImGui::PopID();
    }
    ImGui::TextDisabled(T("Current stage %d", "현재 스테이지 %d"), stage);
    if (message == 1) ImGui::Text(T("Saved camera %d", "카메라 %d을 저장했습니다"), messageSlot);
    else if (message == 2) ImGui::Text(T("Loaded camera %d (free camera)", "카메라 %d을 불러왔습니다(자유 카메라)"), messageSlot);
    else if (message == -1) ImGui::TextWrapped("%s", T("Turn on the free or fixed camera to save.", "자유 또는 고정 카메라를 켜야 저장할 수 있습니다."));
    else if (message == -2) ImGui::Text(T("Camera %d is empty", "카메라 %d이 비어 있습니다"), messageSlot);
    else if (message == -3)
        ImGui::TextWrapped(T("Camera %d was saved on another stage and cannot be used here.",
                             "카메라 %d은 다른 스테이지에서 저장해 이곳에서는 불러올 수 없습니다."), messageSlot);
}

bool grade_slider(const char *label, float &value, float min, float max, const char *help) {
    const bool changed = ImGui::SliderFloat(label, &value, min, max, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", help);
    return changed;
}
bool reset_button(const char *label, photo::GradeGroup group) {
    if (!ImGui::SmallButton(label)) return false;
    grade = photo::reset_group(grade, group);
    return true;
}

bool draw_exposure() {
    bool changed = grade_slider(T("Exposure (EV)", "노출(EV)"), grade.ev, -4, 4, T("Overall brightness in stops.", "전체 밝기를 EV 단위로 조절합니다."));
    changed |= grade_slider(T("Contrast", "대비"), grade.contrast, .25f, 2, T("Separation between light and dark.", "밝은 부분과 어두운 부분의 차이를 조절합니다."));
    changed |= grade_slider(T("Highlights", "밝은 영역"), grade.highlights, -1, 1, T("Adjust bright tones.", "밝은 부분을 조절합니다."));
    changed |= grade_slider(T("Shadows", "어두운 영역"), grade.shadows, -1, 1, T("Adjust dark tones.", "어두운 부분을 조절합니다."));
    changed |= grade_slider(T("Whites", "흰색 계열"), grade.whites, -1, 1, T("Adjust the brightest tones.", "가장 밝은 부분을 조절합니다."));
    changed |= grade_slider(T("Blacks", "검정 계열"), grade.blacks, -1, 1, T("Adjust the darkest tones.", "가장 어두운 부분을 조절합니다."));
    return reset_button(T("Reset exposure", "노출 초기화"), photo::GradeGroup::Exposure) || changed;
}

bool draw_color() {
    bool changed = grade_slider(T("Temperature", "색온도"), grade.temperature, -1, 1, T("Cool to warm.", "차갑게 또는 따뜻하게 조절합니다."));
    changed |= grade_slider(T("Tint", "색조"), grade.tint, -1, 1, T("Green to magenta.", "녹색에서 자홍색 방향으로 조절합니다."));
    changed |= grade_slider(T("Vibrance", "생동감"), grade.vibrance, -1, 1, T("Changes muted colors more than saturated ones.", "채도가 낮은 색에 더 크게 적용합니다."));
    changed |= grade_slider(T("Saturation", "채도"), grade.saturation, 0, 2, T("Changes the intensity of all colors.", "모든 색의 강도를 조절합니다."));
    return reset_button(T("Reset colour", "색감 초기화"), photo::GradeGroup::Color) || changed;
}

const char *filter_name(int filter) {
    const char *names[] = {T("None", "없음"), T("Black and white", "흑백"), T("Sepia", "세피아"), T("Cinematic", "시네마틱"),
                           T("Warm", "따뜻하게"), T("Cool", "차갑게"), T("Faded film", "바랜 필름")};
    return names[std::clamp(filter, 0, int(std::size(names)) - 1)];
}

// Two sliders on one line; the name is part of the value text.
bool slider_pair(const char *id, float &a, float aMin, float aMax, const char *aFormat, const char *aHelp,
                 float &b, float bMin, float bMax, const char *bFormat, const char *bHelp, ImGuiSliderFlags flags = 0) {
    ImGui::PushID(id);
    const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    ImGui::SetNextItemWidth(width);
    bool changed = ImGui::SliderFloat("##a", &a, aMin, aMax, aFormat, ImGuiSliderFlags_AlwaysClamp | flags);
    ImGui::SetItemTooltip("%s", aHelp);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(width);
    changed |= ImGui::SliderFloat("##b", &b, bMin, bMax, bFormat, ImGuiSliderFlags_AlwaysClamp | flags);
    ImGui::SetItemTooltip("%s", bHelp);
    ImGui::PopID();
    return changed;
}

// The engine's own bloom, scaled from the values of the current area.
bool draw_bloom() {
    bool changed = ImGui::Checkbox(T("Bloom", "블룸"), &grade.bloom);
    ImGui::SetItemTooltip("%s", T("Drives the game's bloom. Off keeps the game's own bloom; 1.00 keeps each area's look.",
                                  "게임의 블룸을 조절합니다. 끄면 게임 기본값, 1.00은 지역마다의 원래 느낌입니다."));
    if (!grade.bloom) return changed;
    changed |= slider_pair("bloom1", grade.bloomIntensity, 0, photo::maxBloomIntensity, T("Strength x%.2f", "세기 x%.2f"),
                           T("Brightness of the bloom (0 removes it).", "블룸의 밝기입니다(0이면 없음)."),
                           grade.bloomTint, -1, 1, T("Tint %+.2f", "색조 %+.2f"),
                           T("Cool (blue) to warm (orange).", "차갑게(파랑)에서 따뜻하게(주황)."));
    changed |= slider_pair("bloom2", grade.bloomThreshold, photo::minBloomScale, photo::maxBloomScale, T("Threshold x%.2f", "임계값 x%.2f"),
                           T("Higher: only the brightest parts bloom.", "높을수록 가장 밝은 부분만 번집니다."),
                           grade.bloomSpread, photo::minBloomScale, photo::maxBloomScale, T("Spread x%.2f", "퍼짐 x%.2f"),
                           T("How far the bloom spreads.", "블룸이 퍼지는 정도입니다."), ImGuiSliderFlags_Logarithmic);
    return changed;
}

// Strength (0 = off), then threshold and radius on one line while it is on.
bool draw_glow_effect(const char *label, const char *id, float &strength, float &threshold, float &radius, const char *help) {
    ImGui::PushID(id);
    bool changed = ImGui::SliderFloat(label, &strength, 0, 1, strength > 0 ? "%.2f" : T("Off", "끔"), ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", help);
    if (strength > 0) {
        float percent = radius * 100;
        if (slider_pair("detail", threshold, .05f, 1, T("Threshold %.2f", "임계값 %.2f"),
                        T("Brightness (linear) where the glow starts.", "번지기 시작하는 밝기(선형)입니다."),
                        percent, .5f, 10, T("Radius %.1f%%", "반경 %.1f%%"),
                        T("Glow radius as a share of the frame height (the same in every output size).",
                          "프레임 높이 대비 번짐 반경입니다(출력 크기와 관계없이 같음)."))) {
            radius = percent / 100;
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

bool draw_effects() {
    const char *filters[] = {filter_name(0), filter_name(1), filter_name(2), filter_name(3), filter_name(4), filter_name(5), filter_name(6)};
    bool changed = ImGui::Combo(T("Colour filter", "색 필터"), &grade.filter, filters, std::size(filters));
    changed |= ImGui::SliderFloat(T("Vignette", "비네트 강도"), &grade.vignette, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Vignette radius", "비네트 반경"), &grade.vignetteRadius, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Vignette softness", "비네트 부드러움"), &grade.vignetteSoftness, .05f, 1, "%.2f",
                                  ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Film grain", "필름 그레인"), &grade.grain, 0, .3f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Grain size", "그레인 크기"), &grade.grainSize, 0, photo::grainMaxSize, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", T("0 is the finest grain (one pixel of a 1080-line frame); it keeps its size in larger photos.",
                                  "0이 가장 고운 입자(1080줄 화면의 한 픽셀)이며, 큰 사진에서도 같은 크기로 보입니다."));
    changed |= draw_bloom();
    changed |= draw_glow_effect(T("Highlight diffusion", "하이라이트 디퓨전"), "hdf", grade.hdf, grade.hdfThreshold, grade.hdfRadius,
                                T("A soft, wide glow around bright highlights with slightly lower contrast, like a diffusion filter.",
                                  "디퓨전 필터처럼 밝은 하이라이트 주변으로 넓고 부드럽게 번지고 대비가 조금 낮아집니다."));
    changed |= draw_glow_effect(T("Halation", "할레이션"), "halation", grade.halation, grade.halationThreshold, grade.halationRadius,
                                T("A warm red-orange glow hugging bright edges, as on film.",
                                  "필름처럼 밝은 가장자리를 따라 붉은 주황빛이 번집니다."));
    return reset_button(T("Reset effects", "효과 초기화"), photo::GradeGroup::Effects) || changed;
}

const char *blur_level_name(float fNumber, float boost) {
    const char *levels[] = {T("Subtle", "약하게"), T("Soft", "조금"), T("Medium", "보통"), T("Strong", "강하게"), T("Maximum", "최대")};
    for (int i = 0; i < 5; ++i)
        if (photo::blurPresets[i].fNumber == fNumber && photo::blurPresets[i].boost == boost) return levels[i];
    return nullptr;
}

// Every value of a preset, as a tooltip.
void grade_tooltip(const photo::NamedGrade &p) {
    const auto &g = p.grade;
    char blurText[48];
    const char *blur = blur_level_name(p.fNumber, p.boost);
    if (p.fNumber <= 0) snprintf(blurText, sizeof blurText, "%s", T("unchanged", "바꾸지 않음"));
    else if (blur) snprintf(blurText, sizeof blurText, "%s", blur);
    else snprintf(blurText, sizeof blurText, "f/%.1f x%.1f", p.fNumber, p.boost);
    ImGui::SetItemTooltip(T("Filter %s\nExposure %+.2f EV, contrast %.2f, saturation %.2f, vibrance %+.2f\n"
                            "Temperature %+.2f, tint %+.2f\nVignette %.2f, grain %.3f\n"
                            "Bloom %s x%.2f, diffusion %.2f, halation %.2f\nBlur %s",
                            "필터 %s\n노출 %+.2f EV, 대비 %.2f, 채도 %.2f, 생동감 %+.2f\n"
                            "색온도 %+.2f, 틴트 %+.2f\n비네트 %.2f, 그레인 %.3f\n"
                            "블룸 %s x%.2f, 디퓨전 %.2f, 할레이션 %.2f\n흐림 %s"),
                          filter_name(g.filter), g.ev, g.contrast, g.saturation, g.vibrance, g.temperature, g.tint, g.vignette, g.grain,
                          g.bloom ? T("on", "켬") : T("off", "끔"), g.bloomIntensity, g.hdf, g.halation, blurText);
}

bool same_grade(const photo::Grade &a, const photo::Grade &b) { return photo::grade_to_ini(a) == photo::grade_to_ini(b); }

// One named list like the lighting presets: choose, save under a name (overwrites that name),
// rename and delete. The default looks are ordinary entries; the restore button re-adds missing ones.
void draw_presets_section(int &result) {
    auto &library = gradeLibrary;
    static int choice = -1, message = 0;
    static photo::Grade applied;
    static char name[photo::kGradeNameBytes + 1] = "";
    if (choice >= int(library.size())) choice = -1;
    std::string current = choice >= 0 ? library[choice].name : std::string(T("(none)", "(없음)"));
    if (choice >= 0 && !same_grade(applied, grade)) current += T(" (modified)", " (수정됨)");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    if (ImGui::BeginCombo(T("Preset##grade-preset", "프리셋##grade-preset"), current.c_str())) {
        if (library.empty()) ImGui::TextDisabled("%s", T("No presets", "프리셋 없음"));
        for (int i = 0; i < int(library.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(library[i].name.c_str(), choice == i)) {
                grade = applied = library[i].grade;
                if (library[i].fNumber > 0) {
                    dof.fNumber = library[i].fNumber;
                    dof.boost = library[i].boost;
                }
                choice = i;
                snprintf(name, sizeof name, "%s", library[i].name.c_str());
                message = 0;
                result = 0;
            }
            grade_tooltip(library[i]);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const auto commit = [&](std::vector<photo::NamedGrade> next, int nextChoice, int done) {
        if (!save_grade_presets(next)) return void(message = -1);
        library = std::move(next);
        choice = nextChoice;
        message = done;
    };
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    ImGui::InputTextWithHint("##grade-preset-name", T("Name", "이름"), name, sizeof name);
    const bool nameValid = photo::grade_name_valid(name);
    const int existing = photo::find_grade(library, name);
    ImGui::SameLine();
    ImGui::BeginDisabled(!nameValid);
    if (ImGui::SmallButton(existing >= 0 ? T("Overwrite", "덮어쓰기") : T("Save", "저장"))) {
        auto next = library;
        const int at = photo::upsert_grade(next, {name, grade, dof.fNumber, dof.boost});
        commit(next, at, 1);
        if (message == 1) applied = grade;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", T("Saves the adjustments, effects and the blur level under this name.",
                                  "보정, 효과와 흐림 단계를 이 이름으로 저장합니다."));
    const bool selected = choice >= 0;
    ImGui::SameLine();
    ImGui::BeginDisabled(!selected || !nameValid || existing >= 0);
    if (ImGui::SmallButton(T("Rename", "이름 변경"))) {
        auto next = library;
        if (photo::rename_grade(next, choice, name)) commit(next, choice, 2);
        else message = -1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!selected);
    if (ImGui::SmallButton(T("Delete", "삭제"))) {
        auto next = library;
        if (photo::remove_grade(next, choice)) commit(next, -1, 3);
        if (message == 3) name[0] = 0;
    }
    ImGui::EndDisabled();
    if (ImGui::SmallButton(T("Restore default presets", "기본 프리셋 복원"))) {
        auto next = library;
        const int added = photo::restore_default_grades(next);
        if (added) commit(next, choice, 4);
        else message = 5;
    }
    ImGui::SetItemTooltip("%s", T("Adds back the default looks that are missing from the list. Your presets and edited defaults stay as they are.",
                                  "목록에 없는 기본 프리셋만 다시 추가합니다. 사용자 프리셋과 수정한 기본 프리셋은 그대로 둡니다."));
    const char *messages[] = {T("Could not save presets.", "프리셋을 저장하지 못했습니다."), nullptr, T("Preset saved.", "프리셋을 저장했습니다."),
                              T("Preset renamed.", "프리셋 이름을 바꿨습니다."), T("Preset deleted.", "프리셋을 삭제했습니다."),
                              T("Default presets restored.", "기본 프리셋을 복원했습니다."),
                              T("All default presets are already in the list.", "기본 프리셋이 모두 목록에 있습니다.")};
    if (message && messages[message + 1]) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", messages[message + 1]);
    }
}

// Exposure, colour, effects and presets under one switch; bits 9 and 10 are the new subsections.
void draw_adjustments(int &result) {
    bool changed = ImGui::Checkbox(T("Enable##grade", "켜기##grade"), &grade.enabled);
    if (FAILED(previousGradeResult))
        ImGui::TextWrapped("%s", T("The Direct3D preview is unavailable.", "Direct3D 보정 미리 보기를 사용할 수 없습니다."));
    const auto sub = [&](int id, const char *label, bool (*draw)()) {
        if (!subsection(id, label)) return;
        changed |= draw();
        ImGui::TreePop();
    };
    sub(9, T("Exposure###sub-exposure", "노출###sub-exposure"), draw_exposure);
    sub(10, T("Colour###sub-color", "색감###sub-color"), draw_color);
    sub(6, T("Effects###sec-effects", "효과###sec-effects"), draw_effects);
    if (changed) result = 0;
    const bool presetsOpen = subsection(7, T("Presets###sec-presets", "프리셋###sec-presets"));
    ImGui::SetItemTooltip("%s", T("Named looks: the default ones and your own, all editable.",
                                  "이름 붙인 보정: 기본 프리셋과 사용자 프리셋, 모두 수정할 수 있습니다."));
    if (presetsOpen) {
        draw_presets_section(result);
        ImGui::TreePop();
    }
}

void draw_composition() {
    const char *guides[] = {T("Off", "끄기"), T("Rule of thirds", "3분할"), T("Golden ratio", "황금비"), T("Centre cross", "중앙 십자")};
    radio_row(T("Grid", "격자"), layout.guide, guides, int(std::size(guides)));
    ImGui::Checkbox(T("Horizon level", "수평선 표시"), &layout.horizon);
    const char *aspects[] = {T("Full screen", "화면 전체"), T("2:3 portrait", "2:3 세로"), T("3:4 portrait", "3:4 세로"),
                             "3:2", "4:3", "16:9", "1:1"};
    radio_row(T("Frame", "화면비"), layout.aspect, aspects, int(std::size(aspects)));
    if (layout.aspect) {
        float offset = layout.frameOffset / 100.f;
        if (ImGui::SliderFloat(T("Frame position", "프레임 위치"), &offset, -1, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp))
            layout.frameOffset = int(std::lround(offset * 100));
        ImGui::SameLine();
        if (ImGui::SmallButton(T("Centre", "가운데"))) layout.frameOffset = 0;
    }

}

void draw_output_section(State state, int &result) {
    const char *qualities[] = {"1x", T("2x downsample", "2x 다운샘플"), "2x", "3x"};
    int quality = captureSettings.downsample ? 1 : captureSettings.grid == 1 ? 0 : int(captureSettings.grid);
    if (radio_row(T("Output", "출력"), quality, qualities, int(std::size(qualities)))) {
        captureSettings.downsample = quality == 1;
        captureSettings.grid = quality <= 1 ? 1 : unsigned(quality);
        result = 0;
    }
    const char *lensModes[] = {T("Fast", "빠르게"), T("Tiles", "타일")};
    if (radio_row(T("Depth of field shot", "심도 촬영 방식"), captureSettings.lensMode, lensModes, int(std::size(lensModes)))) result = 0;
    ImGui::SetItemTooltip("%s", T("Lens-sample photos. Fast: one frame per sample, and 2x downsample without tiles. Tiles: slower, four frames per sample.",
                                  "렌즈 샘플 사진에 적용됩니다. 빠르게: 샘플당 한 프레임, 2x 다운샘플은 타일 없이. 타일: 샘플당 네 프레임으로 느림."));
    const char *lensQualities[] = {T("Fast", "빠름"), T("High", "고품질")};
    int lensQuality = captureSettings.lensHighQuality;
    if (radio_row(T("Shot quality", "촬영 품질"), lensQuality, lensQualities, int(std::size(lensQualities)))) {
        captureSettings.lensHighQuality = lensQuality == 1;
        result = 0;
    }
    ImGui::SetItemTooltip("%s", T("Depth of field photos. High: more lens samples for a large blur, so big bokeh has no dots. It takes several times longer "
                                  "there; a small blur takes the same time.",
                                  "심도 사진에 적용됩니다. 고품질: 흐림이 크면 렌즈 샘플을 늘려 큰 보케의 점무늬를 없앱니다. 이때 몇 배 오래 걸리고, "
                                  "흐림이 작으면 시간이 같습니다."));
    const char *sampleLabels[] = {"1", "4", "8"};
    int sample = captureSettings.samples == 1 ? 0 : captureSettings.samples == 4 ? 1 : 2;
    if (radio_row(T("Samples per tile", "타일당 샘플"), sample, sampleLabels, int(std::size(sampleLabels)))) {
        const unsigned counts[] = {1, 4, 8};
        captureSettings.samples = counts[sample];
        result = 0;
    }
    draw_capture_estimate(state);
#ifdef PHOTO_MODE_DEVELOPER
    if (ImGui::TreeNode(T("Advanced capture diagnostics###diagnostics", "고급 촬영 진단###diagnostics"))) {
        if (checkbox_inline(T("Diagnostic mode (slow)", "진단 모드(느림)"), &captureSettings.diagnostics, true)) result = 0;
        ImGui::SetItemTooltip("%s", T("Runs the seam lab and motion blur comparisons inside the photo.",
                                      "촬영 안에서 이음새 진단과 모션 블러 비교를 함께 실행합니다."));
        if (checkbox_inline(T("Save raw tile frames", "타일 원본 PNG 저장"), &captureSettings.rawTiles, false)) result = 0;
        bool changedROI = ImGui::SliderFloat(T("Region X", "진단 영역 가로 위치"), &captureSettings.regionX, 0, 1);
        ImGui::SetItemTooltip("%s", T("Fit the outline to the characters for separate overlap measurements.",
                                      "윤곽선을 캐릭터 영역에 맞추면 겹침 오차를 따로 측정합니다."));
        changedROI |= ImGui::SliderFloat(T("Region Y", "진단 영역 세로 위치"), &captureSettings.regionY, 0, 1);
        changedROI |= ImGui::SliderFloat(T("Region width", "진단 영역 너비"), &captureSettings.regionWidth, .05f, 1);
        changedROI |= ImGui::SliderFloat(T("Region height", "진단 영역 높이"), &captureSettings.regionHeight, .05f, 1);
        if (changedROI) result = 0;
        const auto size = ImGui::GetIO().DisplaySize;
        const auto &r = captureSettings;
        ImGui::GetForegroundDrawList()->AddRect(
            ImVec2(size.x * std::max(0.f, r.regionX - r.regionWidth / 2), size.y * std::max(0.f, r.regionY - r.regionHeight / 2)),
            ImVec2(size.x * std::min(1.f, r.regionX + r.regionWidth / 2), size.y * std::min(1.f, r.regionY + r.regionHeight / 2)),
            IM_COL32(82, 220, 255, 255));
        ImGui::TreePop();
    }
#endif
}

// The shooting flow: scene, framing, camera, lens and focus, exposure, effects, presets, output.
void draw_capture_tab(State state, int &result) {
    if (section(0, T("Scene###sec-scene", "장면###sec-scene"))) draw_scene_tab(state);
    if (section(1, T("Composition###sec-composition", "구도###sec-composition"))) draw_composition();
    if (section(2, T("Camera###sec-camera", "카메라###sec-camera"))) {
        draw_camera_section(state, result);
        if (subsection(3, T("Saved cameras###sec-slots", "카메라 저장###sec-slots"))) {
            draw_camera_slots(state);
            ImGui::TreePop();
        }
    }
    if (section(4, T("Depth of field###sec-lens", "피사계 심도###sec-lens"))) draw_depth_of_field(state, result);
    if (section(5, T("Adjustments###sec-grade", "보정###sec-grade"))) draw_adjustments(result);
    if (section(8, T("Frame and resolution###sec-output", "해상도·출력###sec-output"))) draw_output_section(state, result);
}

// Estimated time of the next photo, from how the capture runs, corrected by the last measured capture.
double capture_estimate_ms(const State &state) {
    if (!nativeWidth || !nativeHeight) return 0;
    const bool fast = fast_lens_shot();
    const auto settings = lens_shot_settings(current_dof_mode(state) == photo::DofMode::Aperture, fast);
    const unsigned scale = settings.render_grid();
    const auto shot = photo_layout(nativeWidth, nativeHeight, scale);
    const bool aperture = current_dof_mode(state) == photo::DofMode::Aperture;
    photo::CapturePlan plan;
    plan.tiles = shot.count();
    plan.samples = aperture ? 1 : captureSettings.samples;
    plan.lensSamples = aperture ? shot_lens_samples(nativeWidth, shot, fast) : 0;
    plan.lensFrames = fast ? 1 : 2 + kEngineSettle;
    plan.nativeMegapixels = nativeWidth * double(nativeHeight) / 1e6;
    const unsigned outW = settings.downsample ? shot.outW / 2 : shot.outW;
    const unsigned outH = settings.downsample ? shot.outH / 2 : shot.outH;
    plan.outputMegapixels = outW * double(outH) / 1e6;
    plan.hudLayer = !state.hudHidden;
    plan.diagnostics = captureSettings.diagnostics;
    return photo::calibrated_estimate(photo::estimate_capture_ms(plan, frameMs), lastEstimateMs, lastActualMs);
}

// The time the shutter takes now: the photo being taken, or the next one.
double photo_time_ms(const State &state) {
    if (hudDelay || currentShot == Shot::Png || currentShot == Shot::Quality) return captureEstimateMs;
    return capture_estimate_ms(state);
}

// Output size, time and render count of the next photo (only the photo frame is rendered).
void draw_capture_estimate(const State &state) {
    if (!nativeWidth || !nativeHeight) return;
    const bool aperture = current_dof_mode(state) == photo::DofMode::Aperture;
    const bool fast = fast_lens_shot();
    const auto settings = lens_shot_settings(aperture, fast);
    const auto shot = photo_layout(nativeWidth, nativeHeight, settings.render_grid());
    const unsigned outW = settings.downsample ? shot.outW / 2 : shot.outW;
    const unsigned outH = settings.downsample ? shot.outH / 2 : shot.outH;
    const unsigned lensSamples = aperture ? shot_lens_samples(nativeWidth, shot, fast) : 0;
    const unsigned renders = shot.count() * (aperture ? lensSamples : captureSettings.samples);
    ImGui::Text(T("%u × %u px · Approximately %.0f s", "%u × %u px · 약 %.0f초"), outW, outH, std::ceil(photo_time_ms(state) / 1000));
    if (lastActualMs > 0)
        ImGui::TextDisabled(T("Last photo: estimated %.0f s, took %.1f s", "직전 촬영: 예상 %.0f초, 실제 %.1f초"),
                            std::ceil(lastEstimateMs / 1000), lastActualMs / 1000);
    if (aperture)
        ImGui::TextWrapped(T("Depth of field: %u tile(s) × %u lens samples = %u renders",
                             "피사계 심도: 타일 %u개 × 렌즈 샘플 %u개 = 렌더링 %u회"),
                           shot.count(), lensSamples, renders);
    else if (shot.count() > 1)
        ImGui::TextWrapped(T("%u tiles cover the frame", "타일 %u개로 프레임을 덮습니다"), shot.count());
}

// Pinned under the tabs: progress, result and the shutter.
void draw_shutter(const State &state) {
    const unsigned grid = captureSettings.render_grid();
    const bool aperture = current_dof_mode(state) == photo::DofMode::Aperture;
    const bool quick = !aperture && !photo::portrait_aspect(photo::Aspect(layout.aspect)) && grid == 1 && captureSettings.samples == 1;
    const bool tooLarge = nativeWidth && (!photo::capture_size(nativeWidth, nativeHeight) ||
                                        !photo::layout_valid(photo_layout(nativeWidth, nativeHeight, grid)));
    if (tooLarge) ImGui::TextWrapped("%s", T("This output exceeds the capture size limit.", "촬영 해상도 상한을 넘었습니다."));
    if (!quick && (!state.frozen || !state.camera))
        ImGui::TextWrapped("%s", T("Freeze the world and enable free or fixed camera.", "월드를 정지하고 자유 또는 고정 카메라를 켜세요."));
    ImGui::BeginDisabled(state.cameraReason != photo::Unavailable::None || tooLarge || (!quick && (!state.frozen || !state.camera)));
    const float buttonHeight = ImGui::GetFrameHeight() * 1.55f;
    const auto preview = keyed(T("Preview", "미리보기"), previewKey, "preview");
    const char *previewLabel = preview.text;
    const float previewWidth = ImGui::CalcTextSize(previewLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
    const float shutterWidth = ImGui::GetContentRegionAvail().x - previewWidth - ImGui::GetStyle().ItemSpacing.x;
    auto shutter = keyed(T("Take photo", "촬영"), captureKey, "shutter");
    if (const double ms = photo_time_ms(state); ms > 0) {
        char timed[64];
        snprintf(timed, sizeof timed, T("Take photo · ~%.0f s", "촬영 · 약 %.0f초"), std::ceil(ms / 1000));
        const auto label = keyed(timed, captureKey, "shutter");
        // A narrow window keeps the plain label.
        if (ImGui::CalcTextSize(label.text, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2 <= shutterWidth) shutter = label;
    }
    if (ImGui::Button(shutter.text, ImVec2(shutterWidth, buttonHeight))) request_photo(state);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!preview_available(state));
    ImGui::Button(previewLabel, ImVec2(previewWidth, buttonHeight));
    ImGui::SetItemTooltip(T("Hold to preview the shot without guides. %s held also hides this window.",
                            "누르는 동안 안내선 없이 촬영 결과를 미리 봅니다. %s 키를 누르고 있으면 이 창도 숨깁니다."), key_name(previewKey));
    halfShutter = ImGui::IsItemActive();
    ImGui::EndDisabled();
    draw_capture_status();
}

void draw_settings_tab(State state, int &result) {
    auto &s = state.settings;
    const bool pushed = korean();
    bool changed = false;
    group(T("Window", "창"), T("The window spans the game screen height at one edge.", "창은 게임 화면 높이에 맞춰 한쪽 가장자리에 붙습니다."));
    if (ImGui::Button(T("Fit to screen height", "화면 높이에 맞춤"))) {
        layout.fit = true;
        fitRequested = true;
    }
    ImGui::SameLine();
    bool rightEdge = layout.right;
    if (ImGui::Checkbox(T("Right edge", "오른쪽에 붙이기"), &rightEdge)) {
        layout.right = rightEdge;
        layout.fit = true;
        fitRequested = true;
    }
    group(T("When the panel opens", "패널을 열 때"),
          T("Closing the panel undoes only what opening it turned on.", "패널을 닫으면 열 때 켠 것만 되돌립니다."));
    ImGui::Checkbox(T("Freeze the world", "월드 정지"), &layout.autoFreeze);
    ImGui::Checkbox(T("Start the free camera", "자유 카메라 시작"), &layout.autoFree);
    group(T("Status", "상태 표시"), T("A small summary in a screen corner while a photo feature is on (never in photos).",
                                       "포토 기능이 켜져 있을 때 화면 구석에 작은 요약을 보여 줍니다(사진에는 들어가지 않음)."));
    ImGui::Checkbox(T("Show status", "상태 표시"), &layout.status);
    const char *corners[] = {T("Bottom left", "왼쪽 아래"), T("Bottom right", "오른쪽 아래"), T("Top left", "왼쪽 위"), T("Top right", "오른쪽 위")};
    radio_row(T("Position", "위치"), layout.statusCorner, corners, 4);
    ImGui::SliderInt(T("Opacity", "투명도"), &layout.statusAlpha, 10, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    group(T("Depth of field", "피사계 심도"), T("How long the lens preview waits after a change.",
                                                 "설정을 바꾼 뒤 렌즈 미리 보기를 시작하기까지 기다리는 시간입니다."));
    static bool delayDirty;
    delayDirty |= ImGui::SliderInt(T("Preview delay", "미리 보기 대기"), &layout.dofDelayMs, 0, 3000, "%d ms", ImGuiSliderFlags_AlwaysClamp);
    if (delayDirty && !ImGui::IsItemActive()) {
        save_panel_layout(layout);
        delayDirty = false;
    }
    group(T("Shutter sound", "셔터음"), T("A short click when a photo is taken.", "촬영할 때 짧은 찰칵 소리를 냅니다."));
    ImGui::Checkbox(T("Play shutter sound", "셔터음 재생"), &layout.shutter);
    ImGui::BeginDisabled(!layout.shutter);
    const char *kinds[] = {T("Mechanical (recorded)", "기계식(녹음)"), T("Synthesized", "합성음")};
    if (radio_row(T("Sound", "소리"), layout.shutterKind, kinds, 2)) play_shutter();
    ImGui::SliderInt(T("Volume", "음량"), &layout.shutterVolume, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) play_shutter();
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!state.frozen || !state.camera);
    if (ImGui::SmallButton(T("Measure frame stability", "프레임 안정성 측정"))) requestedShot = Shot::Stability;
    ImGui::EndDisabled();
    group(T("Zoom", "줌"), T("Wheel and trigger zoom behaviour.", "휠과 트리거 줌 동작입니다."));
    changed |= ImGui::SliderFloat(T("Zoom speed", "줌 속도"), &s.zoomStep, 0.02f, 0.8f, "%.2f");
    changed |= ImGui::SliderFloat(T("Zoom smoothing (s)", "줌 보간 시간(초)"), &s.zoomSmoothing, .015f, 1.f, "%.2f");
    group(T("Movement", "이동"), T("Adjust free camera movement and rotation.", "자유 카메라의 이동과 회전을 조절합니다."));
    changed |= ImGui::SliderFloat(T("Move speed", "이동 속도"), &s.speed, 1, 20000, "%.0f",
                                      ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Fast multiplier", "빠른 이동 배율"), &s.fast, 1, 20, "%.1f",
                                   ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Mouse sensitivity", "마우스 감도"), &s.sensitivity, .001f, 2, "%.3f",
                                   ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderFloat(T("Roll speed", "회전 속도"), &s.rollRate, 1, 360, "%.0f",
                                   ImGuiSliderFlags_AlwaysClamp);
    group(T("Controller", "패드"), T("These settings use the first XInput controller.",
                                  "첫 번째 XInput 패드에 적용됩니다."));
    changed |= ImGui::SliderFloat(T("Stick deadzone", "스틱 데드존"), &s.padDeadzone, 0, .8f, "%.2f");
    changed |= ImGui::SliderFloat(T("Look sensitivity", "패드 시점 감도"), &s.padSensitivity, 15, 360, "%.0f");
    changed |= ImGui::Checkbox(T("Invert vertical look", "패드 상하 시점 반전"), &s.invertPadY);
    const bool advanced = ImGui::CollapsingHeader(T("Advanced###advanced", "고급###advanced"));
    ImGui::SetItemTooltip("%s", T("Field-of-view key speed and limits.", "시야각 단축키의 조절 속도와 범위입니다."));
    if (advanced) {
        // A key changes the FOV linearly in degrees, so its speed stays in degrees per second.
        changed |= ImGui::SliderFloat(T("FOV key speed", "시야각 조절 속도"), &s.fovRate, 1, 180,
                                      T("%.0f deg/s", "초당 %.0f도"), ImGuiSliderFlags_AlwaysClamp);
        // The widest FOV is the shortest focal length; the telephoto end is fixed at 150 mm.
        float wide = fov_to_mm(s.maxFov);
        if (ImGui::SliderFloat(T("Wide-angle limit", "광각 한계"), &wide, fov_to_mm(150), fov_to_mm(s.minFov + .1f),
                               T("%.1f mm (35 mm eq.)", "35mm 환산 %.1fmm"),
                               ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic)) {
            s.maxFov = std::clamp(mm_to_fov(wide), s.minFov + .1f, 150.f);
            changed = true;
        }
        ImGui::SetItemTooltip("%s", T("Telephoto limit: 150 mm (35 mm equivalent).", "망원 한계: 35mm 환산 150mm"));
    }

        if (changed) {
            update_settings(s);
            result = 0;
        }

    if (ImGui::CollapsingHeader(T("Controller bindings", "패드 조합"))) {
        // One mapping: the free camera uses the buttons alone, the game and fixed cameras Back + the same buttons.
        ImGui::TextWrapped("%s", T("Free camera: the buttons below. Game and fixed camera: hold Back, then the same buttons.",
                                   "자유 카메라: 아래 버튼. 게임·고정 카메라: Back을 누른 채 같은 버튼."));
        const char *labels[][2] = {
            {T("Take photo", "촬영"), "A"}, {T("Preview (hold, hides the window)", "미리보기(누르는 동안, 창 숨김)"), "RB"},
            {T("Freeze world", "월드 정지"), "X"}, {T("Camera: free <-> fixed", "카메라 전환: 자유 <-> 고정"), "Y"},
            {T("Release camera", "카메라 해제"), "B"}, {T("Reset camera", "카메라 리셋"), "R3"},
            {T("Next / previous saved camera", "다음 / 이전 저장 카메라"), T("LB + D-pad down / up", "LB + 십자키 아래 / 위")},
            {T("Save camera (selected slot)", "카메라 저장(선택한 칸)"), T("LB + left stick click", "LB + 왼쪽 스틱 클릭")},
            {T("Toggle HUD", "HUD 표시 전환"), "LB + Y"},
            {T("Hide my character / partner", "내 캐릭터 / 파트너 숨기기"), "LB + X / LB + B"},
            {T("Settings window", "설정 창"), "LB + R3"}, {T("Next tab (window open)", "다음 탭(창이 열렸을 때)"), "LB + RT"},
            {T("Fold / unfold window", "창 접기 / 펼치기"), "LB + LT"},
            {T("Move / Look (free camera)", "이동 / 시점(자유 카메라)"), T("Left / right stick", "왼쪽 / 오른쪽 스틱")},
            {T("Ascend / Descend (free camera)", "상승 / 하강(자유 카메라)"), T("D-pad up / down", "십자키 위 / 아래")},
            {T("Roll (free camera)", "회전(자유 카메라)"), T("D-pad left / right", "십자키 좌우")},
            {T("Zoom in / out (free camera)", "줌인 / 줌아웃(자유 카메라)"), "RT / LT"},
            {T("Fast movement (free camera)", "빠른 이동(자유 카메라)"), T("Left stick click", "왼쪽 스틱 클릭")},
        };
        if (ImGui::BeginTable("pad-bindings", 2)) {
            for (const auto &row : labels) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(row[0]);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(row[1]);
            }
            ImGui::EndTable();
        }
    }
    ImGui::SeparatorText(T("Save location", "저장 위치"));
    ImGui::TextWrapped("%s", captureDirectory.empty() ?
        T("Pictures folder unavailable. Set Directory in the INI.", "사진 폴더를 찾을 수 없습니다. INI의 Directory를 지정하세요.") :
        photo::path_utf8(captureDirectory).c_str());
    if (ImGui::Button(T("Save settings", "설정 저장"))) {
        const bool cameraSaved = save_settings(s);
        const bool captureSaved = save_capture_settings(captureSettings);
        const bool dofSaved = save_dof(dof);
        result = save_grade(grade) && cameraSaved && captureSaved && dofSaved ? 1 : -1;
    }
    if (result) {
        ImGui::SameLine();
        ImGui::TextUnformatted(result > 0 ? T("Saved", "저장됨") : T("Save failed", "저장 실패"));
    }
    if (ImGui::CollapsingHeader(T("Hotkeys###hotkeys", "단축키###hotkeys"))) {
        const char *names[] = {T("Free camera", "자유 카메라"), T("Freeze world", "월드 정지"),
            T("Toggle HUD", "HUD 표시 전환"), T("Fixed camera", "고정 카메라"),
            T("Forward", "앞"), T("Back", "뒤"), T("Left", "왼쪽"), T("Right", "오른쪽"),
            T("Up", "위"), T("Down", "아래"), T("Roll left", "왼쪽 회전"), T("Roll right", "오른쪽 회전"),
            T("Fast movement", "빠른 이동"), T("Widen FOV", "시야각 넓히기"),
            T("Narrow FOV", "시야각 좁히기"), T("Reset camera", "카메라 리셋"), T("Settings window", "설정 창"),
            T("Camera: free <-> fixed", "카메라 전환: 자유 <-> 고정"), T("Release camera", "카메라 해제"),
            T("Take photo", "촬영"), T("Next tab (window open)", "다음 탭(창이 열렸을 때)"),
            T("Previous tab (window open)", "이전 탭(창이 열렸을 때)"), T("Preview (hold, hides the window)", "미리보기(누르는 동안, 창 숨김)"),
            T("Fold / unfold window", "창 접기 / 펼치기"),
            T("Next saved camera", "다음 저장 카메라"), T("Previous saved camera", "이전 저장 카메라"),
            T("Hide my character", "내 캐릭터 숨기기"), T("Hide partner", "파트너 숨기기"),
            T("Save camera (selected slot)", "카메라 저장(선택한 칸)")};
        static_assert(std::size(names) == photo::keyCount);
        if (ImGui::BeginTable("keys", 2)) {
            for (size_t i = 0; i < std::min(hotkeyCount, std::size(names)); ++i) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(names[i]);
                ImGui::TableSetColumnIndex(1);
                show_key(hotkeys[i]);
            }
            ImGui::EndTable();
        }
    }
    if (ImGui::BeginCombo(T("Language###language", "언어###language"), T("English", "한국어"))) {
        bool chooseEnglish = ImGui::Selectable("English", !korean());
        bool chooseKorean = false;
        if (koFont) {
            if (!pushed) ImGui::PushFont(koFont);
            chooseKorean = ImGui::Selectable("한국어", korean());
            if (!pushed) ImGui::PopFont();
        }
        ImGui::EndCombo();
        if (chooseEnglish || chooseKorean) {
            useKorean = chooseKorean;
            result = save_language(useKorean) ? 1 : -1;
        }
    }
    if (!koFont && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("Install a Korean font in Windows to use Korean.",
                                 "한국어를 사용하려면 Windows에 한글 글꼴을 설치하세요."));

}


// One preset list like Wardrobe's: the built-in presets (read-only) then the user's, the current one shown with a
// mark once the sliders leave it; save (same name overwrites), rename and delete act on the user's presets.


// Saved cameras from the keys and pad (panel open or closed), as the panel buttons do them.
void run_shortcuts(unsigned actions) {
    if (!(actions & (CameraNext | CameraPrevious | CameraSave))) return;
    const State state = snapshot();
    if ((actions & (CameraNext | CameraPrevious)) && !hold_capture_pose() && state.cameraReason == photo::Unavailable::None) {
        read_camera_slots(); // the ini is the source; the panel may have saved since
        const int stage = current_stage(nullptr);
        bool usable[photo::cameraSlotCount];
        for (int i = 1; i <= photo::cameraSlotCount; ++i) usable[i - 1] = cameraSlots[i].present && cameraSlots[i].stage == stage;
        if (const int slot = photo::step_camera_slot(selectedCamera, usable, actions & CameraNext ? 1 : -1)) load_camera(slot);
        else notice("%s", T("No saved camera on this stage", "이 스테이지에 저장된 카메라가 없습니다"));
    }
    if ((actions & CameraSave) && !hold_capture_pose()) {
        read_camera_slots();
        bool present[photo::cameraSlotCount];
        for (int i = 1; i <= photo::cameraSlotCount; ++i) present[i - 1] = cameraSlots[i].present;
        if (state.camera) save_camera(photo::camera_save_slot(selectedCamera, present));
        else notice("%s", T("Turn on the free or fixed camera to save", "자유 또는 고정 카메라를 켜야 저장할 수 있습니다"));
    }
}

void draw_controls() {
    const PanelLayout previousLayout = layout;
    halfShutter = dofSliderActive = false;
    const State state = snapshot();
    static int result = 0;
    static ImVec2 fittedDisplay{};
    bool close = true;
    const bool pushed = korean();
    if (pushed) ImGui::PushFont(koFont);
    auto &io = ImGui::GetIO();
    const auto fitted = photo::fitted_panel(io.DisplaySize.x, io.DisplaySize.y, float(layout.width), layout.right);
    // Follow the game screen height (and any Reset to another resolution) until the user resizes.
    const bool refit = layout.fit && (fitRequested || fittedDisplay.x != io.DisplaySize.x || fittedDisplay.y != io.DisplaySize.y);
    if (refit) {
        ImGui::SetNextWindowPos(ImVec2(fitted.x, fitted.y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(fitted.w, fitted.h), ImGuiCond_Always);
        fittedDisplay = io.DisplaySize;
        fitRequested = false;
        applyLayout = false;
    } else if (applyLayout) {
        ImGui::SetNextWindowPos(ImVec2(float(layout.x), float(layout.y)), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(float(layout.width), float(layout.height)), ImGuiCond_FirstUseEver);
        applyLayout = false;
    }
    if (selectTab) ImGui::SetNextWindowCollapsed(layout.collapsed, ImGuiCond_FirstUseEver);
    static bool collapsedNow = layout.collapsed;
    if (collapseToggle.exchange(false)) ImGui::SetNextWindowCollapsed(!collapsedNow, ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(340, 250), ImVec2(4096, 4096));
    char title[96];
    snprintf(title, sizeof title, "%s %s###photo", T("RE Revelations Photo Mode", "RE 레벨레이션스 포토 모드"), versionText);
    const bool expanded = ImGui::Begin(title, &close);
    collapsedNow = ImGui::IsWindowCollapsed();
    auto tab = photo::PanelTab(layout.tab);
    if (expanded) {
        ImGui::BeginDisabled(captureHud.load() || hudDelay);
        if (ImGui::BeginTabBar("photo-tab-bar")) {
            const struct { photo::PanelTab tab; const char *label; } tabs[] = {
                {photo::PanelTab::Capture, T("Shoot###shoot-tab", "촬영###shoot-tab")},
                {photo::PanelTab::Settings, T("Settings###settings-tab", "설정###settings-tab")},
            };
            if (const int direction = switchTab.exchange(0)) {
                layout.tab = int(photo::step_panel_tab(photo::PanelTab(layout.tab), direction));
                selectTab = true;
            }
            for (const auto &item : tabs) {
                const auto flags = selectTab && item.tab == photo::PanelTab(layout.tab) ? ImGuiTabItemFlags_SetSelected
                                                                                      : ImGuiTabItemFlags_None;
                if (!ImGui::BeginTabItem(item.label, nullptr, flags)) continue;
                tab = item.tab;
                // The tab body scrolls; the shutter stays at the bottom of the photo tabs.
                const float footer = tab == photo::PanelTab::Settings ? 0 : ImGui::GetFrameHeightWithSpacing() * 3.6f;
                ImGui::BeginChild("tab-body", ImVec2(0, -footer));
                if (tab == photo::PanelTab::Settings) draw_settings_tab(state, result);
                else draw_capture_tab(state, result);
                ImGui::EndChild();
                if (tab != photo::PanelTab::Settings) {
                    ImGui::Separator();
                    draw_shutter(state);
                }
                ImGui::EndTabItem();
            }
            selectTab = false;
            ImGui::EndTabBar();
        }
        ImGui::EndDisabled();
    }
    const auto pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    AcquireSRWLockExclusive(&panelBoundsLock);
    panelBounds = {LONG(pos.x), LONG(pos.y), LONG(pos.x + size.x), LONG(pos.y + size.y)};
    ReleaseSRWLockExclusive(&panelBoundsLock);
    PanelLayout updated = layout;
    updated.x = int(pos.x);
    updated.y = int(pos.y);
    if (expanded) {
        updated.width = int(size.x);
        updated.height = int(size.y);
    }
    updated.collapsed = ImGui::IsWindowCollapsed();
    updated.tab = int(tab);
    const bool hover = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool editing = io.WantTextInput || ImGui::IsAnyItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    routeFlags.store((photo::tab_routes_camera(tab) ? shootingTab : 0u) | (hover ? cursorOver : 0u) | (editing ? editingUI : 0u));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !refit) {
        // A drag or resize that leaves the fitted strip turns fitting off until "Fit to screen height".
        if (layout.fit && expanded) {
            if (std::fabs(size.y - fitted.h) > 2 || std::fabs(pos.y - fitted.y) > 2) updated.fit = false;
            else if (std::fabs(size.x - fitted.w) > 2) fitRequested = true; // a new width docks again
            else if (std::fabs(pos.x - fitted.x) > 2) updated.fit = false;
        }
        if (!(updated == previousLayout)) {
            layout = updated;
            save_panel_layout(layout);
        }
    }
    ImGui::End();
    if (pushed) ImGui::PopFont();
    if (!close) set_open(false);
}

// Composition guides, horizon and photo frame, drawn on the game screen (never into photos: they are
// drawn in Present after the photo has been read at the engine's pre-Present).
// Small status in a screen corner while a photo feature is on (drawn in Present: never in photos).
void draw_status(const State &state) {
    const bool status = layout.status && photo_active(state), live = notice_live();
    if (!status && !live) return;
    char text[800];
    int n = 0;
    const auto add = [&](const char *line) { n += snprintf(text + n, sizeof text - n, "%s%s", n ? "\n" : "", line); };
    char line[160];
    if (!status) {
        add(noticeText);
        draw_status_text(text);
        return;
    }
    const char *view = state.view == photo::View::Free ? T("Free camera", "자유 카메라") :
                       state.view == photo::View::Fixed ? T("Fixed camera", "고정 카메라") : T("Game camera", "게임 카메라");
    const int used = snprintf(line, sizeof line, "%s%s | x%.1f", state.frozen ? T("Frozen | ", "정지 | ") : "", view, state.zoom);
    if (state.fov > 0 && used > 0 && used < int(sizeof line))
        snprintf(line + used, sizeof line - used, " | %.0f mm", fov_to_mm(state.fov));
    add(line);
    if (dof.enabled) {
        snprintf(line, sizeof line, T("Depth of field f/%.1f x%.0f | focus %.0f", "피사계 심도 f/%.1f x%.0f | 초점 %.0f"),
                 dof.fNumber, dof.boost, dof.focus);
        add(line);
    }
    const char *scales[] = {"1x", T("2x down", "2x 다운"), "2x", "3x"};
    const int quality = captureSettings.downsample ? 1 : captureSettings.grid == 1 ? 0 : int(captureSettings.grid);
    snprintf(line, sizeof line, "%s | %s", photo::aspect_tag(photo::Aspect(layout.aspect)), scales[std::clamp(quality, 0, 3)]);
    add(line);
    if (state.selfHidden || state.partnerHidden || state.hudHidden) {
        snprintf(line, sizeof line, "%s%s%s", state.selfHidden ? T("Me hidden  ", "내 캐릭터 숨김  ") : "",
                 state.partnerHidden ? T("Partner hidden  ", "파트너 숨김  ") : "", state.hudHidden ? T("HUD hidden", "HUD 숨김") : "");
        add(line);
    }
    if (selectedCamera) snprintf(line, sizeof line, T("Cam %d/5 · %s", "카메라 %d/5 · %s"), selectedCamera, cameraNames[selectedCamera]);
    else snprintf(line, sizeof line, "%s", T("Cam -", "카메라 -"));
    add(line);
    if (captureHud.load()) add(T("Taking photo...", "촬영 중..."));
    else if (!lastPhoto.empty() && GetTickCount() - lastPhotoTick < 4000) {
        snprintf(line, sizeof line, T("Saved %s", "저장 %s"),
                 photo::path_utf8(lastPhoto.substr(lastPhoto.find_last_of(L"\\/") + 1)).c_str());
        add(line);
    }
    if (live) add(noticeText);
    draw_status_text(text);
}

void draw_status_text(const char *text) {
    const auto &io = ImGui::GetIO();
    // Drawn outside the panel window, so the Korean font is chosen here (T() is English without it).
    ImFont *font = korean() ? koFont : ImGui::GetFont();
    const ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, text);
    const float pad = 6, margin = 12;
    const bool right = layout.statusCorner == 1 || layout.statusCorner == 3, top = layout.statusCorner >= 2;
    const ImVec2 origin(right ? io.DisplaySize.x - size.x - 2 * pad - margin : margin,
                        top ? margin : io.DisplaySize.y - size.y - 2 * pad - margin);
    const int alpha = std::clamp(layout.statusAlpha, 10, 100) * 255 / 100;
    auto *draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x + 2 * pad, origin.y + size.y + 2 * pad), IM_COL32(0, 0, 0, alpha * 3 / 5), 4);
    draw->AddText(font, font->FontSize, ImVec2(origin.x + pad, origin.y + pad), IM_COL32(235, 235, 235, alpha), text);
}

// The adjustments, output and lens settings are kept without the Save button: written to the INI once they have not
// changed for a second (each write rewrites the whole INI, so not on every slider step). DOF on/off is not kept.
bool same_capture(const photo::TileSettings &a, const photo::TileSettings &b) {
    return a.grid == b.grid && a.samples == b.samples && a.downsample == b.downsample && a.rawTiles == b.rawTiles &&
           a.diagnostics == b.diagnostics && a.lensMode == b.lensMode && a.lensHighQuality == b.lensHighQuality && a.regionX == b.regionX && a.regionY == b.regionY &&
           a.regionWidth == b.regionWidth && a.regionHeight == b.regionHeight;
}
bool same_dof(const photo::DofSettings &a, const photo::DofSettings &b) {
    // Lock-On moves the focus every frame: it is kept only with the other focus modes.
    const bool tracking = photo::FocusMode(a.focusMode) == photo::FocusMode::Track && a.focusMode == b.focusMode;
    return (tracking || a.focus == b.focus) && a.fNumber == b.fNumber && a.boost == b.boost && a.focusMode == b.focusMode &&
           a.trackPoint == b.trackPoint && a.method == b.method && a.bokeh == b.bokeh;
}
void autosave_settings() {
    static bool started;
    static auto savedGrade = photo::grade_to_ini(grade);
    static auto savedCapture = captureSettings;
    static auto savedDof = dof;
    static DWORD changedAt;
    if (!started) { // the values read at start are already in the INI
        started = true;
        return;
    }
    const auto currentGrade = photo::grade_to_ini(grade);
    const bool gradeChanged = currentGrade != savedGrade, captureChanged = !same_capture(captureSettings, savedCapture),
               dofChanged = !same_dof(dof, savedDof);
    if (!gradeChanged && !captureChanged && !dofChanged) {
        changedAt = 0;
        return;
    }
    // Debounce: wait until the values have stayed the same for a second.
    static auto lastGrade = currentGrade;
    static auto lastCapture = captureSettings;
    static auto lastDof = dof;
    const DWORD now = GetTickCount();
    if (!changedAt || currentGrade != lastGrade || !same_capture(captureSettings, lastCapture) || !same_dof(dof, lastDof)) {
        changedAt = now;
        lastGrade = currentGrade, lastCapture = captureSettings, lastDof = dof;
        return;
    }
    if (now - changedAt < 1000 || ImGui::IsAnyItemActive()) return;
    changedAt = 0;
    if (gradeChanged && save_grade(grade)) savedGrade = currentGrade;
    if (captureChanged && save_capture_settings(captureSettings)) savedCapture = captureSettings;
    if (dofChanged && save_dof(dof)) savedDof = dof;
}

void draw_overlays() {
    const bool half = half_preview();
    if (!half) draw_status(snapshot());
    if (captureHud.load()) return;
    const auto &io = ImGui::GetIO();
    auto *draw = ImGui::GetBackgroundDrawList();
    const ImU32 line = IM_COL32(255, 255, 255, 150), shade = IM_COL32(0, 0, 0, half ? 255 : 110);
    const auto frame = photo::frame_rect(unsigned(io.DisplaySize.x), unsigned(io.DisplaySize.y),
                                         photo::Aspect(layout.aspect), layout.frameOffset / 100.f);
    const float x0 = float(frame.x), y0 = float(frame.y), x1 = x0 + frame.w, y1 = y0 + frame.h;
    if (layout.aspect) {
        draw->AddRectFilled(ImVec2(0, 0), ImVec2(io.DisplaySize.x, y0), shade);
        draw->AddRectFilled(ImVec2(0, y1), io.DisplaySize, shade);
        draw->AddRectFilled(ImVec2(0, y0), ImVec2(x0, y1), shade);
        draw->AddRectFilled(ImVec2(x1, y0), ImVec2(io.DisplaySize.x, y1), shade);
        if (!half) draw->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(255, 255, 255, 220), 0, 0, 2);
    }
    if (half) return;
    if (layout.guide) {
        const auto f = photo::guide_fractions(photo::Guide(layout.guide));
        for (const float t : f) {
            draw->AddLine(ImVec2(x0 + t * frame.w, y0), ImVec2(x0 + t * frame.w, y1), line);
            draw->AddLine(ImVec2(x0, y0 + t * frame.h), ImVec2(x1, y0 + t * frame.h), line);
        }
    }
    if (layout.horizon) {
        const State state = snapshot();
        const float roll = photo::pose_roll_degrees(state.pose) / 57.2957795f;
        const bool level = photo::horizon_level(roll * 57.2957795f);
        const ImVec2 centre((x0 + x1) * .5f, (y0 + y1) * .5f);
        const float half = frame.w * .3f;
        const ImVec2 d(std::cos(roll) * half, -std::sin(roll) * half);
        const ImU32 colour = level ? IM_COL32(90, 230, 110, 230) : IM_COL32(255, 200, 70, 220);
        draw->AddLine(ImVec2(centre.x - d.x, centre.y - d.y), ImVec2(centre.x + d.x, centre.y + d.y), colour, level ? 3.f : 2.f);
        char text[32];
        snprintf(text, sizeof text, "%+.1f°", roll * 57.2957795f);
        draw->AddText(ImVec2(centre.x + d.x + 8, centre.y + d.y - 8), colour, text);
    }
}

bool overlays_wanted() {
    return layout.guide || layout.horizon || layout.aspect || layout.status;
}

void draw_capture_screen(IDirect3DDevice9 *device) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    auto *draw = ImGui::GetForegroundDrawList();
    if (capturePreview) {
        // The back-buffer texture can carry zero alpha even though it looked opaque on screen.
        draw->AddCallback([](const ImDrawList *, const ImDrawCmd *command) {
            auto *dx = static_cast<IDirect3DDevice9 *>(command->UserCallbackData);
            dx->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        }, device);
        draw->AddImage(reinterpret_cast<ImTextureID>(capturePreview), ImVec2(0, 0), size);
        draw->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }
    draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, capturePreview ? 166 : 255));
    const bool developing = encoding || (currentShot == Shot::Png && !firstFrame.pixels.empty());
    const char *label = developing ? T("Developing...", "현상 중") : T("Taking photo...", "촬영 중");
    ImFont *font = korean() ? koFont : ImGui::GetFont();
    const float fontSize = font->FontSize * 1.5f;
    const float progress = capture_progress();
    char status[64];
    if (progress >= 0) snprintf(status, sizeof status, "%s  %.0f%%", label, 100 * progress);
    else snprintf(status, sizeof status, "%s", label);
    const ImVec2 text = font->CalcTextSizeA(fontSize, FLT_MAX, 0, status);
    const float cx = size.x * .5f, cy = size.y * .5f;
    const float width = std::min(size.x * .65f, fontSize * 14), height = std::max(3.f, fontSize * .24f);
    const ImVec2 bar{cx - width * .5f, cy + fontSize * .55f};
    const float end = bar.y + height;
    draw->AddText(font, fontSize, ImVec2(cx - text.x * .5f, cy - text.y), IM_COL32_WHITE, status);
    draw->AddRectFilled(bar, ImVec2(bar.x + width, end), IM_COL32(48, 48, 48, 255), height * .5f);
    if (progress > 0)
        draw->AddRectFilled(bar, ImVec2(bar.x + width * progress, end), IM_COL32_WHITE, height * .5f);
    else if (progress < 0) {
        const float phase = float(std::fmod(ImGui::GetTime() * 1.6, 2.0));
        const float start = width * .72f * (1.f - std::abs(1.f - phase));
        draw->AddRectFilled(ImVec2(bar.x + start, bar.y), ImVec2(bar.x + start + width * .28f, end),
                            IM_COL32_WHITE, height * .5f);
    }
}

// A hidden panel frame: nothing of the panel is held, hovered or in the way of the camera.
void hide_controls() {
    halfShutter = dofSliderActive = false;
    routeFlags.store(routeFlags.load() & shootingTab);
    AcquireSRWLockExclusive(&panelBoundsLock);
    panelBounds = {};
    ReleaseSRWLockExclusive(&panelBoundsLock);
}

void render(IDirect3DDevice9 *device, bool panelOpen) {
    alignas(16) unsigned char fpu[512];
    asm volatile("fxsave %0\n\tfninit" : "=m"(fpu));
    {
    PERF_SCOPE(perf::parts.panelDraw); // ImGui frame and its draw (inside the FPU save)
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    const bool shooting = capture_screen_active();
    // The preview key or pad hides the panel while held; the held Preview button cannot (hiding it would end the hold).
    const bool hidden = panelOpen && heldPreview.load();
    ImGui::GetIO().MouseDrawCursor = panelOpen && !shooting && !hidden;
    ImGui::NewFrame();
    if (shooting) draw_capture_screen(device);
    else {
        if (hidden) hide_controls();
        else if (panelOpen) {
            static bool firstOpenLogged; // one line: what the first open still costs after prepare_first_open
            LARGE_INTEGER t0, t1, hz;
            if (!firstOpenLogged) QueryPerformanceCounter(&t0);
            draw_controls();
            if (!firstOpenLogged) {
                firstOpenLogged = true;
                QueryPerformanceCounter(&t1);
                QueryPerformanceFrequency(&hz);
                char line[96];
                snprintf(line, sizeof line, "First panel frame: controls built in %.1f ms",
                         1000.0 * double(t1.QuadPart - t0.QuadPart) / double(hz.QuadPart));
                log_line(line);
            }
        }
        autosave_settings();
        draw_overlays();
    }
    ImGui::Render();

    IDirect3DSurface9 *back = nullptr, *target = nullptr, *depth = nullptr;
    if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
        auto *data = ImGui::GetDrawData();
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(back->GetDesc(&desc)) && data->DisplaySize.x > 0 && data->DisplaySize.y > 0) {
            const ImVec2 scale(desc.Width / data->DisplaySize.x, desc.Height / data->DisplaySize.y);
            for (ImDrawList *list : data->CmdLists) {
                for (auto &vert : list->VtxBuffer) {
                    vert.pos.x *= scale.x;
                    vert.pos.y *= scale.y;
                }
            }
            data->ScaleClipRects(scale);
            data->DisplaySize = ImVec2(float(desc.Width), float(desc.Height));
        }
        if (SUCCEEDED(device->GetRenderTarget(0, &target))) {
            device->GetDepthStencilSurface(&depth);
            device->SetRenderTarget(0, back);
            device->SetDepthStencilSurface(nullptr);
            if (SUCCEEDED(device->BeginScene())) {
                ImGui_ImplDX9_RenderDrawData(data);
                device->EndScene();
            }
            device->SetRenderTarget(0, target);
            device->SetDepthStencilSurface(depth);
            target->Release();
            if (depth) depth->Release();
        }
        back->Release();
    }
    }
    asm volatile("fxrstor %0" : : "m"(fpu));
}
}
