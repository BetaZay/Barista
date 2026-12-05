#pragma once
#include "api/app_hook.h"
#include "api/keyboard_text.h"
#include <algorithm>

namespace barista::api::mug
{
constexpr size_t Chunk = 16384;
constexpr size_t MaxAudioSamples = 4800 * 2; // bounded to 100ms, never grow latency
enum Type : uint32_t { Video = 1, Idle = 2, Active = 3, Pcm = 4, Input = 5, Reject = 6, Rumble = 7, KeyboardOpen = 8, KeyboardCancel = 9, KeyboardReply = 10 };
// Fixed little-endian local protocol: magic, type, frame ID, byte offset.
inline void put(uint8_t* p, uint32_t v) { for (unsigned i = 0; i < 4; ++i) p[i] = v >> (8 * i); }
inline uint32_t get(const uint8_t* p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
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
struct Rgb { std::vector<uint8_t> bytes; unsigned width = 0, height = 0; };

}
