#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace barista
{
struct GamePadMotion
{
    uint16_t sequence = 0;
    // SDL gamepad sensor coordinates. At rest, face up, acceleration is +1 g on Y.
    std::array<float, 3> accelerationG{};
    std::array<float, 3> angularVelocityDegreesPerSecond{};
};

// Some UIC reports retain the firmware byte when the low counter rolls over.
// A fresh input window (500 ms at 180 Hz) contains fewer than 128 samples.
constexpr bool IsNewerMotionSequence(uint16_t current, uint16_t previous)
{
    if ((current >> 8) == (previous >> 8))
    {
        const auto delta = static_cast<uint8_t>(current - previous);
        return delta != 0 && delta < 0x80;
    }
    return static_cast<uint16_t>(current - previous) < 0x8000;
}

namespace motion_detail
{
constexpr int32_t Signed16(const uint8_t* bytes)
{
    const int32_t value = bytes[0] | (int32_t(bytes[1]) << 8);
    return (value ^ 0x8000) - 0x8000;
}

constexpr int32_t Signed24(const uint8_t* bytes)
{
    const int32_t value = bytes[0] | (int32_t(bytes[1]) << 8) | (int32_t(bytes[2]) << 16);
    return (value ^ 0x800000) - 0x800000;
}
}

// Nominal conversion for a raw DRC report lacking per-device UIC calibration.
// Axis order and scale follow Vanilla's SDL-to-DRC input encoder in reverse.
constexpr GamePadMotion DecodeGamePadMotion(std::span<const uint8_t, 128> report)
{
    using namespace motion_detail;
    constexpr float countsPerG = 800.0f * 9.80665f;
    constexpr float degreesPerSecondPerCount = 1200.0f / 154000.0f;
    return {
        static_cast<uint16_t>((uint16_t(report[0]) << 8) | report[1]),
        {-Signed16(&report[17]) / countsPerG, -Signed16(&report[19]) / countsPerG,
          Signed16(&report[15]) / countsPerG},
        {Signed24(&report[24]) * degreesPerSecondPerCount, Signed24(&report[27]) * degreesPerSecondPerCount,
         Signed24(&report[21]) * degreesPerSecondPerCount}
    };
}
}
