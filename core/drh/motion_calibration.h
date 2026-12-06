#pragma once

#include "api/gamepad_motion.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace barista::drh
{
// Coefficients in the UIC's native sensor order. A zero factor selects the
// nominal conversion for that axis when the corresponding EEPROM data is absent.
struct MotionCalibration
{
    std::array<int32_t, 3> accelCountsPerG{};
    std::array<int32_t, 3> gyroOffset{};
    std::array<float, 3> gyroDegreesPerSecondPerCount{};
};

namespace calibration_detail
{
inline bool HasValidCrc(std::span<const uint8_t> record)
{
    uint16_t crc = 0xffff;
    for (const uint8_t byte : record.first(record.size() - 2))
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    return record[record.size() - 2] == (crc & 0xff) && record.back() == (crc >> 8);
}
}

// Service 5, method 6 returns a firmware version followed by this 768-byte
// EEPROM. Records are independently CRC-protected. See libdrc's documented
// UIC EEPROM layout and device-config.cpp for the factory/backup precedence.
inline MotionCalibration ReadMotionCalibration(std::span<const uint8_t> eeprom)
{
    MotionCalibration calibration;
    if (eeprom.size() != 0x300)
        return calibration;

    for (const auto offset : {0x213, 0x11e, 0x19e})
    {
        const auto record = eeprom.subspan(offset, 14);
        if (!calibration_detail::HasValidCrc(record))
            continue;
        for (size_t i = 0; i < 3; ++i)
        {
            if (calibration.accelCountsPerG[i] == 0)
                calibration.accelCountsPerG[i] = motion_detail::Signed16(&record[6 + 2 * i]) -
                                                  motion_detail::Signed16(&record[2 * i]);
        }
    }
    for (const auto offset : {0x12c, 0x1ac})
    {
        const auto record = eeprom.subspan(offset, 21);
        if (!calibration_detail::HasValidCrc(record) || record[18] == 0)
            continue;
        for (size_t i = 0; i < 3; ++i)
        {
            const int32_t scale = motion_detail::Signed24(&record[9 + 3 * i]);
            if (calibration.gyroDegreesPerSecondPerCount[i] == 0 && scale != 0)
            {
                calibration.gyroOffset[i] = motion_detail::Signed24(&record[3 * i]);
                calibration.gyroDegreesPerSecondPerCount[i] = (6.0f * record[18]) / scale;
            }
        }
    }
    return calibration;
}

inline GamePadMotion CalibrateMotion(std::span<const uint8_t> report, const MotionCalibration& calibration)
{
    if (report.size() != 128)
        return {};
    auto motion = DecodeGamePadMotion(report.first<128>());
    for (size_t axis = 0; axis < 3; ++axis)
    {
        // Both native triples are stored Z, X, Y relative to the SDL frame.
        const size_t nativeAxis = (axis + 1) % 3;
        if (const auto countsPerG = calibration.accelCountsPerG[nativeAxis])
        {
            const int32_t raw = motion_detail::Signed16(&report[15 + 2 * nativeAxis]);
            motion.accelerationG[axis] = float(axis == 2 ? raw : -raw) / countsPerG;
        }
        if (const auto degreesPerCount = calibration.gyroDegreesPerSecondPerCount[nativeAxis])
        {
            const int32_t raw = motion_detail::Signed24(&report[21 + 3 * nativeAxis]);
            motion.angularVelocityDegreesPerSecond[axis] =
                (raw + calibration.gyroOffset[nativeAxis]) * degreesPerCount;
        }
    }
    return motion;
}
}
