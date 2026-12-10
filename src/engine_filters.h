#pragma once
#include <windows.h>
#include "lens.h"
#include "filter_rules.h"

// Post filters of RE Revelations (engine.cpp): units deriving uToneMapControl (DTI 0x11e140c: +0xdc mBtSensitivity,
// +0xe0 mDkSensitivity), uBloomFilter (0x11e150c: +0x60 mBloomColor, +0x70 mBloomDispersion, +0x74 mBloomThrethold)
// and uDOFFilter (0x11e156c: +0x40 mBlurCount, +0x60 mBlurSize, +0x6c mAperture, +0x80 mFarBlurLimit, +0x84 mNearBlurLimit, +0x88 mNear, +0x8c mFar, +0x90 mFocal),
// offsets from their property tables (0xaedbd0, 0xaebdf0, 0xacfda0). The render thread sets the wanted values;
// the game thread writes them during the camera tick, where the unit list is current.
namespace filters {
void set_capture_lock(bool holdExposure, bool bloomOff);
// The user's bloom (every frame from the render thread); off restores the engine's own values.
void set_bloom_user(const photo::BloomUser &user);

struct NativeDof {
    bool ready;              // a uDOFFilter is in the unit list (Photo Mode can switch it on)
    unsigned calls;          // drawn uDOFFilter units in the last scan
    int filterQuality;       // not used by RE Revelations (always 1)
};
NativeDof native_dof();
// Writes the photo focus into every drawn uDOFFilter; false restores the values it found.
void set_dof_override(bool enabled, const photo::DofSettings &dof, float p00); // p00: the photo camera projection (unused here)
void report_native_dof(const char *reason);
}
