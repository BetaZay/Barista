#pragma once
// A tag read by the GamePad's NFC reader, and helpers shared by the engine,
// service and applications. An amiibo is an NXP NTAG215: 135 pages of 4 bytes.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace barista::api
{
inline constexpr size_t NtagPageSize = 4;
inline constexpr size_t Ntag215Pages = 135;
inline constexpr size_t Ntag215Bytes = Ntag215Pages * NtagPageSize; // 540, the usual amiibo dump size
inline constexpr bool NfcWriteSupported = true;

enum class NfcScanState : uint8_t
{
    Idle,      // no scan has run in this session
    Scanning,  // the reader is waiting for a tag or reading it
    Found,     // a tag was read; pages hold its memory
    NotFound,  // the reader timed out without a tag
    Failed,    // the GamePad or tag returned an error
    Cancelled,
    Writing,
    Written,
};

struct NfcTag
{
    std::vector<uint8_t> uid;          // 7 bytes for NTAG215
    std::array<uint8_t, 8> version{};  // NTAG GET_VERSION reply
    std::array<uint8_t, 32> signature{}; // NXP originality signature
    std::vector<uint8_t> pages;        // pages 0..134 in order
};

struct NfcScanStatus
{
    NfcScanState state = NfcScanState::Idle;
    uint32_t generation = 0;  // increases with every scan request
    uint8_t result = 0;       // the GamePad's NFC result code
    std::string message;      // plain-language outcome
    std::optional<NfcTag> tag;
};

inline std::string_view NfcScanStateName(NfcScanState state)
{
    switch (state)
    {
    case NfcScanState::Idle: return "idle";
    case NfcScanState::Scanning: return "scanning";
    case NfcScanState::Found: return "found";
    case NfcScanState::NotFound: return "not-found";
    case NfcScanState::Failed: return "failed";
    case NfcScanState::Cancelled: return "cancelled";
    case NfcScanState::Writing: return "writing";
    case NfcScanState::Written: return "written";
    }
    return "idle";
}

inline NfcScanState ParseNfcScanState(std::string_view name)
{
    for (auto state : {NfcScanState::Scanning, NfcScanState::Found, NfcScanState::NotFound,
                       NfcScanState::Failed, NfcScanState::Cancelled, NfcScanState::Writing, NfcScanState::Written})
        if (NfcScanStateName(state) == name) return state;
    return NfcScanState::Idle;
}

inline bool IsNtag215Hex(std::string_view text)
{
    return text.size() == 2 * Ntag215Bytes && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

inline std::string HexEncode(std::span<const uint8_t> bytes)
{
    static constexpr char Digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (uint8_t byte : bytes)
    {
        text.push_back(Digits[byte >> 4]);
        text.push_back(Digits[byte & 0x0f]);
    }
    return text;
}

inline std::optional<std::vector<uint8_t>> HexDecode(std::string_view text)
{
    if (text.size() % 2) return std::nullopt;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2)
    {
        const int high = nibble(text[i]), low = nibble(text[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        bytes.push_back(static_cast<uint8_t>(high << 4 | low));
    }
    return bytes;
}

// The 8-byte amiibo identification block (character, variation, form, number,
// series) lives at pages 21-22. Returns nothing for tags that are not amiibo.
inline std::optional<std::array<uint8_t, 8>> AmiiboId(const NfcTag& tag)
{
    if (tag.pages.size() < Ntag215Bytes) return std::nullopt;
    // Amiibo carry an NDEF-less capability container of F1 10 FF EE on page 3.
    if (tag.pages[12] != 0xf1 || tag.pages[13] != 0x10 || tag.pages[14] != 0xff || tag.pages[15] != 0xee)
        return std::nullopt;
    std::array<uint8_t, 8> id{};
    std::copy_n(tag.pages.begin() + 21 * NtagPageSize, id.size(), id.begin());
    return id;
}

// The NTAG215 dump people load in emulators: exactly 540 bytes of pages.
inline std::vector<uint8_t> AmiiboDump(const NfcTag& tag)
{
    std::vector<uint8_t> dump(Ntag215Bytes);
    std::copy_n(tag.pages.begin(), std::min(tag.pages.size(), dump.size()), dump.begin());
    return dump;
}
}
