#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include "camera.h"

// Composition aids, the photo frame (aspect ratio) and the F5 panel layout rules.
namespace photo {
enum class Guide { Off, Thirds, Golden, Cross };
enum class Aspect { Full, Portrait2x3, Portrait3x4, Landscape3x2, Landscape4x3, Wide16x9, Square };
constexpr unsigned aspectCount = 7;
inline bool portrait_aspect(Aspect aspect) {
    return aspect == Aspect::Portrait2x3 || aspect == Aspect::Portrait3x4;
}

inline float aspect_ratio(Aspect aspect) {
    switch (aspect) {
        case Aspect::Portrait2x3: return 2.f / 3;
        case Aspect::Portrait3x4: return 3.f / 4;
        case Aspect::Landscape3x2: return 3.f / 2;
        case Aspect::Landscape4x3: return 4.f / 3;
        case Aspect::Wide16x9: return 16.f / 9;
        case Aspect::Square: return 1;
        case Aspect::Full: break;
    }
    return 0;
}

inline const char *aspect_tag(Aspect aspect) {
    switch (aspect) {
        case Aspect::Portrait2x3: return "2x3";
        case Aspect::Portrait3x4: return "3x4";
        case Aspect::Landscape3x2: return "3x2";
        case Aspect::Landscape4x3: return "4x3";
        case Aspect::Wide16x9: return "16x9";
        case Aspect::Square: return "1x1";
        case Aspect::Full: break;
    }
    return "full";
}

struct FrameRect { int x, y, w, h; };

// Largest frame of the aspect inside a width x height screen, with even sides (2x downsample).
// offset in [-1, 1] slides it along the free axis; 0 centres it.
inline FrameRect frame_rect(unsigned width, unsigned height, Aspect aspect, float offset) {
    const float ratio = aspect_ratio(aspect);
    if (ratio <= 0 || !width || !height) return {0, 0, int(width), int(height)};
    int w = int(width), h = int(height);
    if (float(width) / height > ratio) w = int(std::lround(height * ratio));
    else h = int(std::lround(width / ratio));
    w = std::max(2, w & ~1);
    h = std::max(2, h & ~1);
    const float t = (std::clamp(offset, -1.f, 1.f) + 1) * .5f;
    return {int(std::lround((int(width) - w) * t)), int(std::lround((int(height) - h) * t)), w, h};
}

// Line positions as fractions of the frame (two per axis).
inline std::array<float, 2> guide_fractions(Guide guide) {
    switch (guide) {
        case Guide::Thirds: return {1.f / 3, 2.f / 3};
        case Guide::Golden: return {.381966f, .618034f};
        case Guide::Cross: return {.5f, .5f};
        case Guide::Off: break;
    }
    return {0, 0};
}

// Camera roll in degrees with the free camera's convention (camera.h seed()).
inline float pose_roll_degrees(const Pose &pose) {
    const Vec dir = pose.target - pose.eye;
    const float yaw = std::atan2(dir.x, dir.z), pitch = std::atan2(dir.y, std::hypot(dir.x, dir.z));
    const Vec forward{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const Vec right{-std::cos(yaw), 0, std::sin(yaw)};
    return std::atan2(pose.up.dot(right), pose.up.dot(right.cross(forward))) * 57.2957795f;
}
inline bool horizon_level(float rollDegrees) { return std::fabs(rollDegrees) < .5f; }

// The F5 panel as a vertical strip on the right or left edge, as tall as the game screen.
struct PanelRect { float x, y, w, h; };
inline PanelRect fitted_panel(float displayWidth, float displayHeight, float width, bool rightEdge, float margin = 12) {
    const float w = std::clamp(width, 340.f, std::max(340.f, displayWidth - 2 * margin));
    const float h = std::max(250.f, displayHeight - 2 * margin);
    return {rightEdge ? std::max(0.f, displayWidth - w - margin) : margin, margin, w, h};
}

// RE Revelations has no Lighting tab (the RE5 value 2 is kept so saved layouts read the same).
enum class PanelTab { Capture, Settings, Lighting };

constexpr PanelTab step_panel_tab(PanelTab tab, int direction) {
    (void)direction; // two tabs: either direction is the other one
    return tab == PanelTab::Capture ? PanelTab::Settings : PanelTab::Capture;
}
// Every photo tab keeps "camera control with the window open"; only Settings takes the input.
inline bool tab_routes_camera(PanelTab tab) { return tab != PanelTab::Settings; }

// Saved cameras only load on the stage they were saved on (positions are stage coordinates).
inline bool same_stage(int saved, int current) { return saved >= 0 && current >= 0 && saved == current; }

// Collapsible sections of the Shoot tab, open by default: scene, composition, camera, lens, colour, output.
constexpr int defaultSections = 1 << 0 | 1 << 1 | 1 << 2 | 1 << 4 | 1 << 5 | 1 << 8;
}
