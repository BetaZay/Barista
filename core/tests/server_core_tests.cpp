#include "drh/server/server_core.h"
#include "drh/encoder/media_streamer.h"
#include "api/diagnostics.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

namespace
{
void expect(bool condition, const char* message)
{
	if (!condition)
	{
		std::cerr << "test failure: " << message << '\n';
		std::exit(1);
	}
}

bool starts_with(const std::string& value, const std::string& prefix)
{
	return value.rfind(prefix, 0) == 0;
}

bool contains(const std::string& value, const std::string& needle)
{
	return value.find(needle) != std::string::npos;
}

class FakeBackend final : public barista::drh::SessionBackend
{
public:
	bool channel_search_active = false;
	std::string start_error;
	std::optional<std::string> status_event;
	int start_count = 0;
	bool pairing_channel_search_active() const override { return channel_search_active; }
	std::optional<std::string> consume_status_event() override { return std::exchange(status_event, std::nullopt); }

	barista::drh::BackendResult start_pairing(const barista::drh::PairStartRequest& request) override
	{
		++start_count;
		if (!start_error.empty()) return {false, start_error};
		m_snapshot.phase = "pairing";
		m_snapshot.base_interface = request.interface_name;
		m_snapshot.ap_interface = request.interface_name;
		m_snapshot.using_virtual_ap = false;
		m_snapshot.last_error.clear();
		return {true, "pairing started"};
	}

	barista::drh::BackendResult enter_runtime() override
	{
		if (m_snapshot.phase != "pairing")
		{
			m_snapshot.last_error = "backend is not in pairing phase";
			return {false, m_snapshot.last_error};
		}
		m_snapshot.phase = "runtime";
		m_snapshot.last_error.clear();
		return {true, "runtime active"};
	}

	barista::drh::BackendResult start_runtime(const barista::drh::PairStartRequest& request) override
	{
		++start_count;
		if (!start_error.empty()) return {false, start_error};
		m_snapshot.phase = "runtime";
		m_snapshot.base_interface = request.interface_name;
		m_snapshot.ap_interface = request.interface_name;
		m_snapshot.last_error.clear();
		return {true, "runtime active"};
	}

	barista::drh::BackendResult stop_session() override
	{
		m_snapshot = {};
		return {true, "session stopped"};
	}

	barista::drh::BackendSnapshot snapshot() const override
	{
		return m_snapshot;
	}

	bool consume_pairing_complete_event() override
	{
		const bool pending = m_pairing_complete_event;
		m_pairing_complete_event = false;
		return pending;
	}

	bool consume_gamepad_connected_event() override
	{
		const bool pending = m_connected_event;
		m_connected_event = false;
		return pending;
	}

	barista::drh::BackendResult start_nfc_scan(uint16_t timeout) override
	{
		m_snapshot.nfc.state = barista::api::NfcScanState::Found;
		m_snapshot.nfc.generation = timeout;
		m_snapshot.nfc.message = "Tag read";
		m_snapshot.nfc.tag = barista::api::NfcTag{.uid = {0x04, 0xab}, .pages = {0x01, 0x02}};
		return {true, "nfc scan 1"};
	}

	barista::drh::BackendResult start_nfc_write(uint32_t generation, std::span<const uint8_t> expected,
		std::span<const uint8_t> desired) override
	{
		if (generation != m_snapshot.nfc.generation || expected.size() != 540 || desired.size() != 540 ||
			expected.front() != 0xab || desired.back() != 0xcd)
			return {false, "stale or invalid NFC write"};
		m_snapshot.nfc_write_supported = true;
		++m_snapshot.nfc.generation;
		m_snapshot.nfc.state = barista::api::NfcScanState::Written;
		m_snapshot.nfc.tag->pages.assign(desired.begin(), desired.end());
		return {true, "nfc write accepted"};
	}

	void signal_pairing_complete()
	{
		m_pairing_complete_event = true;
	}

	void signal_connected()
	{
		m_connected_event = true;
	}

private:
	barista::drh::BackendSnapshot m_snapshot;
	bool m_pairing_complete_event = false;
	bool m_connected_event = false;
};
}

int main()
{
	{
		std::string media_error;
		expect(barista::drh::MediaStreamer::protocol_self_test(media_error),
			media_error.empty() ? "DRH media protocol self-test failed" : media_error.c_str());
	}

	barista::drh::ServerCore core(std::make_unique<FakeBackend>());

	{
		const auto response = core.handle_line("status");
		expect(response.ok, "status should succeed");
		expect(!response.shutdown_requested, "status should not request shutdown");
		expect(starts_with(response.payload, "OK status"), "status payload prefix mismatch");
		expect(contains(response.payload, "phase=idle"), "status phase should be idle");
	}

	{
		const auto response = core.handle_line("pair-start wlan0 f8:54:f6:7a:5c:ae 2232");
		expect(response.ok, "pair-start should succeed");
		expect(starts_with(response.payload, "OK pairing started"), "pair-start payload prefix mismatch");
		expect(contains(response.payload, "phase=pairing"), "phase should be pairing");
		expect(contains(response.payload, "pair_code=2232"), "pair code should be 2232");
	}

	{
		const auto response = core.handle_line("runtime-start");
		expect(response.ok, "runtime-start should succeed");
		expect(contains(response.payload, "phase=runtime"), "phase should be runtime");
	}

	{
		const auto response = core.handle_line("set-connected 1");
		expect(response.ok, "set-connected 1 should succeed");
		expect(contains(response.payload, "connected=1"), "connected flag should be 1");
	}

	{
		const auto response = core.handle_line("pair-stop");
		expect(response.ok, "pair-stop should succeed");
		expect(contains(response.payload, "phase=idle"), "phase should return to idle");
	}

	{
		const auto response = core.handle_line("pair-start wlan0 notamac 2232");
		expect(!response.ok, "invalid MAC should fail");
		expect(starts_with(response.payload, "ERR invalid MAC address"), "invalid MAC error mismatch");
	}

	{
		const auto response = core.handle_line("shutdown");
		expect(response.ok, "shutdown should succeed");
		expect(response.shutdown_requested, "shutdown flag should be set");
	}

	{
		auto backend = std::make_unique<FakeBackend>();
		auto* backend_ptr = backend.get();
		barista::drh::ServerCore automatic_core(std::move(backend));
		expect(automatic_core.handle_line("pair-start wlan0 f8:54:f6:7a:5c:ae 2232").ok,
			"automatic pair-start should succeed");
		backend_ptr->signal_pairing_complete();
		std::ostringstream events;
		auto* previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.process_backend_events();
		std::cout.rdbuf(previous_output);
		expect(contains(events.str(), "BARISTA_EVENT|info|pairing|PAIRING_SUCCEEDED"),
			"pairing completion should emit a structured diagnostic event");
		backend_ptr->status_event = barista::api::AdviceForDiagnostic("NETWORK_SUBNET_CONFLICT").summary;
		previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.process_backend_events();
		std::cout.rdbuf(previous_output);
		expect(contains(events.str(), "BARISTA_EVENT|warning|wifi|NETWORK_SUBNET_CONFLICT\n"),
			"subnet overlap should reach the support log as a warning");
		backend_ptr->status_event = "Wi-Fi AP was stopped externally";
		events.str("");
		previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.process_backend_events();
		std::cout.rdbuf(previous_output);
		expect(contains(events.str(), "BARISTA_EVENT|error|wifi|AP_STOPPED_EXTERNALLY\n") &&
			!contains(events.str(), "AP_START_FAILED"),
			"an external AP stop after startup must have its own diagnostic");
		const std::string format_failure =
			"Format scheduler failed; stopping media: format send failed: Network is unreachable (errno=101)";
		backend_ptr->status_event = format_failure;
		events.str("");
		previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.process_backend_events();
		std::cout.rdbuf(previous_output);
		expect(contains(events.str(), format_failure + "\n"),
			"the engine log should retain the format socket error");
		expect(contains(events.str(), "BARISTA_EVENT|error|media|MEDIA_SEND_FAILED\n"),
			"a fatal format error should reach the support log as a media failure");
		const auto response = automatic_core.handle_line("status");
		expect(contains(response.payload, "phase=runtime"),
			"WPS completion event should enter runtime automatically");
	}

	{
		auto backend = std::make_unique<FakeBackend>();
		auto* radio = backend.get();
		barista::drh::ServerCore automatic_core(std::move(backend));
		barista::drh::AutomaticCycleConfig config;
		config.request = {"wlan-test", *barista::drh::MacAddress::parse("00:11:22:33:44:55"),
			*barista::drh::PairingCode::from_numeric(123)};
		config.start_in_pairing = true;
		config.pairing_duration = std::chrono::seconds(0);
		radio->channel_search_active = true;
		automatic_core.start_automatic(config);
		for (int channel = 0; channel < 9; ++channel)
		{
			automatic_core.process_backend_events();
			expect(automatic_core.state().phase == barista::drh::SessionPhase::Pairing,
				"ordinary timeout must not interrupt an active channel search");
		}
		radio->channel_search_active = false;
		automatic_core.process_backend_events();
		expect(automatic_core.state().phase == barista::drh::SessionPhase::Runtime,
			"a completed search must still time out and check for an already paired GamePad");

		config.pairing_duration = std::chrono::seconds(20);
		radio->channel_search_active = true;
		automatic_core.start_automatic(config);
		automatic_core.process_backend_events();
		radio->channel_search_active = false;
		automatic_core.process_backend_events();
		expect(automatic_core.state().phase == barista::drh::SessionPhase::Pairing,
			"locking onto pairing activity must retain time to finish authentication");
		radio->signal_pairing_complete();
		automatic_core.process_backend_events();
		expect(automatic_core.state().phase == barista::drh::SessionPhase::Runtime,
			"successful WPS must transition immediately without waiting for the search timeout");
	}

	for (const auto* command : {"pair-stop", "runtime-stop", "shutdown"})
	{
		for (const bool failed_start : {false, true})
		{
			auto backend = std::make_unique<FakeBackend>();
			auto* radio = backend.get();
			if (failed_start) radio->start_error = "runtime AP failed";
			barista::drh::ServerCore automatic_core(std::move(backend));
			barista::drh::AutomaticCycleConfig config;
			config.request = {"wlan-test", *barista::drh::MacAddress::parse("00:11:22:33:44:55"),
				*barista::drh::PairingCode::from_numeric(123)};
			config.start_in_pairing = true;
			config.pairing_duration = std::chrono::seconds(0);
			config.check_duration = std::chrono::seconds(0);
			automatic_core.start_automatic(config);
			(void)automatic_core.handle_line(command);
			const auto start_count = radio->start_count;
			for (int poll = 0; poll < 3; ++poll) automatic_core.process_backend_events();
			expect(radio->start_count == start_count,
				"explicit stop must cancel automatic retries even when a failed start left the backend idle");
			expect(automatic_core.state().phase == barista::drh::SessionPhase::Idle,
				"stopped automatic sessions must remain idle");
		}
	}

	{
		auto backend = std::make_unique<FakeBackend>();
		auto* radio = backend.get();
		barista::drh::ServerCore automatic_core(std::move(backend));
		barista::drh::AutomaticCycleConfig config;
		config.request = {"wlan-test", *barista::drh::MacAddress::parse("00:11:22:33:44:55"),
			*barista::drh::PairingCode::from_numeric(123)};
		config.start_in_pairing = true;
		automatic_core.start_automatic(config);
		radio->signal_pairing_complete();
		automatic_core.process_backend_events();
		automatic_core.start_automatic(config);
		expect(automatic_core.state().phase == barista::drh::SessionPhase::Pairing,
			"a new sync request must not inherit the previous session's post-pair suppression");
	}

	{
		auto backend = std::make_unique<FakeBackend>();
		auto* radio = backend.get();
		radio->start_error = "wireless regulatory domain marks the selected AP channel no-IR";
		barista::drh::ServerCore automatic_core(std::move(backend));
		barista::drh::AutomaticCycleConfig config;
		config.request = {"wlan-test", *barista::drh::MacAddress::parse("00:11:22:33:44:55"),
			*barista::drh::PairingCode::from_numeric(123)};
		config.pairing_enabled = false;
		std::ostringstream events;
		auto* previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.start_automatic(config);
		std::cout.rdbuf(previous_output);
		expect(contains(events.str(), "BARISTA_EVENT|error|wifi|AP_REGULATORY_BLOCKED"),
			"runtime startup failures must report their actionable diagnostic");

		radio->start_error = "no saved credentials for AP 00:11:22:33:44:55";
		config.pairing_enabled = true;
		events.str("");
		previous_output = std::cout.rdbuf(events.rdbuf());
		automatic_core.start_automatic(config);
		std::cout.rdbuf(previous_output);
		const auto pairing = events.str().find("PAIRING_CYCLE_STARTED");
		expect(pairing != std::string::npos, "missing saved credentials should start pairing");
		expect(!contains(events.str().substr(0, pairing), "BARISTA_EVENT|error|"),
			"an initial discovery check with no credentials must not report a spurious error");
	}

	{
		barista::drh::ServerCore nfc_core(std::make_unique<FakeBackend>());
		auto response = nfc_core.handle_line("nfc-scan");
		expect(!response.ok && contains(response.payload, "nfc_state=idle"), "NFC scans need a running session");
		expect(nfc_core.handle_line("pair-start wlan0 f8:54:f6:7a:5c:ae 2232").ok, "pair-start for NFC");
		expect(nfc_core.handle_line("pair-complete").ok, "pair-complete for NFC");
		expect(!nfc_core.handle_line("nfc-scan 10").ok, "NFC timeouts below one second are refused");
		response = nfc_core.handle_line("nfc-scan 12000");
		expect(response.ok, "nfc-scan starts a scan in a runtime session");
		expect(contains(response.payload, "nfc_state=found\nnfc_generation=12000\nnfc_result=0\nnfc_message=Tag read\n"),
			"NFC progress is part of the status response");
		expect(contains(response.payload, "nfc_uid=04ab\n") && contains(response.payload, "nfc_pages=0102\n"),
			"the read tag is hex encoded in the status response");
		expect(!nfc_core.handle_line("nfc-cancel").ok, "backends without NFC refuse cancel");
		const std::string expected = "AB" + std::string(1078, '0');
		const std::string desired = std::string(1078, '0') + "cd";
		const auto write = [&](std::string generation, std::string pages) {
			return nfc_core.handle_line("nfc-write " + generation + " " + expected + " " + pages);
		};
		expect(!write("12000x", desired).ok && !write("4294967296", desired).ok, "strict generation parsing");
		expect(!write("11999", desired).ok, "backend rejection is propagated");
		expect(!write("12000", desired.substr(2)).ok && !write("12000", desired.substr(1) + "g").ok,
			"only complete hexadecimal images reach the write backend");
		response = write("12000", desired);
		expect(response.ok && contains(response.payload, "nfc_write_supported=1\n") &&
			contains(response.payload, "nfc_state=written\nnfc_generation=12001\n") &&
			contains(response.payload, "nfc_pages=" + desired + "\n"), "verified image and generation are returned");
		expect(!write("12000", desired).ok, "a retry with the old generation is refused");
	}

	std::cout << "drcd_core_tests: ok\n";
	return 0;
}
