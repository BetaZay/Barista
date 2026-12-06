#pragma once

#include "api/nfc.h"
#include "drh/mac_address.h"
#include "drh/pairing.h"

#include <memory>
#include <optional>
#include <cstdint>
#include <string>

namespace barista::drh
{
struct PairStartRequest
{
	std::string interface_name;
	barista::drh::MacAddress ap_mac;
	barista::drh::PairingCode pairing_code;
	std::string test_media_path;
	bool test_black_frames = false;
};

struct BackendResult
{
	bool ok = false;
	std::string message;
};

struct BackendSnapshot
{
	std::string phase = "idle";
	std::string base_interface;
	std::string ap_interface;
	bool using_virtual_ap = false;
	bool battery_charge_valid = false;
	uint8_t battery_charge = 0;
	std::string last_error;
	barista::api::NfcScanStatus nfc;
	bool nfc_write_supported = false;
};

class SessionBackend
{
public:
	virtual ~SessionBackend() = default;

	virtual BackendResult start_pairing(const PairStartRequest& request) = 0;
	virtual BackendResult start_runtime(const PairStartRequest& request) = 0;
	virtual BackendResult enter_runtime() = 0;
	virtual BackendResult stop_session() = 0;
	virtual BackendSnapshot snapshot() const = 0;
	virtual bool consume_pairing_complete_event() { return false; }
	// Keep automatic pairing alive while the backend visits its channel plan.
	virtual bool pairing_channel_search_active() const { return false; }
	virtual bool consume_gamepad_connected_event() { return false; }
	// Link association is progress, but is not enough to declare the DRC
	// protocol connected. Automatic mode uses it to keep the AP alive.
	virtual bool consume_gamepad_associated_event() { return false; }
	virtual bool consume_gamepad_disconnected_event() { return false; }
	virtual std::optional<std::string> consume_status_event() { return std::nullopt; }
	// Read a tag with the connected GamePad's NFC reader; progress and the tag
	// appear in snapshot().nfc.
	virtual BackendResult start_nfc_scan(uint16_t discovery_timeout_ms)
	{
		(void)discovery_timeout_ms;
		return {false, "NFC needs a connected GamePad"};
	}
	virtual BackendResult cancel_nfc_scan() { return {false, "no NFC scan is running"}; }
	virtual BackendResult start_nfc_write(uint32_t, std::span<const uint8_t>, std::span<const uint8_t>)
	{
		return {false, "This backend does not support NFC writes"};
	}
};

std::unique_ptr<SessionBackend> create_default_session_backend();
}
