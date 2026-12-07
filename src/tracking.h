#pragma once
#include <cmath>
#include "camera.h"
#include "lens.h"

// Focus modes and Lock-On tracking: the focus follows a character's head or body, read from the
// unit's joint table (id map +0x31c, 0x90-byte entries at +0x318, world position at +0x80).
namespace photo {
enum class FocusMode { Manual, AutoOnce, Track };
enum class TrackPoint { SelfEyes, SelfBody, PartnerEyes, PartnerBody };

// Joints as heights above the unit origin and distances from its vertical axis (engine units).
// Head: the highest joint near the axis. Body: the near-axis joint closest to 62% of that height.
inline int pick_track_joint(const float *up, const float *axis, int count, bool head, float maxAxis = 40) {
    int top = -1;
    for (int i = 0; i < count; ++i)
        if (axis[i] <= maxAxis && (top < 0 || up[i] > up[top])) top = i;
    if (top < 0 || head) return top;
    const float chest = up[top] * .62f;
    int best = -1;
    for (int i = 0; i < count; ++i)
        if (axis[i] <= maxAxis && (best < 0 || std::fabs(up[i] - chest) < std::fabs(up[best] - chest))) best = i;
    return best;
}

// Distance along the view axis from the camera to a world point (the focus distance a lens needs).
inline float view_depth(const Pose &pose, const Vec &point) {
    Vec forward = pose.target - pose.eye;
    const float length = std::sqrt(forward.dot(forward));
    if (!(length > 0)) return 0;
    return (point - pose.eye).dot(forward * (1 / length));
}

// Only meaningful changes move the focus (a frozen scene must not restart the blur preview).
inline bool focus_changed(float current, float next) { return std::fabs(next - current) > std::max(.5f, current * .005f); }

struct BlurPreset { float fNumber, boost; };
constexpr BlurPreset blurPresets[5] = {{8, 1}, {4, 2}, {2.8f, 4}, {1.8f, 6}, {1.2f, 10}};
}
