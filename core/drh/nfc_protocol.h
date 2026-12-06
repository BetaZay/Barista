#pragma once
// The GamePad's NFC reader ("ictag") on the DRC command protocol.
//
// Every NFC request is a generic command to the peripheral service (5),
// method 0x10. Its body starts with the NFC operation. Read requests use
// 592 bytes and the Type 2 write request uses 1024; integers are big-endian. The reply body starts with
// a result byte. Long operations run in the background on the GamePad, which
// raises bit 0 of input-report byte 80 when they finish.
//
// Layouts follow the GamePad side implemented by Vanilla (GPL-2.0,
// github.com/vanilla-wiiu/vanilla, lib/gamepad/nfc.h) and the request flow the
// Wii U's nfc.rpl uses for Type 2 tags such as amiibo: start the reader, start a
// Type 2 read, wait for the "command done" flag, collect the read, shut down.
#include "api/nfc.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace barista::drh
{
inline constexpr uint8_t kNfcService = 0x05;
inline constexpr uint8_t kNfcMethod = 0x10;
inline constexpr size_t kNfcQueryBodySize = 592;
inline constexpr size_t kGenericHeaderSize = 12;

enum class NfcOperation : uint8_t
{
    Startup = 0x00,
    ResultCheck = 0x04,
    Abort = 0x05,
    Shutdown = 0x06,
    ReadT2TStart = 0x14,
    ReadT2T = 0x15,
    WriteT2T = 0x16,
};

// Low nibble of input-report byte 80 (the high bits carry L3, R3 and TV).
inline constexpr uint8_t kNfcStatusCommandDone = 0x01;
inline constexpr uint8_t kNfcStatusInitialized = 0x02;
inline constexpr uint8_t kNfcStatusTagFound = 0x04;
inline constexpr uint8_t kNfcStatusBusy = 0x08;
inline constexpr size_t kInputNfcStatusOffset = 80;

// Result codes the GamePad firmware returns.
inline constexpr uint8_t kNfcResultOk = 0x00;
inline constexpr uint8_t kNfcResultTimeout = 0x01;
inline constexpr uint8_t kNfcResultInvalidState = 0x08;

// Four FAST_READ ranges cover all 135 NTAG215 pages without exceeding the
// GamePad's 0x3A0-byte read buffer; the data comes back in range order.
struct NfcPageRange
{
    uint8_t first;
    uint8_t last;
};
inline constexpr std::array<NfcPageRange, 4> kNtag215Ranges{{{0, 33}, {34, 67}, {68, 101}, {102, 134}}};

inline std::vector<uint8_t> BuildNfcQuery(std::span<const uint8_t> body)
{
    const size_t size = std::max(kNfcQueryBodySize, body.size());
    std::vector<uint8_t> payload(kGenericHeaderSize + size);
    // Generic command header: magic, version, transaction/fragment, query flags,
    // service, method, error code, big-endian body size.
    const uint8_t header[kGenericHeaderSize] = {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, kNfcService, kNfcMethod,
        0x00, 0x00, static_cast<uint8_t>(size >> 8), static_cast<uint8_t>(size)};
    std::copy(std::begin(header), std::end(header), payload.begin());
    std::copy(body.begin(), body.end(), payload.begin() + kGenericHeaderSize);
    return payload;
}

inline std::vector<uint8_t> BuildNfcOperation(NfcOperation operation)
{
    const uint8_t body[] = {static_cast<uint8_t>(operation)};
    return BuildNfcQuery(body);
}

inline std::vector<uint8_t> BuildNfcStartup()
{
    const uint8_t body[] = {static_cast<uint8_t>(NfcOperation::Startup), 0x00}; // normal power mode
    return BuildNfcQuery(body);
}

// Read Type 2 pages from any tag (UID mask of zero), without password auth.
inline std::vector<uint8_t> BuildNfcReadT2TStart(uint16_t discovery_timeout_ms, uint32_t command_timeout_ms,
                                                 const barista::api::NfcTag* target = nullptr)
{
    std::array<uint8_t, 0x40> body{};
    size_t at = 0;
    body[at++] = static_cast<uint8_t>(NfcOperation::ReadT2TStart);
    body[at++] = static_cast<uint8_t>(discovery_timeout_ms >> 8);
    body[at++] = static_cast<uint8_t>(discovery_timeout_ms);
    if (target)
    {
        std::copy_n(target->uid.begin(), 7, body.begin() + at);
        std::fill_n(body.begin() + at + 7, 7, 0xff);
        std::copy(target->version.begin(), target->version.end(), body.begin() + at + 14);
    }
    at += 7 + 7 + 8;
    for (int shift = 24; shift >= 0; shift -= 8)
        body[at++] = static_cast<uint8_t>(command_timeout_ms >> shift);
    body[at++] = static_cast<uint8_t>(kNtag215Ranges.size());
    for (const auto& range : kNtag215Ranges)
    {
        body[at++] = range.first;
        body[at++] = range.last;
    }
    body[at++] = 0x00; // no PWD_AUTH
    return BuildNfcQuery(body);
}

// One save command is limited to amiibo settings and game data. The UID, lock
// bits, figure ID, tag HMAC, keygen salt and configuration remain on the tag.
inline bool IsAmiiboSave(const barista::api::NfcTag& tag, std::span<const uint8_t> desired)
{
    constexpr std::array<uint8_t, 8> ntag215Version{0, 4, 4, 2, 1, 0, 0x11, 3};
    if (tag.pages.size() != barista::api::Ntag215Bytes || desired.size() != tag.pages.size() ||
        tag.uid.size() != 7 || tag.version != ntag215Version || !barista::api::AmiiboId(tag))
        return false;
    const auto& p = tag.pages;
    if (!std::equal(p.begin(), p.begin() + 3, tag.uid.begin()) ||
        !std::equal(p.begin() + 4, p.begin() + 8, tag.uid.begin() + 3))
        return false;
    for (size_t i = 0; i < p.size(); ++i)
    {
        const size_t page = i / 4;
        if ((page < 4 || (page >= 13 && page < 32) || page >= 130 || i == 16 || i == 19) && p[i] != desired[i])
            return false;
    }
    return true;
}

// NfcWriteT2TRequest, vanilla-wiiu/vanilla PR 467 (b9511d7), lib/gamepad/nfc.h.
// Each fixed slot carries an address, a byte count and up to 240 bytes. The
// GamePad authenticates the tag. Submit the page containing the write counter last.
inline std::vector<uint8_t> BuildNfcWriteT2T(const barista::api::NfcTag& tag, std::span<const uint8_t> desired)
{
    if (!IsAmiiboSave(tag, desired)) return {};
    std::array<uint8_t, 0x400> body{};
    body[0] = static_cast<uint8_t>(NfcOperation::WriteT2T);
    body[1] = 0x0b; body[2] = 0xb8; // 3000 ms discovery timeout
    std::copy(tag.uid.begin(), tag.uid.end(), body.begin() + 3);
    std::fill_n(body.begin() + 10, 7, 0xff);
    std::copy(tag.version.begin(), tag.version.end(), body.begin() + 17);
    body[27] = 0x13; body[28] = 0x88; // 5000 ms command timeout
    constexpr std::array<NfcPageRange, 4> ranges{{{5, 12}, {32, 91}, {92, 129}, {4, 4}}};
    for (const auto& range : ranges)
    {
        const auto offset = 4u * range.first;
        const auto length = 4u * (range.last - range.first + 1);
        const auto [first, unused] = std::mismatch(tag.pages.begin() + offset, tag.pages.begin() + offset + length,
                                                    desired.begin() + offset);
        if (first == tag.pages.begin() + offset + length) continue;
        size_t start = (first - tag.pages.begin()) / 4;
        size_t end = range.last;
        while (std::equal(tag.pages.begin() + end * 4, tag.pages.begin() + (end + 1) * 4, desired.begin() + end * 4))
            --end;
        const size_t slot = 30 + body[29]++ * 0xf2;
        const uint8_t bytes = static_cast<uint8_t>((end - start + 1) * 4);
        body[slot] = static_cast<uint8_t>(start);
        body[slot + 1] = bytes;
        std::copy_n(desired.begin() + start * 4, bytes, body.begin() + slot + 2);
    }
    body[0x3ef] = 1; // pwd_auth; optional deactivation/activation sequence disabled
    return BuildNfcQuery(body);
}

struct NfcReply
{
    uint8_t result = 0;
    std::vector<uint8_t> body; // bytes after the result byte
};

// Validates a generic reply from service 5 method 0x10.
inline bool ParseNfcReply(std::span<const uint8_t> payload, NfcReply& reply, std::string& reason)
{
    if (payload.size() < kGenericHeaderSize + 1)
    {
        reason = "NFC reply too short (" + std::to_string(payload.size()) + " bytes)";
        return false;
    }
    if (payload[0] != 0x7e || payload[6] != kNfcService || payload[7] != kNfcMethod)
    {
        reason = "NFC reply header mismatch";
        return false;
    }
    const size_t inner = static_cast<size_t>(payload[10]) << 8 | payload[11];
    if (inner + kGenericHeaderSize != payload.size() || inner == 0)
    {
        reason = "NFC reply length mismatch";
        return false;
    }
    if (payload[8] != 0 || payload[9] != 0)
    {
        reason = "NFC command rejected (error " + std::to_string(payload[8] << 8 | payload[9]) + ")";
        return false;
    }
    reply.result = payload[kGenericHeaderSize];
    reply.body.assign(payload.begin() + kGenericHeaderSize + 1, payload.end());
    return true;
}

// Body of a ReadT2T reply: rf id, protocol, technology, uid size, uid[10],
// version[8], 16 reserved, range count, ranges[4], data[0x3A0], signature[0x20].
inline bool ParseNfcReadT2T(std::span<const uint8_t> body, barista::api::NfcTag& tag, std::string& reason)
{
    constexpr size_t kUid = 4, kVersion = 14, kRanges = 38, kData = 47, kDataSize = 0x3a0;
    constexpr size_t kSignature = kData + kDataSize;
    if (body.size() < kSignature + 32)
    {
        reason = "NFC read reply too short (" + std::to_string(body.size()) + " bytes)";
        return false;
    }
    const size_t uid_size = body[3];
    if (uid_size == 0 || uid_size > 10)
    {
        reason = "NFC read reply has an invalid UID size";
        return false;
    }
    if (body[1] != 2 || body[kRanges] != kNtag215Ranges.size())
    {
        reason = "The GamePad did not return all requested Type 2 ranges.";
        return false;
    }
    for (size_t i = 0; i < kNtag215Ranges.size(); ++i)
    {
        if (body[kRanges + 1 + i * 2] != kNtag215Ranges[i].first || body[kRanges + 2 + i * 2] != kNtag215Ranges[i].last)
        {
            reason = "The GamePad returned different pages than requested.";
            return false;
        }
    }
    tag.uid.assign(body.begin() + kUid, body.begin() + kUid + uid_size);
    std::copy_n(body.begin() + kVersion, tag.version.size(), tag.version.begin());
    tag.pages.assign(body.begin() + kData, body.begin() + kData + barista::api::Ntag215Bytes);
    std::copy_n(body.begin() + kSignature, tag.signature.size(), tag.signature.begin());
    return true;
}

inline std::string NfcResultMessage(uint8_t result)
{
    switch (result)
    {
    case kNfcResultOk: return "Tag read";
    case kNfcResultTimeout: return "No tag found. Hold the amiibo flat against the NFC mark on the GamePad.";
    case 0x03: return "The tag moved before it could be read. Hold it still and try again.";
    case 0x0a: return "A different tag was presented.";
    case 0x0d: return "This tag isn't a readable Type 2 tag (amiibo use NTAG215).";
    case kNfcResultInvalidState: return "The GamePad's NFC reader was busy. Try again.";
    default: return "The GamePad's NFC reader returned error " + std::to_string(result) + ".";
    }
}
}
