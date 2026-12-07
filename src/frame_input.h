#pragma once
// Input polling that costs a system call: read each key once per frame and look for a missing pad only now and then.
// Pure logic shared with the host tests.
#include <array>
#include <bitset>
#include <cstdint>

namespace photo {

// One reader's key states for the current frame. GetAsyncKeyState is a call into win32k; the camera and panel asked for
// about 80 keys a frame (Shift once per binding). Each key is read the first time it is asked for after next_frame().
// Not shared between threads: each caller keeps its own.
class KeySnapshot {
public:
    void next_frame() {
        if (!++frame_) { // wrapped: no stamp may match the new frame by accident
            stamps_.fill(0);
            frame_ = 1;
        }
    }
    template <class Read> bool down(int key, Read read) {
        const unsigned vk = unsigned(key) & 0xff;
        if (stamps_[vk] != frame_) {
            stamps_[vk] = frame_;
            down_[vk] = read(int(vk));
        }
        return down_[vk];
    }

private:
    std::array<std::uint32_t, 256> stamps_{};
    std::bitset<256> down_;
    std::uint32_t frame_ = 1;
};

// XInputGetState on an empty port is slow on Windows (it looks for the device each time). A connected pad is read every
// frame; a missing one is looked for every `interval` ms, so a pad plugged in later is found within that time.
class PadPoll {
public:
    explicit PadPoll(std::uint32_t interval = 2000) : interval_(interval) {}
    bool due(bool connected, std::uint32_t now) {
        if (connected || !polled_ || now - last_ >= interval_) {
            polled_ = true;
            last_ = now;
            return true;
        }
        return false;
    }

private:
    std::uint32_t interval_, last_ = 0;
    bool polled_ = false;
};

} // namespace photo
