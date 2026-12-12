#pragma once
#include "api/app_hook.h"
#include "api/keyboard_text.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace barista::api::mug
{
constexpr size_t Chunk = 16384;
constexpr size_t MaxAudioSamples = 4800 * 2; // bounded to 100ms, never grow latency
enum Type : uint32_t { Video = 1, Idle = 2, Active = 3, Pcm = 4, Input = 5, Reject = 6, Rumble = 7, KeyboardOpen = 8, KeyboardCancel = 9, KeyboardReply = 10,
    NfcCapabilities = 11, NfcScan = 12, NfcWrite = 13, NfcCancel = 14, NfcReply = 15 };
// Older servers ignore the Active offset and reject unknown record types.
constexpr uint32_t NfcCapability = 0x3143464e; // NFC1 in the Active offset
enum class NfcOutcome : uint32_t { Found, Written, NoTag, Busy, Failed, Cancelled };
// Fixed little-endian local protocol: magic, type, frame ID, byte offset.
inline void put(uint8_t* p, uint32_t v) { for (unsigned i = 0; i < 4; ++i) p[i] = v >> (8 * i); }
inline uint32_t get(const uint8_t* p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
// A client announces IMU1 in the Active record's ID. Its Input records may
// then append acceleration in g and angular velocity in degrees/second, XYZ.
constexpr uint32_t MotionCapability = 0x31554d49;
constexpr size_t MotionInputBytes = 128 + 6 * sizeof(uint32_t);
inline bool ValidMotion(const GamePadMotion& motion)
{
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const float accel = motion.accelerationG[axis];
        const float gyro = motion.angularVelocityDegreesPerSecond[axis];
        if (!std::isfinite(accel) || std::abs(accel) > 16.0f ||
            !std::isfinite(gyro) || std::abs(gyro) > 100000.0f)
            return false;
    }
    return true;
}
inline std::array<uint8_t, MotionInputBytes> EncodeInput(std::span<const uint8_t, 128> report,
                                                         const GamePadMotion& motion)
{
    std::array<uint8_t, MotionInputBytes> bytes;
    std::copy(report.begin(), report.end(), bytes.begin());
    const auto sample = ValidMotion(motion) ? motion : DecodeGamePadMotion(report);
    for (size_t axis = 0; axis < 3; ++axis)
    {
        put(bytes.data() + 128 + axis * 4, std::bit_cast<uint32_t>(sample.accelerationG[axis]));
        put(bytes.data() + 140 + axis * 4, std::bit_cast<uint32_t>(sample.angularVelocityDegreesPerSecond[axis]));
    }
    return bytes;
}
inline bool DecodeInput(std::span<const uint8_t> bytes, GamePadMotion& motion)
{
    if (bytes.size() != 128 && bytes.size() != MotionInputBytes)
        return false;
    const auto report = bytes.first<128>();
    motion = DecodeGamePadMotion(report);
    if (bytes.size() == MotionInputBytes)
    {
        auto sample = motion;
        for (size_t axis = 0; axis < 3; ++axis)
        {
            sample.accelerationG[axis] = std::bit_cast<float>(get(bytes.data() + 128 + axis * 4));
            sample.angularVelocityDegreesPerSecond[axis] = std::bit_cast<float>(get(bytes.data() + 140 + axis * 4));
        }
        if (ValidMotion(sample))
            motion = sample;
    }
    return true;
}
inline bool ValidKeyboard(const KeyboardRequest& request)
{
    std::vector<uint32_t> characters;
    if (!request.id || request.maxCharacters == 0 || request.maxCharacters > 1024 ||
        request.title.size() > 256 || request.initialText.size() > 4096 ||
        !Utf8Characters(request.title, characters) ||
        !Utf8Characters(request.initialText, characters)) return false;
    return characters.size() <= request.maxCharacters;
}
inline std::vector<uint8_t> EncodeKeyboard(const KeyboardRequest& request)
{
    std::vector<uint8_t> payload(12 + request.title.size() + request.initialText.size());
    put(payload.data(), request.maxCharacters);
    put(payload.data() + 4, request.password ? 1 : 0);
    put(payload.data() + 8, request.title.size());
    std::copy(request.title.begin(), request.title.end(), payload.begin() + 12);
    std::copy(request.initialText.begin(), request.initialText.end(), payload.begin() + 12 + request.title.size());
    return payload;
}
inline bool DecodeKeyboardResult(uint32_t id, uint32_t offset, std::span<const uint8_t> payload,
                                 KeyboardResult& result)
{
    if (!id || offset || payload.size() < 4 || payload.size() > 4100 ||
        get(payload.data()) > static_cast<uint32_t>(KeyboardOutcome::Busy))
        return false;
    const auto outcome = static_cast<KeyboardOutcome>(get(payload.data()));
    const std::string_view text(reinterpret_cast<const char*>(payload.data() + 4), payload.size() - 4);
    std::vector<uint32_t> characters;
    if ((outcome != KeyboardOutcome::Submitted && !text.empty()) ||
        !Utf8Characters(text, characters) || characters.size() > 1024)
        return false;
    result = {id, outcome, std::string(text)};
    return true;
}
struct Rgb { std::vector<uint8_t> bytes; unsigned width = 0, height = 0; };

}
