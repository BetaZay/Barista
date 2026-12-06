#include "drh/motion_calibration.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{
void Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

bool Near(const std::array<float, 3>& actual, const std::array<float, 3>& expected)
{
    for (size_t i = 0; i < 3; ++i)
        if (std::abs(actual[i] - expected[i]) > 0.001f)
            return false;
    return true;
}
}

int main()
{
    using namespace barista::drh;
    // Each fixture includes its little-endian CRC and uses a distinct scale
    // on every native axis so that applying the calibration after reordering fails.
    constexpr std::array<uint8_t, 14> accel{
        0x64, 0x00, 0xec, 0xff, 0xd4, 0xfe, 0xd4, 0x17, 0x2c, 0x1f, 0xfc, 0x21, 0x1b, 0xcd};
    constexpr std::array<uint8_t, 21> gyro{
        0xfd, 0xfd, 0xfe, 0x01, 0x02, 0x00, 0xef, 0xff, 0xff, 0xc0, 0xd4, 0x01,
        0xf0, 0x49, 0x02, 0x20, 0xbf, 0x02, 0xc8, 0x1a, 0xee};
    constexpr std::array<uint8_t, 15> sensors{
        0xb8, 0x0b, 0xc0, 0xe0, 0x94, 0x11, 0xeb, 0x05, 0x01, 0x3b, 0xf4, 0xff, 0xa5, 0x11, 0x00};
    std::array<uint8_t, 128> report{0x12, 0x34};
    std::copy(sensors.begin(), sensors.end(), report.begin() + 15);
    const auto nominal = barista::DecodeGamePadMotion(report);
    std::array<uint8_t, 0x300> eeprom{};
    std::copy(accel.begin(), accel.end(), eeprom.begin() + 0x19e);
    std::copy(gyro.begin(), gyro.end(), eeprom.begin() + 0x1ac);
    const auto decode = [&] { return CalibrateMotion(report, ReadMotionCalibration(eeprom)); };

    auto motion = decode();
    Check(motion.sequence == 0x1234, "input sequence lost during calibration");
    Check(Near(motion.accelerationG, {1.0f, -0.5f, 0.5f}), "accelerometer calibration or orientation");
    Check(Near(motion.angularVelocityDegreesPerSecond, {-20.0f, 30.0f, 10.0f}), "gyro offset, scale or orientation");

    // Preferred record uses half the factory rotation rate.
    std::copy(gyro.begin(), gyro.end(), eeprom.begin() + 0x12c);
    eeprom[0x12c + 18] = 0x64;
    eeprom[0x12c + 19] = 0x7c;
    eeprom[0x12c + 20] = 0x81;
    Check(Near(decode().angularVelocityDegreesPerSecond, {-10.0f, 15.0f, 5.0f}), "preferred gyro record ignored");
    eeprom[0x12c + 20] ^= 1;
    Check(Near(decode().angularVelocityDegreesPerSecond, {-20.0f, 30.0f, 10.0f}), "invalid preferred CRC accepted");

    // Valid CRC but the second scale is zero. Only that axis uses nominal gain.
    std::fill_n(eeprom.begin() + 0x1ac + 12, 3, 0);
    eeprom[0x1ac + 19] = 0x61;
    eeprom[0x1ac + 20] = 0x48;
    Check(Near(decode().angularVelocityDegreesPerSecond,
               {nominal.angularVelocityDegreesPerSecond[0], 30.0f, 10.0f}), "zero axis scale accepted");
    eeprom[0x19e] ^= 1;
    Check(decode().accelerationG == nominal.accelerationG, "bad accelerometer CRC accepted");

    auto shortEeprom = ReadMotionCalibration(std::span(eeprom).first(0x200));
    Check(CalibrateMotion(report, shortEeprom).angularVelocityDegreesPerSecond == nominal.angularVelocityDegreesPerSecond,
          "truncated EEPROM accepted");
    Check(CalibrateMotion(std::span(report).first(40), {}).sequence == 0, "truncated input report accepted");
}
