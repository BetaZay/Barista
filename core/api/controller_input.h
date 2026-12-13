#pragma once

#include <barista/barista.h>
#include <barista/engine/api/gamepad_motion.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace barista::api
{
// SubmitDesktopInput on D-Bus accepts a raw GamePad report, optionally
// followed by six calibrated little-endian floats (g, then degrees/second).
inline constexpr size_t MotionInputBytes = 128 + 6 * sizeof(uint32_t);

inline std::array<uint8_t, MotionInputBytes> EncodeControllerInput(const barista_input& input)
{
    std::array<uint8_t, MotionInputBytes> bytes;
    std::copy_n(input.raw, 128, bytes.begin());
    auto put = [&](size_t offset, float value) {
        const auto bits = std::bit_cast<uint32_t>(value);
        for (size_t i = 0; i < 4; ++i)
            bytes[offset + i] = static_cast<uint8_t>(bits >> (8 * i));
    };
    for (size_t axis = 0; axis < 3; ++axis)
    {
        put(128 + axis * 4, input.acceleration_g[axis]);
        put(140 + axis * 4, input.gyro_dps[axis]);
    }
    return bytes;
}

inline bool DecodeControllerInput(std::span<const uint8_t> bytes, GamePadMotion& motion)
{
    if (bytes.size() != 128 && bytes.size() != MotionInputBytes) return false;
    motion = DecodeGamePadMotion(bytes.first<128>());
    if (bytes.size() == 128) return true;

    auto get = [&](size_t offset) {
        uint32_t bits = 0;
        for (size_t i = 0; i < 4; ++i)
            bits |= uint32_t(bytes[offset + i]) << (8 * i);
        return std::bit_cast<float>(bits);
    };
    auto calibrated = motion;
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const float accel = get(128 + axis * 4);
        const float gyro = get(140 + axis * 4);
        if (!std::isfinite(accel) || std::abs(accel) > 16.0f ||
            !std::isfinite(gyro) || std::abs(gyro) > 100000.0f)
            return true; // Fall back to the entire raw sample.
        calibrated.accelerationG[axis] = accel;
        calibrated.angularVelocityDegreesPerSecond[axis] = gyro;
    }
    motion = calibrated;
    return true;
}
}
