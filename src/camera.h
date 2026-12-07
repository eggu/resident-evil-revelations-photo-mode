#pragma once
#include <algorithm>
#include <cmath>

namespace photo {
constexpr float rad = 0.01745329252f;

struct Vec {
    float x, y, z;
    Vec operator+(Vec v) const { return {x + v.x, y + v.y, z + v.z}; }
    Vec operator-(Vec v) const { return {x - v.x, y - v.y, z - v.z}; }
    Vec operator*(float s) const { return {x * s, y * s, z * s}; }
    float dot(Vec v) const { return x * v.x + y * v.y + z * v.z; }
    Vec cross(Vec v) const {
        return {y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x};
    }
};

struct Pose {
    Vec eye, up, target;
    float fov;
};

struct Settings {
    float speed = 350, fast = 3, sensitivity = 0.15f, rollRate = 65, fovRate = 40;
    float minFov = 15, maxFov = 110, initialFov = 0;
    float zoomStep = 0.16f, zoomSmoothing = 0.12f, padDeadzone = 0.2f, padSensitivity = 140;
    bool invertPadY = false;
};

struct Input {
    float forward, right, up, roll, zoom;
    int mouseX, mouseY;
    bool fast;
    float wheel = 0, padX = 0, padY = 0, padZoom = 0;
};

inline float zoom_ratio(float reference, float current) {
    return std::tan(reference * rad * 0.5f) / std::tan(current * rad * 0.5f);
}

inline float stick_axis(short value, float deadzone) {
    const float normalized = value < 0 ? value / 32768.0f : value / 32767.0f;
    const float magnitude = std::max(0.0f, (std::fabs(normalized) - deadzone) / (1 - deadzone));
    return std::copysign(magnitude, normalized);
}

struct Camera {
    Vec eye;
    float yaw, pitch, roll, fov, distance;
    float referenceFov, targetFov;

    void set_fov(float value) { fov = targetFov = value; }

    Vec forward() const {
        float c = std::cos(pitch);
        return {std::sin(yaw) * c, std::sin(pitch), std::cos(yaw) * c};
    }
    Vec right() const { return {-std::cos(yaw), 0, std::sin(yaw)}; }

    bool seed(const Pose &pose, const Settings &cfg) {
        Vec dir = pose.target - pose.eye;
        float length = std::sqrt(dir.dot(dir));
        float horizontal = std::hypot(dir.x, dir.z);
        float upLength = pose.up.dot(pose.up);
        if (!(length > 0.01f) || !std::isfinite(length) ||
            !(upLength > 0.01f) || !std::isfinite(upLength) ||
            !(pose.fov > 0 && pose.fov < 180)) return false;
        eye = pose.eye;
        distance = length;
        yaw = std::atan2(dir.x, dir.z);
        pitch = std::clamp(std::atan2(dir.y, horizontal), -89 * rad, 89 * rad);
        roll = std::atan2(pose.up.dot(right()), pose.up.dot(right().cross(forward())));
        referenceFov = std::clamp(pose.fov, cfg.minFov, cfg.maxFov);
        set_fov(std::clamp(cfg.initialFov > 0 ? cfg.initialFov : pose.fov, cfg.minFov, cfg.maxFov));
        return true;
    }
    bool reset(const Pose &current, const Pose *beforeFreeze, Settings settings) {
        settings.initialFov = 0;
        return seed(beforeFreeze ? *beforeFreeze : current, settings);
    }

    void step(const Input &input, float seconds, const Settings &cfg) {
        float dt = std::clamp(seconds, 0.0f, 0.1f);
        targetFov = std::clamp(targetFov + input.zoom * cfg.fovRate * dt, cfg.minFov, cfg.maxFov);
        if (input.wheel || input.padZoom) {
            const float change = std::clamp((input.wheel + input.padZoom * dt * 8) * cfg.zoomStep, -4.0f, 4.0f);
            targetFov = std::clamp(2 * std::atan(std::tan(targetFov * rad * 0.5f) * std::exp(-change)) / rad,
                                   cfg.minFov, cfg.maxFov);
        }
        fov += (targetFov - fov) * -std::expm1(-dt / cfg.zoomSmoothing);
        const float sensitivityScale = std::clamp(1 / zoom_ratio(referenceFov, fov), 0.1f, 3.0f);
        yaw = std::remainder(yaw - (input.mouseX * cfg.sensitivity + input.padX * cfg.padSensitivity * dt) *
                             sensitivityScale * rad, 360 * rad);
        const float vertical = input.padY * (cfg.invertPadY ? -1 : 1);
        pitch = std::clamp(pitch + (vertical * cfg.padSensitivity * dt - input.mouseY * cfg.sensitivity) *
                           sensitivityScale * rad, -89 * rad, 89 * rad);
        roll = std::remainder(roll + input.roll * cfg.rollRate * rad * dt, 360 * rad);

        Vec move = forward() * float(input.forward) + right() * float(input.right) + Vec{0, float(input.up), 0};
        float magnitude = std::max(1.0f, std::sqrt(move.dot(move)));
        float speed = cfg.speed * (input.fast ? cfg.fast : 1);
        eye = eye + move * (speed * dt / magnitude);
    }

    Pose pose() const {
        Vec direction = forward();
        Vec up = right().cross(direction) * std::cos(roll) + right() * std::sin(roll);
        return {eye, up, eye + direction * distance, fov};
    }
};
}
