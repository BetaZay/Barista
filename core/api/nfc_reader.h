#pragma once
#include "api/nfc.h"

namespace barista::api
{
// One physical reader shared by the session owner and the connected media app.
// A generation identifies an accepted operation for its entire lifetime.
class NfcReader
{
public:
    virtual ~NfcReader() = default;
    virtual std::optional<uint32_t> try_start_nfc_scan(uint16_t discovery_timeout_ms) = 0;
    virtual bool start_nfc_write(uint32_t generation, std::span<const uint8_t> expected,
        std::span<const uint8_t> desired) = 0;
    virtual void cancel_nfc_scan(uint32_t generation) = 0;
    virtual NfcScanStatus nfc_scan() const = 0;
};
}
