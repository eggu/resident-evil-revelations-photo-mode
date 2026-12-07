// The settings window (Dear ImGui). Values in `settings` change in place; the caller applies the actions.
#include "ui.h"
#include <cstdio>
#include "imgui.h"
#include "panel.h"
#include "settings.h"
#include "shoot.h"
using panel::tr;

extern const char *const kVersion;

namespace {
const char *on_off(bool on) { return on ? tr("on", "켜짐") : tr("off", "꺼짐"); }

void status_section(const UiState &s) {
    const game::Status &g = s.game;
    ImGui::TextDisabled("%s", kVersion);
    if (!g.tickHook || !g.cameraHooks || !g.hudHook)
        ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "%s", tr("Some game sites differ; those features are off (see the log)",
                                                          "일부 게임 위치가 달라 해당 기능이 꺼져 있음(로그 참고)"));
    if (!g.gameplay) ImGui::TextDisabled("%s", tr("Not in gameplay", "게임 플레이 중이 아님"));
    else ImGui::TextDisabled("%s: %s", tr("Camera", "카메라"), g.cameraClass);
    if (g.online) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "%s", tr("Online: no world freeze", "온라인: 월드 정지 불가"));
    if (g.decodeFailed)
        ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "%s", tr("This camera could not be taken over", "이 카메라는 자유 카메라로 전환할 수 없음"));
}

void controls_section(const UiState &s, UiActions &a) {
    const Keys &k = settings.keys;
    char label[96];
    snprintf(label, sizeof label, "%s (%s): %s###freeze", tr("World freeze", "월드 정지"), key_name(k.freeze), on_off(s.game.frozen));
    if (ImGui::Button(label, ImVec2(-1, 0))) a.toggleFreeze = true;
    snprintf(label, sizeof label, "%s (%s): %s###camera", tr("Free camera", "자유 카메라"), key_name(k.camera), on_off(s.game.freeCamera));
    if (ImGui::Button(label, ImVec2(-1, 0))) a.toggleCamera = true;
    snprintf(label, sizeof label, "%s (%s): %s###hud", tr("Hide HUD", "HUD 숨기기"), key_name(k.hud), on_off(game::hud_hidden()));
    if (ImGui::Button(label, ImVec2(-1, 0))) a.toggleHud = true;
    if (s.game.freeCamera) {
        float fov = s.fov;
        if (ImGui::SliderFloat(tr("FOV", "시야각"), &fov, settings.camera.minFov, settings.camera.maxFov, "%.0f°")) a.fov = fov;
        ImGui::SliderFloat(tr("Speed", "이동 속도"), &settings.camera.speed, 50, 2000, "%.0f");
        if (ImGui::Button(tr("Back to the game view", "게임 시점으로 되돌리기"))) a.resetCamera = true;
        ImGui::TextDisabled("%s", tr("W/A/S/D move, Z/X up/down, Q/E roll, mouse look (right button with the window open), wheel zoom, Shift fast",
                                     "W/A/S/D 이동, Z/X 상승·하강, Q/E 기울이기, 마우스 시점(창이 열려 있으면 오른쪽 버튼), 휠 줌, Shift 빠르게"));
    }
}

void photo_section(const UiState &s, UiActions &a) {
    ImGui::SeparatorText(tr("Photo", "사진"));
    const char *sizes[] = {tr("Screen", "화면 크기"), "2x", "3x"};
    int grid = int(settings.grid) - 1;
    if (ImGui::Combo(tr("Resolution", "해상도"), &grid, sizes, 3)) settings.grid = unsigned(grid + 1);
    ImGui::Checkbox(tr("Depth of field", "피사계 심도"), &settings.dof.enabled);
    if (settings.dof.enabled) {
        ImGui::SliderFloat(tr("Focus distance", "초점 거리"), &settings.dof.focus, photo::minFocus, 5000, "%.0f", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat(tr("Aperture (f)", "조리개(f)"), &settings.dof.fNumber, photo::minFNumber, photo::maxFNumber, "%.1f", ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat(tr("Blur strength", "흐림 배율"), &settings.dof.boost, 0, photo::maxBoost, "%.1f");
    }
    ImGui::Checkbox(tr("Hide the HUD in photos", "사진에서 HUD 숨기기"), &settings.hideHudInPhotos);
    shoot::Request planned;
    planned.grid = settings.grid, planned.dof = settings.dof.enabled;
    if (shoot::needs_free_camera(planned) && !(s.game.frozen && s.game.freeCamera))
        ImGui::TextColored(ImVec4(1, .8f, .3f, 1), "%s", tr("Needs world freeze and the free camera", "월드 정지와 자유 카메라가 필요함"));
    char label[64];
    if (shoot::busy()) {
        ImGui::ProgressBar(shoot::progress(), ImVec2(-1, 0));
        if (ImGui::Button(tr("Cancel (Esc)", "취소(Esc)"), ImVec2(-1, 0))) a.cancel = true;
    } else {
        snprintf(label, sizeof label, "%s (%s)", tr("Take photo", "촬영"), key_name(settings.keys.shutter));
        if (ImGui::Button(label, ImVec2(-1, 0))) a.shoot = true;
    }
    if (ImGui::Button(tr("Open the photo folder", "사진 폴더 열기"))) a.openFolder = true;
    const std::string message = shoot::message();
    if (!message.empty()) ImGui::TextWrapped("%s", message.c_str());
}

void grade_section(UiActions &a) {
    ImGui::SeparatorText(tr("Colour", "색 보정"));
    photo::Grade &g = settings.grade;
    ImGui::Checkbox(tr("Enabled", "사용"), &g.enabled);
    ImGui::TextDisabled("%s", tr("Shown while a photo feature is on (freeze, free camera or hidden HUD)",
                                 "월드 정지·자유 카메라·HUD 숨기기 중 하나가 켜져 있을 때 보임"));
    const char *filters[] = {tr("None", "없음"), tr("Mono", "흑백"), tr("Sepia", "세피아"), tr("Cinematic", "시네마틱"),
                             tr("Warm", "따뜻하게"), tr("Cool", "차갑게"), tr("Faded", "바랜 느낌")};
    ImGui::Combo(tr("Filter", "필터"), &g.filter, filters, int(photo::colorFilterCount));
    ImGui::SliderFloat(tr("Exposure", "노출"), &g.ev, -3, 3, "%.2f EV");
    ImGui::SliderFloat(tr("Contrast", "대비"), &g.contrast, .5f, 1.5f, "%.2f");
    ImGui::SliderFloat(tr("Saturation", "채도"), &g.saturation, 0, 2, "%.2f");
    ImGui::SliderFloat(tr("Temperature", "색온도"), &g.temperature, -1, 1, "%.2f");
    ImGui::SliderFloat(tr("Tint", "색조"), &g.tint, -1, 1, "%.2f");
    ImGui::SliderFloat(tr("Vignette", "비네팅"), &g.vignette, 0, 1, "%.2f");
    ImGui::SliderFloat(tr("Grain", "그레인"), &g.grain, 0, 1, "%.2f");
    if (ImGui::Button(tr("Reset colour", "색 보정 초기화"))) {
        const bool enabled = g.enabled;
        g = photo::Grade{};
        g.enabled = enabled;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Save settings", "설정 저장"))) a.save = true;
}
}

bool draw_panel(const UiState &state, UiActions &actions) {
    bool open = true;
    ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_FirstUseEver);
    char title[64];
    snprintf(title, sizeof title, "%s (%s)###photo", tr("Photo Mode", "포토 모드"), key_name(settings.keys.panel));
    if (ImGui::Begin(title, &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        status_section(state);
        controls_section(state, actions);
        photo_section(state, actions);
        grade_section(actions);
    }
    ImGui::End();
    return open;
}
