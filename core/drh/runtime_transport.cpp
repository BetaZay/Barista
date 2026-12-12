#include "drh/runtime_transport.h"
#include "drh/nfc_protocol.h"
#include "ap_tsf_clock.h"
#include "monitor_tsf_clock.h"
#include "monitor_tsf_estimator.h"
#include "monitor_tsf_sample.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace barista::drh
{
namespace
{
constexpr uint16_t kConsoleMessagePort = 50010;
constexpr uint16_t kConsoleVideoPort = 50020;
constexpr uint16_t kConsoleAudioPort = 50021;
constexpr uint16_t kConsoleInputPort = 50022;
constexpr uint16_t kConsoleCommandPort = 50023;
constexpr uint16_t kConsoleUnknownPort = 50025;
constexpr uint16_t kGamepadVideoPort = 50120;
constexpr uint16_t kGamepadAudioPort = 50121;
constexpr uint16_t kGamepadCommandPort = 50123;
constexpr uint16_t kGamepadUnknownPort = 50125;
constexpr size_t kCommandHeaderSize = 8;
constexpr int kDrcStickMin = 900;
constexpr int kDrcStickMax = 3200;
constexpr int kStickLogThreshold = 64;
constexpr auto kStickLogInterval = std::chrono::milliseconds(125);
constexpr auto kCommandTimeout = std::chrono::seconds(1);
constexpr int kCommandMaxAttempts = 10;
constexpr int kMediaSocketPriority = 5;
constexpr int kMediaIpTos = 0xa0;

struct InputSnapshot
{
	uint16_t sequence = 0;
	uint32_t buttons = 0;
	std::array<uint16_t, 4> sticks{};
	uint8_t power_status = 0;
	uint8_t battery_charge = 0;
	uint8_t audio_volume = 0;
	bool waiting_for_streaming = true;
};

uint16_t ReadLe16Unaligned(const uint8_t* data)
{
	return static_cast<uint16_t>(data[0]) |
		(static_cast<uint16_t>(data[1]) << 8);
}

uint32_t ReadLe32Unaligned(const uint8_t* data)
{
	return static_cast<uint32_t>(data[0]) |
		(static_cast<uint32_t>(data[1]) << 8) |
		(static_cast<uint32_t>(data[2]) << 16) |
		(static_cast<uint32_t>(data[3]) << 24);
}

uint64_t ReadLe64Unaligned(const uint8_t* data)
{
	uint64_t value = 0;
	for (size_t i = 0; i < sizeof(value); ++i)
		value |= static_cast<uint64_t>(data[i]) << (i * 8);
	return value;
}

std::optional<uint64_t> ReadRadiotapTsf(std::span<const uint8_t> packet)
{
	// Radiotap version, pad, length, then one or more presence words. TSFT is
	// field zero and is aligned to an eight-byte boundary from the start of the
	// radiotap header.
	if (packet.size() < 8 || packet[0] != 0)
		return std::nullopt;
	const size_t radiotap_length = ReadLe16Unaligned(packet.data() + 2);
	if (radiotap_length < 8 || radiotap_length > packet.size())
		return std::nullopt;

	const uint32_t first_presence = ReadLe32Unaligned(packet.data() + 4);
	if ((first_presence & 1u) == 0)
		return std::nullopt;

	size_t offset = 4;
	uint32_t presence = 0;
	do
	{
		if (offset + 4 > radiotap_length)
			return std::nullopt;
		presence = ReadLe32Unaligned(packet.data() + offset);
		offset += 4;
	} while ((presence & 0x80000000u) != 0);

	offset = (offset + 7u) & ~size_t{7u};
	if (offset + sizeof(uint64_t) > radiotap_length)
		return std::nullopt;
	return ReadLe64Unaligned(packet.data() + offset);
}

int64_t SteadyMicroseconds()
{
	using namespace std::chrono;
	return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

uint16_t ReadLe16(const uint8_t* data)
{
	return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
}

uint16_t ReadBe16(const uint8_t* data)
{
	return static_cast<uint16_t>(static_cast<uint16_t>(data[0]) << 8) |
		static_cast<uint16_t>(data[1]);
}

InputSnapshot DecodeInput(std::span<const uint8_t> packet)
{
	InputSnapshot input;
	input.sequence = ReadBe16(packet.data());
	input.buttons = (static_cast<uint32_t>(packet[80]) << 16) |
		(static_cast<uint32_t>(packet[2]) << 8) | packet[3];
	for (size_t i = 0; i < input.sticks.size(); ++i)
		input.sticks[i] = ReadLe16(packet.data() + 6 + i * 2);
	input.power_status = packet[4];
	input.battery_charge = packet[5];
	input.audio_volume = packet[14];
	input.waiting_for_streaming = (packet[83] & 1u) != 0;
	return input;
}

std::string ButtonNames(uint32_t buttons)
{
	struct Button
	{
		uint32_t mask;
		const char* name;
	};
	static constexpr std::array<Button, 19> kButtons{{
		{0x00008000, "A"}, {0x00004000, "B"},
		{0x00002000, "X"}, {0x00001000, "Y"},
		{0x00000020, "L"}, {0x00000010, "R"},
		{0x00000080, "ZL"}, {0x00000040, "ZR"},
		{0x00000004, "MINUS"}, {0x00000008, "PLUS"},
		{0x00000002, "HOME"}, {0x00000800, "LEFT"},
		{0x00000400, "RIGHT"}, {0x00000100, "DOWN"},
		{0x00000200, "UP"}, {0x00000001, "SYNC"},
		{0x00800000, "L3"}, {0x00400000, "R3"},
		{0x00200000, "TV"},
	}};

	std::string names;
	for (const auto& button : kButtons)
	{
		if ((buttons & button.mask) == 0)
			continue;
		if (!names.empty())
			names += '+';
		names += button.name;
	}
	return names.empty() ? "none" : names;
}

float NormalizeStick(uint16_t raw)
{
	const int clamped = std::clamp<int>(raw, kDrcStickMin, kDrcStickMax);
	const int midpoint = (kDrcStickMax - kDrcStickMin) / 2;
	float value = static_cast<float>(clamped - (kDrcStickMin + midpoint)) /
		static_cast<float>(midpoint);
	if (value > -0.1f && value < 0.1f)
		value = 0.0f;
	return value;
}

std::string FormatInput(const InputSnapshot& input)
{
	std::ostringstream line;
	line << "Input: seq=" << input.sequence
		<< " buttons=" << ButtonNames(input.buttons)
		<< std::fixed << std::setprecision(2)
		<< " L=(" << NormalizeStick(input.sticks[0]) << ',' << NormalizeStick(input.sticks[1]) << ')'
		<< " R=(" << NormalizeStick(input.sticks[2]) << ',' << NormalizeStick(input.sticks[3]) << ')'
		<< " raw=" << input.sticks[0] << ',' << input.sticks[1] << ','
		<< input.sticks[2] << ',' << input.sticks[3]
		<< " battery=" << static_cast<unsigned int>(input.battery_charge)
		<< " volume=" << static_cast<unsigned int>(input.audio_volume);
	return line.str();
}

void WriteLe16(uint8_t* data, uint16_t value)
{
	data[0] = static_cast<uint8_t>(value);
	data[1] = static_cast<uint8_t>(value >> 8);
}

std::vector<uint8_t> BuildCommand(uint16_t type, uint16_t query_type, uint16_t sequence,
	std::span<const uint8_t> payload)
{
	std::vector<uint8_t> packet(kCommandHeaderSize + payload.size());
	WriteLe16(packet.data(), type);
	WriteLe16(packet.data() + 2, query_type);
	WriteLe16(packet.data() + 4, static_cast<uint16_t>(payload.size()));
	WriteLe16(packet.data() + 6, sequence);
	std::copy(payload.begin(), payload.end(), packet.begin() + kCommandHeaderSize);
	return packet;
}

std::vector<uint8_t> BuildUicConfigQuery()
{
	// Generic command: final fragment, query flag, peripheral service (5),
	// read EEPROM/config method (6).
	return {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00};
}

std::vector<uint8_t> BuildLcdBrightnessCommand(uint8_t level)
{
	// Generic peripheral command, service 5 method 0x14, one-byte level.
	return {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x05, 0x14,
		0x00, 0x00, 0x00, 0x01, static_cast<uint8_t>(std::clamp<int>(level, 1, 5))};
}

// The real console's camera start-up: it reads a system-service value
// (method 9; the GamePad answered 0002 07de) and writes it back as 0002 0fbc
// (method 8) before it sets the camera bits of the UVC/UAC request. Observed
// with a Wii U opening its camera; the value's meaning is unknown.
std::vector<uint8_t> BuildCameraReadCommand()
{
	return {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x04, 0x09, 0x00, 0x00, 0x00, 0x00};
}

std::vector<uint8_t> BuildCameraWriteCommand()
{
	return {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x04, 0x08, 0x00, 0x00, 0x00, 0x04,
		0x00, 0x02, 0x0f, 0xbc};
}

// UVC/UAC request bytes 18-47, the camera's image settings, as the real
// console sends them while its camera is open. With them left at zero the
// camera runs but every frame is black.
constexpr std::array<uint8_t, 30> kConsoleCameraSettings{
	0x00, 0x02, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00, 0x40,
	0x40, 0x03, 0x00, 0x2d, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

std::vector<uint8_t> BuildUvcUacQuery()
{
	std::vector<uint8_t> payload(48);
	// Authenticated real-console capture uses little endian for these fields.
	WriteLe16(payload.data() + 12, 16000);
	return payload;
}

std::string_view CommandPacketTypeName(uint16_t type)
{
	switch (type)
	{
	case 0: return "query";
	case 1: return "query-ack";
	case 2: return "reply";
	case 3: return "reply-ack";
	default: return "invalid";
	}
}

std::string_view CommandQueryTypeName(uint16_t type)
{
	switch (type)
	{
	case 0: return "UIC";
	case 1: return "UVC/UAC";
	case 2: return "time";
	default: return "invalid";
	}
}

enum class CommandKind
{
	UicConfig,
	UvcUac,
	LcdBrightness,
	CameraSetup,
	Nfc,
};

// Steps of an NFC scan, driven on the transport worker.
enum class NfcStage
{
	Idle,
	Starting,       // reader power-up
	RequestingRead, // Type 2 read start
	Waiting,        // GamePad searching for a tag
	Collecting,     // fetching the read result
	RequestingWrite,
	WaitingForWrite,
	WriteResult,
	Aborting,
	AbortWait,      // abort sent; waiting for the GamePad to finish
	Draining,       // collecting the aborted read so the reader can shut down
	ShuttingDown,
};

struct NfcWrite
{
	barista::api::NfcTag original;
	std::vector<uint8_t> desired;
	std::chrono::steady_clock::time_point commit_deadline;
	bool submitted = false;
};

// A media switch an application set, or Unset to follow the GamePad's reply.
enum class MediaSwitch : int8_t
{
	Unset = -1,
	Off = 0,
	On = 1,
};

bool ValidateGenericReply(std::span<const uint8_t> payload, uint8_t service, uint8_t method,
	size_t expected_inner_size, std::string& reason)
{
	if (payload.size() != 12 + expected_inner_size)
	{
		reason = "generic reply size " + std::to_string(payload.size()) + " (expected " +
			std::to_string(12 + expected_inner_size) + ")";
		return false;
	}
	if (payload[0] != 0x7e || payload[1] != 0x01 || payload[6] != service ||
		payload[7] != method || payload[8] != 0 || payload[9] != 0)
	{
		reason = "generic-command header mismatch";
		return false;
	}
	const size_t inner_size = (static_cast<size_t>(payload[10]) << 8) | payload[11];
	if (inner_size != expected_inner_size)
	{
		reason = "generic-command inner payload length mismatch";
		return false;
	}
	return true;
}

bool ValidateCommandReply(CommandKind kind, std::span<const uint8_t> payload,
	std::string& reason)
{
	if (kind == CommandKind::UicConfig)
	{
		return ValidateGenericReply(payload, 0x05, 0x06, 0x304, reason);
	}
	if (kind == CommandKind::LcdBrightness)
		return ValidateGenericReply(payload, 0x05, 0x14, 0, reason);
	if (kind == CommandKind::CameraSetup)
	{
		if (payload.size() > 7 && payload[7] == 0x09)
			return ValidateGenericReply(payload, 0x04, 0x09, 4, reason);
		return ValidateGenericReply(payload, 0x04, 0x08, 0, reason);
	}
	if (payload.size() != 16)
	{
		reason = "UVC/UAC reply size " + std::to_string(payload.size()) + " (expected 16)";
		return false;
	}
	return true;
}

void SynchronizeUvcUacRequest(std::vector<uint8_t>& request,
	std::span<const uint8_t> response, MediaSwitch microphone, MediaSwitch camera)
{
	// Compatibility experiment: the real console changes byte 0 from 0 to 1
	// after its first exchange. Its precise meaning remains unconfirmed.
	request[0] = 1;
	// Both response and request volume fields are little endian in the
	// authenticated real-console capture (unlike the old libdrc request code).
	const uint16_t mic_volume = ReadLe16(response.data());
	const uint16_t mic_jack_volume = ReadLe16(response.data() + 2);
	request[4] = microphone == MediaSwitch::Unset ? response[12] != 0 : microphone == MediaSwitch::On;
	WriteLe16(request.data() + 6, mic_volume);
	WriteLe16(request.data() + 8, mic_jack_volume);
	request[16] = response[13];
	request[17] = response[14] != 0;
	// The camera runs with byte 16 set, 17 clear and the console's image
	// settings, as the real console sends once its camera is open. While it
	// runs the GamePad reports byte 13 as set, so turning it off must clear
	// byte 16 rather than echo the reply.
	if (camera == MediaSwitch::On)
	{
		request[16] = 1;
		request[17] = 0;
		std::copy(kConsoleCameraSettings.begin(), kConsoleCameraSettings.end(), request.begin() + 18);
	}
	else if (camera == MediaSwitch::Off)
		request[16] = 0;
}

enum class CommandStage
{
	Idle,
	AwaitingAck,
	AwaitingReply,
};

struct CommandTransaction
{
	CommandKind kind = CommandKind::UicConfig;
	uint16_t query_type = 0;
	uint16_t sequence = 0;
	std::vector<uint8_t> payload;
	CommandStage stage = CommandStage::Idle;
	int attempts = 0;
	std::chrono::steady_clock::time_point first_sent{};
	std::chrono::steady_clock::time_point last_sent{};
	std::chrono::steady_clock::time_point next_due{};
	uint64_t generation = 0;
};

int MakeSocket(const RuntimeTransportConfig& config, uint16_t port, bool media_socket,
	std::string& error)
{
	const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
	if (fd < 0)
	{
		error = std::strerror(errno);
		return -1;
	}
	const int one = 1;
	(void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (media_socket)
	{
		if (::setsockopt(fd, SOL_SOCKET, SO_PRIORITY, &kMediaSocketPriority,
			sizeof(kMediaSocketPriority)) != 0)
		{
			error = "media SO_PRIORITY: " + std::string(std::strerror(errno));
			::close(fd);
			return -1;
		}
		if (::setsockopt(fd, IPPROTO_IP, IP_TOS, &kMediaIpTos, sizeof(kMediaIpTos)) != 0)
		{
			error = "media IP_TOS: " + std::string(std::strerror(errno));
			::close(fd);
			return -1;
		}
	}
	if (!config.interface_name.empty() && ::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE,
		config.interface_name.c_str(), config.interface_name.size() + 1) != 0)
	{
		error = "SO_BINDTODEVICE: " + std::string(std::strerror(errno));
		::close(fd);
		return -1;
	}
	const int flags = ::fcntl(fd, F_GETFL, 0);
	if (flags >= 0)
		(void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	if (::inet_pton(AF_INET, config.console_address.c_str(), &address.sin_addr) != 1)
	{
		error = "invalid console address";
		::close(fd);
		return -1;
	}
	if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		error = "bind " + config.console_address + ":" + std::to_string(port) + ": " + std::strerror(errno);
		::close(fd);
		return -1;
	}
	return fd;
}

}

class RuntimeTransport::Impl
{
public:
	~Impl() { stop(); }

	bool start(const RuntimeTransportConfig& config, std::string& error)
	{
		std::lock_guard lifecycle_lock(m_lifecycle_mutex);
		if (m_running.load())
			return true;
		m_config = config;
		m_message_fd = MakeSocket(config, kConsoleMessagePort, false, error);
		if (m_message_fd < 0)
			return false;
		m_video_fd = MakeSocket(config, kConsoleVideoPort, true, error);
		m_audio_fd = MakeSocket(config, kConsoleAudioPort, true, error);
		m_input_fd = MakeSocket(config, kConsoleInputPort, false, error);
		m_command_fd = MakeSocket(config, kConsoleCommandPort, false, error);
		m_unknown_fd = MakeSocket(config, kConsoleUnknownPort, false, error);
		if (m_video_fd < 0 || m_audio_fd < 0 || m_input_fd < 0 ||
			m_command_fd < 0 || m_unknown_fd < 0)
		{
			close_sockets();
			return false;
		}
		if (::inet_pton(AF_INET, config.gamepad_address.c_str(), &m_gamepad_address.sin_addr) != 1)
		{
			error = "invalid GamePad address";
			close_sockets();
			return false;
		}
		m_gamepad_address.sin_family = AF_INET;
		m_stop.store(false);
		m_protocol_ready.store(false);
		m_ready_event.store(false);
		m_link_reset_requested.store(false);
		m_disconnected_event.store(false);
		m_video_resync_event.store(false);
		m_command_packets.store(0);
		m_command_retries.store(0);
		m_command_timeouts.store(0);
		m_uvc_uac_replies.store(0);
		m_input_packets.store(0);
		m_battery_charge_valid.store(false);
		m_battery_charge.store(0);
		m_message_packets.store(0);
		m_video_packets_received.store(0);
		m_audio_packets_received.store(0);
		m_unknown_packets_received.store(0);
		m_video_packets_sent.store(0);
		m_audio_packets_sent.store(0);
		m_command_packets_sent.store(0);
		m_send_errors.store(0);
		m_video_resync_requests.store(0);
		m_uic_reply_seen.store(false);
		m_uvc_uac_reply_seen.store(false);
		m_input_seen.store(false);
		m_waiting_for_streaming.store(true);
		m_session_ready_announced = false;
		m_input_snapshot_valid = false;
		m_waiting_stream_state_valid = false;
		m_last_waiting_for_streaming = true;
		m_last_input_report = {};
		m_next_sequence = 0;
		m_brightness_request_generation.store(0);
		m_brightness_completed_generation = 0;
		m_camera_state = CameraState::Off;
		m_applied_camera = MediaSwitch::Unset;
		m_applied_microphone = MediaSwitch::Unset;
		m_clock_origin = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		m_command_transactions = {{
			{.kind = CommandKind::UicConfig, .query_type = 0,
				.payload = BuildUicConfigQuery(), .next_due = now},
			{.kind = CommandKind::UvcUac, .query_type = 1,
				.payload = BuildUvcUacQuery(), .next_due = now},
			{.kind = CommandKind::LcdBrightness, .query_type = 0,
				.next_due = std::chrono::steady_clock::time_point::max()},
			{.kind = CommandKind::CameraSetup, .query_type = 0,
				.next_due = std::chrono::steady_clock::time_point::max()},
			{.kind = CommandKind::Nfc, .query_type = 0,
				.next_due = std::chrono::steady_clock::time_point::max()},
		}};
		reset_nfc("");
		m_uvc_uac_response.clear();
		const char* ap_clock = std::getenv("DRCD_AP_TSF_CLOCK");
		std::error_code driver_error;
		const auto clock_driver = m_config.interface_name.empty() ? std::filesystem::path{} :
			std::filesystem::canonical(std::filesystem::path("/sys/class/net") /
				m_config.interface_name / "device/driver", driver_error);
		const bool automatic_ap_clock = !ap_clock && !driver_error &&
			clock_driver.filename() == "rtw89_8852be";
		if (automatic_ap_clock || (ap_clock && std::string_view(ap_clock) == "1"))
		{
			if (!open_ap_tsf_clock(error))
			{
				close_sockets();
				return false;
			}
		}
		else
		{
			open_tsf_file();
			if (m_tsf_fd < 0)
				open_tsf_monitor();
		}
		m_thread = std::thread([this]() { run(); });
		m_running.store(true);
		queue_status("DRC protocol transport listening on UDP 50010/50022/50023; media QoS TID 5");
		return true;
	}

	void stop()
	{
		std::lock_guard lifecycle_lock(m_lifecycle_mutex);
		m_stop.store(true);
		if (m_thread.joinable())
			m_thread.join();
		close_sockets();
		m_running.store(false);
		m_protocol_ready.store(false);
		invalidate_motion_calibration();
	}

	MotionCalibration motion_calibration() const
	{
		std::lock_guard lock(m_calibration_mutex);
		return m_motion_calibration;
	}

	void invalidate_motion_calibration()
	{
		std::lock_guard lock(m_calibration_mutex);
		m_motion_calibration = {};
		m_uic_refresh_requested.store(true);
	}

	void notify_link_disconnect()
	{
		m_link_reset_requested.store(true);
		invalidate_motion_calibration();
	}

	bool send(RuntimeChannel channel, std::span<const uint8_t> payload, std::string& error,
		bool* would_block = nullptr)
	{
		if (would_block) *would_block = false;
		if (m_ap_clock && (channel == RuntimeChannel::Audio || channel == RuntimeChannel::Video)
			&& !m_ap_clock->healthy())
		{
			++m_send_errors;
			error = "AP TSF clock unavailable/stale; refusing media with a different clock";
			return false;
		}
		int fd = -1;
		uint16_t port = 0;
		switch (channel)
		{
		case RuntimeChannel::Video: fd = m_video_fd; port = kGamepadVideoPort; break;
		case RuntimeChannel::Audio: fd = m_audio_fd; port = kGamepadAudioPort; break;
		case RuntimeChannel::Command: fd = m_command_fd; port = kGamepadCommandPort; break;
		case RuntimeChannel::Unknown: fd = m_unknown_fd; port = kGamepadUnknownPort; break;
		default: error = "channel is not outbound"; return false;
		}
		if (fd < 0)
		{
			error = "runtime transport is not running";
			return false;
		}
		sockaddr_in destination = m_gamepad_address;
		destination.sin_port = htons(port);
		if (::sendto(fd, payload.data(), payload.size(), 0,
			reinterpret_cast<sockaddr*>(&destination), sizeof(destination)) < 0)
		{
			const int send_errno = errno;
			const bool transient = send_errno == EAGAIN || send_errno == EWOULDBLOCK;
			if (would_block) *would_block = transient;
			++m_send_errors;
			error = std::strerror(send_errno);
			if (!transient) error += " (errno=" + std::to_string(send_errno) + ")";
			return false;
		}
		if (channel == RuntimeChannel::Video) ++m_video_packets_sent;
		else if (channel == RuntimeChannel::Audio) ++m_audio_packets_sent;
		else if (channel == RuntimeChannel::Command) ++m_command_packets_sent;
		return true;
	}

	std::optional<RuntimePacket> receive()
	{
		std::lock_guard lock(m_queue_mutex);
		if (m_packets.empty())
			return std::nullopt;
		RuntimePacket packet = std::move(m_packets.front());
		m_packets.pop_front();
		return packet;
	}

	std::optional<std::string> consume_status_event()
	{
		std::lock_guard lock(m_queue_mutex);
		if (m_status.empty())
			return std::nullopt;
		std::string status = std::move(m_status.front());
		m_status.pop_front();
		return status;
	}

	RuntimeTransportStats stats() const
	{
		return {
			.running = m_running.load(),
			.protocol_ready = m_protocol_ready.load(),
			.waiting_for_streaming = m_waiting_for_streaming.load(),
			.battery_charge_valid = m_battery_charge_valid.load(),
			.battery_charge = m_battery_charge.load(),
			.command_packets_received = m_command_packets.load(),
			.command_retries = m_command_retries.load(),
			.command_timeouts = m_command_timeouts.load(),
			.uvc_uac_replies = m_uvc_uac_replies.load(),
			.input_packets_received = m_input_packets.load(),
			.message_packets_received = m_message_packets.load(),
			.video_packets_received = m_video_packets_received.load(),
			.audio_packets_received = m_audio_packets_received.load(),
			.unknown_packets_received = m_unknown_packets_received.load(),
			.video_packets_sent = m_video_packets_sent.load(),
			.audio_packets_sent = m_audio_packets_sent.load(),
			.command_packets_sent = m_command_packets_sent.load(),
			.send_errors = m_send_errors.load(),
			.video_resync_requests = m_video_resync_requests.load(),
		};
	}

	void set_lcd_brightness(uint8_t level)
	{
		m_requested_brightness.store(static_cast<uint8_t>(std::clamp<int>(level, 1, 5)));
		++m_brightness_request_generation;
	}

	void set_camera_enabled(bool enabled)
	{
		m_requested_camera.store(enabled ? MediaSwitch::On : MediaSwitch::Off);
	}

	void set_microphone_enabled(bool enabled)
	{
		m_requested_microphone.store(enabled ? MediaSwitch::On : MediaSwitch::Off);
	}

	uint32_t request_nfc_scan_locked(uint16_t discovery_timeout_ms)
	{
		m_nfc_requested_timeout = std::clamp<uint16_t>(discovery_timeout_ms, 1000, 60000);
		m_nfc_cancel_generation.store(UINT64_MAX);
		return ++m_nfc_requested_generation;
	}

	std::optional<uint32_t> try_start_nfc_scan(uint16_t discovery_timeout_ms)
	{
		using barista::api::NfcScanState;
		std::lock_guard lock(m_nfc_mutex);
		if (!m_protocol_ready.load() || m_nfc_status.generation != m_nfc_requested_generation.load() ||
			m_nfc_status.state == NfcScanState::Writing || m_nfc_status.state == NfcScanState::Scanning)
			return std::nullopt;
		return request_nfc_scan_locked(discovery_timeout_ms);
	}

	uint32_t start_nfc_scan(uint16_t discovery_timeout_ms)
	{
		std::lock_guard lock(m_nfc_mutex);
		if (m_nfc_status.state == barista::api::NfcScanState::Writing)
			return m_nfc_status.generation;
		return request_nfc_scan_locked(discovery_timeout_ms);
	}

	bool start_nfc_write(uint32_t generation, std::span<const uint8_t> expected, std::span<const uint8_t> desired)
	{
		using barista::api::NfcScanState;
		std::lock_guard lock(m_nfc_mutex);
		if (!m_protocol_ready.load() || generation != m_nfc_requested_generation.load() ||
			generation != m_nfc_status.generation ||
			(m_nfc_status.state != NfcScanState::Found && m_nfc_status.state != NfcScanState::Written) ||
			!m_nfc_status.tag || !std::ranges::equal(m_nfc_status.tag->pages, expected) ||
			!IsAmiiboSave(*m_nfc_status.tag, desired))
			return false;
		m_nfc_queued_write = NfcWrite{*m_nfc_status.tag, {desired.begin(), desired.end()},
			std::chrono::steady_clock::now() + std::chrono::seconds(30)};
		m_nfc_requested_timeout = 5000;
		m_nfc_cancel_generation.store(UINT64_MAX);
		m_nfc_status = {.state = NfcScanState::Writing, .generation = ++m_nfc_requested_generation,
			.message = "Keep the amiibo on the GamePad while saving"};
		return true;
	}

	void cancel_nfc_scan()
	{
		std::lock_guard lock(m_nfc_mutex);
		m_nfc_cancel_generation.store(m_nfc_requested_generation.load());
	}

	void cancel_nfc_scan(uint32_t generation)
	{
		std::lock_guard lock(m_nfc_mutex);
		if (generation == m_nfc_requested_generation.load())
			m_nfc_cancel_generation.store(generation);
	}

	barista::api::NfcScanStatus nfc_scan() const
	{
		std::lock_guard lock(m_nfc_mutex);
		return m_nfc_status;
	}

	uint32_t timestamp_us() const
	{
		if (m_ap_clock)
			return m_ap_clock->timestamp();
		if (m_tsf_fd >= 0)
		{
			uint64_t tsf = 0;
			if (::pread(m_tsf_fd, &tsf, sizeof(tsf), 0) == sizeof(tsf))
				return static_cast<uint32_t>(tsf);
		}
		// Publish/read the hardware value and its host time as one sample.
		// Independent atomics can combine values from two different packets.
		std::lock_guard clock_lock(m_clock_mutex);
		if (const auto tsf = m_monitor_clock.Timestamp(SteadyMicroseconds()))
			return *tsf;
		using namespace std::chrono;
		return static_cast<uint32_t>(duration_cast<microseconds>(steady_clock::now() - m_clock_origin).count());
	}

	void report_status(std::string status) { queue_status(std::move(status)); }

	bool consume_ready_event() { return !m_link_reset_requested.load() && m_ready_event.exchange(false); }
	bool consume_disconnected_event() { return m_disconnected_event.exchange(false); }
	bool consume_video_resync_event() { return m_video_resync_event.exchange(false); }

private:
	void run()
	{
		using namespace std::chrono;
		auto last_protocol_packet = steady_clock::time_point{};
		auto next_clock_sample = steady_clock::now();
		auto next_clock_report = steady_clock::now();
		bool clock_failure_reported = false;
		while (!m_stop.load())
		{
			if (m_ap_clock && steady_clock::now() >= next_clock_sample)
			{
				const bool healthy = m_ap_clock->update();
				if (!healthy && !clock_failure_reported)
					queue_status("AP TSF register sample failed; media paused (no RX-clock fallback)");
				else if (healthy && clock_failure_reported)
					queue_status("AP TSF register sampling recovered");
				clock_failure_reported = !healthy;
				next_clock_sample = steady_clock::now() + milliseconds(100);
			}
			std::array<pollfd, 7> fds{{
				{m_tsf_monitor_fd, POLLIN, 0},
				{m_message_fd, POLLIN, 0},
				{m_video_fd, POLLIN, 0},
				{m_audio_fd, POLLIN, 0},
				{m_input_fd, POLLIN, 0},
				{m_command_fd, POLLIN, 0},
				{m_unknown_fd, POLLIN, 0},
			}};
			if (::poll(fds.data(), fds.size(), 100) > 0)
			{
				for (const auto& pfd : fds)
				{
					if ((pfd.revents & POLLIN) == 0)
						continue;
					if (pfd.fd == m_tsf_monitor_fd)
					{
						drain_tsf_monitor();
						continue;
					}
					RuntimeChannel channel = RuntimeChannel::Command;
					if (pfd.fd == m_message_fd) channel = RuntimeChannel::Message;
					else if (pfd.fd == m_video_fd) channel = RuntimeChannel::Video;
					else if (pfd.fd == m_audio_fd) channel = RuntimeChannel::Audio;
					else if (pfd.fd == m_input_fd) channel = RuntimeChannel::Input;
					else if (pfd.fd == m_unknown_fd) channel = RuntimeChannel::Unknown;
					if (receive_one(pfd.fd, channel))
					{
						last_protocol_packet = steady_clock::now();
					}
				}
			}

			const auto now = steady_clock::now();
#ifdef BARISTA_EXPERIMENTAL_MONITOR_CLOCK
			if (m_tsf_monitor_fd >= 0 && now >= next_clock_report)
			{
				std::lock_guard clock_lock(m_clock_mutex);
				const auto age = m_monitor_clock.SampleAgeUs(SteadyMicroseconds());
				queue_status("Monitor clock estimator: samples=" + std::to_string(m_monitor_clock.Accepted()) +
					" rejected=" + std::to_string(m_monitor_clock.Rejected()) +
					" sample_age_us=" + std::to_string(age) +
					" correction_us=" + std::to_string(m_monitor_clock.CorrectionUs()) +
					" state=" + (age < 0 ? "waiting" : age > 1000000 ? "holdover" : "tracking"));
				next_clock_report = now + seconds(5);
			}
#endif
			if (m_uic_refresh_requested.exchange(false))
			{
				auto& uic = m_command_transactions[0];
				uic.stage = CommandStage::Idle;
				uic.next_due = now;
				m_uic_reply_seen.store(false);
			}
			service_command(m_command_transactions[0], now, m_uic_reply_seen.load());
			service_command(m_command_transactions[1], now, false);
			service_brightness(now);
			service_media(now);
			service_nfc(now);
			const bool link_lost = m_link_reset_requested.load();
			if (link_lost || (m_protocol_ready.load() && last_protocol_packet != steady_clock::time_point{} &&
				now - last_protocol_packet > seconds(3)))
			{
				// A station may return before the traffic timeout. Require input
				// and a reply to a new UVC/UAC transaction for its ready event.
				last_protocol_packet = {};
				m_protocol_ready.store(false);
				m_ready_event.store(false);
				m_session_ready_announced = false;
				m_input_seen.store(false);
				m_uvc_uac_reply_seen.store(false);
				m_waiting_for_streaming.store(true);
				auto& uvc = m_command_transactions[1];
				uvc.stage = CommandStage::Idle;
				uvc.next_due = now;
				m_camera_state = CameraState::Off;
				reset_nfc("The GamePad disconnected during the NFC scan.");
				if (link_lost)
					m_link_reset_requested.store(false);
				else
				{
					invalidate_motion_calibration();
					m_disconnected_event.store(true);
					queue_status("DRC protocol traffic timed out");
				}
			}
		}
	}

	bool receive_one(int fd, RuntimeChannel channel)
	{
		std::array<uint8_t, 4096> buffer{};
		sockaddr_in source{};
		socklen_t source_size = sizeof(source);
		const ssize_t count = ::recvfrom(fd, buffer.data(), buffer.size(), 0,
			reinterpret_cast<sockaddr*>(&source), &source_size);
		if (count <= 0)
			return false;
		if (source.sin_addr.s_addr != m_gamepad_address.sin_addr.s_addr)
			return false;

		std::vector<uint8_t> payload(buffer.begin(), buffer.begin() + count);
		if (channel == RuntimeChannel::Command)
		{
			if (!handle_command(payload))
				return false;
			++m_command_packets;
		}
		else if (channel == RuntimeChannel::Input)
		{
			if (payload.size() != 128)
				return false;
			++m_input_packets;
			m_nfc_input_status.store(payload[barista::drh::kInputNfcStatusOffset] & 0x0f);
			monitor_input(payload);
		}
		else if (channel == RuntimeChannel::Message)
		{
			++m_message_packets;
			if (payload.size() == 4 && payload[0] == 1 && payload[1] == 0 &&
				payload[2] == 0 && payload[3] == 0)
			{
				m_video_resync_event.store(true);
				const uint64_t count = ++m_video_resync_requests;
				if (count == 1 || count % 100 == 0)
					queue_status("GamePad video IDR resync requests: " + std::to_string(count));
			}
		}
		else
		{
			std::atomic_uint64_t* counter = &m_unknown_packets_received;
			const char* name = "unknown-service";
			if (channel == RuntimeChannel::Video)
			{
				counter = &m_video_packets_received;
				name = "video-service";
			}
			else if (channel == RuntimeChannel::Audio)
			{
				counter = &m_audio_packets_received;
				name = "audio-service";
			}
			const uint64_t received = ++*counter;
			if (received == 1)
				queue_status(std::string("GamePad returned first ") + name + " packet (" +
					std::to_string(payload.size()) + " bytes)");
		}

		{
			std::lock_guard lock(m_queue_mutex);
			if (m_packets.size() >= 1024)
				m_packets.pop_front();
			m_packets.push_back({channel, std::move(payload)});
		}
		mark_protocol_ready(channel);
		return true;
	}

	bool handle_command(const std::vector<uint8_t>& packet)
	{
		if (packet.size() < kCommandHeaderSize)
			return false;
		const uint16_t type = ReadLe16(packet.data());
		const uint16_t query_type = ReadLe16(packet.data() + 2);
		const uint16_t payload_size = ReadLe16(packet.data() + 4);
		const uint16_t sequence = ReadLe16(packet.data() + 6);
		if (type > 3 || query_type > 2 || packet.size() != kCommandHeaderSize + payload_size)
			return false;
		if (type == 2)
		{
			const auto ack = BuildCommand(3, query_type, sequence, {});
			std::string error;
			if (!send(RuntimeChannel::Command, ack, error))
				queue_status("Command reply-ack send failed: " + error);
		}

		CommandTransaction* transaction = find_command_transaction(query_type, sequence);
		if (transaction == nullptr)
		{
			queue_status("Command rx " + std::string(CommandPacketTypeName(type)) +
				" query=" + std::string(CommandQueryTypeName(query_type)) +
				" seq=" + std::to_string(sequence) + " ignored (not outstanding)");
			return true;
		}

		const auto now = std::chrono::steady_clock::now();
		const auto latency = std::chrono::duration_cast<std::chrono::milliseconds>(
			now - transaction->last_sent).count();
		if (type == 1)
		{
			if (payload_size != 0)
			{
				queue_status("Command query-ack query=" +
					std::string(CommandQueryTypeName(query_type)) + " seq=" +
					std::to_string(sequence) + " rejected: non-empty payload");
				return true;
			}
			transaction->stage = CommandStage::AwaitingReply;
			queue_status("Command rx query-ack query=" +
				std::string(CommandQueryTypeName(query_type)) + " seq=" +
				std::to_string(sequence) + " latency_ms=" + std::to_string(latency));
		}
		else if (type == 2)
		{
			std::string reason;
			const std::span<const uint8_t> response(packet.data() + kCommandHeaderSize,
				payload_size);
			if (transaction->kind == CommandKind::Nfc)
			{
				transaction->stage = CommandStage::Idle;
				transaction->next_due = std::chrono::steady_clock::time_point::max();
				m_nfc_step_sent = false;
				barista::drh::NfcReply reply;
				if (!barista::drh::ParseNfcReply(response, reply, reason))
				{
					queue_status("NFC reply seq=" + std::to_string(sequence) + " rejected: " + reason);
					finish_nfc(barista::api::NfcScanState::Failed, 0, "The GamePad sent an unexpected NFC reply.");
					return true;
				}
				handle_nfc_reply(reply, now);
				return true;
			}
			if (!ValidateCommandReply(transaction->kind, response, reason))
			{
				queue_status("Command reply query=" +
					std::string(CommandQueryTypeName(query_type)) + " seq=" +
					std::to_string(sequence) + " rejected: " + reason);
				return true;
			}

			queue_status("Command rx reply query=" +
				std::string(CommandQueryTypeName(query_type)) + " seq=" +
				std::to_string(sequence) + " payload=" + std::to_string(payload_size) +
				" latency_ms=" + std::to_string(latency) + " retry=" +
				std::to_string(transaction->attempts - 1));
			transaction->stage = CommandStage::Idle;
			transaction->next_due = now + kCommandTimeout;
			if (transaction->kind == CommandKind::UicConfig)
			{
				// The generic header (12 bytes) and UIC firmware version
				// (4 bytes) precede the EEPROM. Retain only sensor coefficients.
				const auto calibration = ReadMotionCalibration(response.subspan(16));
				{
					std::lock_guard lock(m_calibration_mutex);
					if (!m_uic_refresh_requested.load())
						m_motion_calibration = calibration;
				}
				if (!m_uic_reply_seen.exchange(true))
					queue_status("UIC configuration synchronized");
			}
			else if (transaction->kind == CommandKind::UvcUac)
			{
				m_uvc_uac_response.assign(response.begin(), response.end());
				SynchronizeUvcUacRequest(transaction->payload, response, m_applied_microphone,
					m_applied_camera);
				++m_uvc_uac_replies;
				if (!m_uvc_uac_reply_seen.exchange(true))
					queue_status("UVC/UAC keepalive synchronized; media may start");
				maybe_mark_session_ready();
			}
			else if (transaction->kind == CommandKind::CameraSetup)
			{
				if (m_camera_state == CameraState::Reading)
				{
					m_camera_state = CameraState::Writing;
					transaction->payload = BuildCameraWriteCommand();
					transaction->next_due = now;
				}
				else if (m_camera_state == CameraState::Writing)
				{
					m_camera_state = CameraState::On;
					transaction->next_due = std::chrono::steady_clock::time_point::max();
				}
			}
			else if (transaction->kind == CommandKind::LcdBrightness)
			{
				m_brightness_completed_generation = transaction->generation;
				queue_status("GamePad LCD brightness set to level " +
					std::to_string(transaction->payload.back()));
			}
		}
		return true;
	}

	CommandTransaction* find_command_transaction(uint16_t query_type, uint16_t sequence)
	{
		for (auto& transaction : m_command_transactions)
		{
			if (transaction.query_type == query_type && transaction.sequence == sequence &&
				transaction.stage != CommandStage::Idle)
				return &transaction;
		}
		return nullptr;
	}

	void send_command_attempt(CommandTransaction& transaction,
		std::chrono::steady_clock::time_point now)
	{
		if (transaction.stage == CommandStage::Idle)
		{
			transaction.sequence = m_next_sequence++;
			transaction.attempts = 0;
			transaction.first_sent = now;
		}
		++transaction.attempts;
		transaction.stage = CommandStage::AwaitingAck;
		transaction.last_sent = now;
		transaction.next_due = now + kCommandTimeout;
		const auto packet = BuildCommand(0, transaction.query_type, transaction.sequence,
			transaction.payload);
		std::string error;
		if (!send(RuntimeChannel::Command, packet, error) && !error.empty())
			queue_status("DRC command send failed: " + error);
		queue_status("Command tx query=" +
			std::string(CommandQueryTypeName(transaction.query_type)) + " seq=" +
			std::to_string(transaction.sequence) + " payload=" +
			std::to_string(transaction.payload.size()) + " retry=" +
			std::to_string(transaction.attempts - 1));
	}

	void publish_nfc(barista::api::NfcScanStatus status)
	{
		std::lock_guard lock(m_nfc_mutex);
		m_nfc_status = std::move(status);
	}

	void reset_nfc(const std::string& message)
	{
		auto& transaction = m_command_transactions[4];
		transaction.stage = CommandStage::Idle;
		transaction.next_due = std::chrono::steady_clock::time_point::max();
		m_nfc_stage = NfcStage::Idle;
		m_nfc_step_sent = false;
		m_nfc_write.reset();
		std::lock_guard lock(m_nfc_mutex);
		m_nfc_queued_write.reset();
		m_nfc_active_generation = m_nfc_requested_generation.load();
		m_nfc_status = {.state = message.empty() ? barista::api::NfcScanState::Idle : barista::api::NfcScanState::Failed,
			.generation = m_nfc_active_generation, .message = message};
	}

	void send_nfc(NfcStage stage, std::vector<uint8_t> payload, std::chrono::steady_clock::time_point now)
	{
		auto& transaction = m_command_transactions[4];
		m_nfc_stage = stage;
		transaction.payload = std::move(payload);
		transaction.stage = CommandStage::Idle;
		transaction.next_due = now;
		m_nfc_step_sent = false;
	}

	// Records the outcome and powers the reader down; the outcome is published
	// once the shutdown completes (or cannot be sent).
	void finish_nfc(barista::api::NfcScanState state, uint8_t result, std::string message)
	{
		m_nfc_outcome.state = state;
		m_nfc_outcome.result = result;
		m_nfc_outcome.message = std::move(message);
		if (state != barista::api::NfcScanState::Found && state != barista::api::NfcScanState::Written)
			m_nfc_outcome.tag.reset();
		queue_status("NFC scan " + std::string(barista::api::NfcScanStateName(state)) +
			" result=" + std::to_string(result));
		if (m_nfc_stage == NfcStage::ShuttingDown || !m_protocol_ready.load())
		{
			m_nfc_stage = NfcStage::Idle;
			publish_nfc(m_nfc_outcome);
			return;
		}
		send_nfc(NfcStage::ShuttingDown, barista::drh::BuildNfcOperation(barista::drh::NfcOperation::Shutdown),
			std::chrono::steady_clock::now());
	}

	void handle_nfc_reply(const barista::drh::NfcReply& reply, std::chrono::steady_clock::time_point now)
	{
		using barista::api::NfcScanState;
		using barista::drh::NfcOperation;
		switch (m_nfc_stage)
		{
		case NfcStage::Starting:
			// A reader that is already running answers startup with a non-zero
			// result; reading still works, so continue either way.
			if (reply.result != barista::drh::kNfcResultOk)
				queue_status("NFC startup result=" + std::to_string(reply.result));
			send_nfc(NfcStage::RequestingRead,
				barista::drh::BuildNfcReadT2TStart(m_nfc_discovery_ms, 1500, m_nfc_write ? &m_nfc_write->original : nullptr), now);
			break;
		case NfcStage::RequestingRead:
			if (reply.result != barista::drh::kNfcResultOk)
			{
				finish_nfc(NfcScanState::Failed, reply.result, barista::drh::NfcResultMessage(reply.result));
				break;
			}
			m_nfc_stage = NfcStage::Waiting;
			m_nfc_deadline = now + std::chrono::milliseconds(m_nfc_discovery_ms) + std::chrono::seconds(5);
			queue_status("NFC reader waiting for a tag");
			break;
		case NfcStage::Collecting:
		{
			if (reply.result == barista::drh::kNfcResultInvalidState && now < m_nfc_deadline)
			{
				m_nfc_stage = NfcStage::Waiting;
				m_nfc_poll_after = now + std::chrono::milliseconds(50);
				break;
			}
			if (reply.result != barista::drh::kNfcResultOk)
			{
				finish_nfc(!m_nfc_write && reply.result == barista::drh::kNfcResultTimeout ? NfcScanState::NotFound : NfcScanState::Failed,
					reply.result, barista::drh::NfcResultMessage(reply.result));
				break;
			}
			barista::api::NfcTag tag;
			std::string reason;
			if (!barista::drh::ParseNfcReadT2T(reply.body, tag, reason))
			{
				queue_status("NFC read rejected: " + reason);
				finish_nfc(NfcScanState::Failed, reply.result, "The tag data from the GamePad was incomplete.");
				break;
			}
			if (m_nfc_write)
			{
				auto& write = *m_nfc_write;
				if (tag.uid != write.original.uid || tag.version != write.original.version ||
					tag.pages != (write.submitted ? write.desired : write.original.pages))
				{
					finish_nfc(NfcScanState::Failed, 0, write.submitted ? "The amiibo save could not be verified." :
						"The amiibo changed since it was scanned. Scan it again before saving.");
					break;
				}
				if (!write.submitted && tag.pages != write.desired)
				{
					if (m_nfc_cancel_generation.load() == m_nfc_active_generation)
					{
						finish_nfc(NfcScanState::Cancelled, 0, "Save cancelled before writing.");
						break;
					}
					send_nfc(NfcStage::RequestingWrite, BuildNfcWriteT2T(tag, write.desired), now);
					break;
				}
				m_nfc_outcome.tag = std::move(tag);
				finish_nfc(NfcScanState::Written, 0, "Amiibo save verified");
			}
			else
			{
				m_nfc_outcome.tag = std::move(tag);
				finish_nfc(NfcScanState::Found, reply.result, "Tag read");
			}
			break;
		}
		case NfcStage::RequestingWrite:
			if (reply.result != barista::drh::kNfcResultOk)
				finish_nfc(NfcScanState::Failed, reply.result, "The GamePad rejected the amiibo write.");
			else
				m_nfc_stage = NfcStage::WaitingForWrite;
			break;
		case NfcStage::WriteResult:
			if (reply.result == barista::drh::kNfcResultInvalidState && now < m_nfc_deadline)
			{
				m_nfc_stage = NfcStage::WaitingForWrite;
				m_nfc_poll_after = now + std::chrono::milliseconds(50);
			}
			else if (reply.result != barista::drh::kNfcResultOk || reply.body.size() < 7 ||
				!std::equal(m_nfc_write->original.uid.begin(), m_nfc_write->original.uid.end(), reply.body.begin()))
				finish_nfc(NfcScanState::Failed, reply.result, "The GamePad could not confirm writing the selected amiibo.");
			else
				send_nfc(NfcStage::RequestingRead, BuildNfcReadT2TStart(3000, 1500, &m_nfc_write->original), now);
			break;
		case NfcStage::Aborting:
			m_nfc_stage = NfcStage::AbortWait;
			m_nfc_deadline = now + std::chrono::seconds(2);
			break;
		case NfcStage::Draining:
			send_nfc(NfcStage::ShuttingDown, barista::drh::BuildNfcOperation(NfcOperation::Shutdown), now);
			break;
		case NfcStage::ShuttingDown:
			m_nfc_stage = NfcStage::Idle;
			publish_nfc(m_nfc_outcome);
			break;
		default:
			break;
		}
	}

	void service_nfc(std::chrono::steady_clock::time_point now)
	{
		using barista::api::NfcScanState;
		using barista::drh::NfcOperation;
		auto& transaction = m_command_transactions[4];
		const uint32_t requested = m_nfc_requested_generation.load();
		if (m_nfc_stage == NfcStage::Idle && requested != m_nfc_active_generation)
		{
			{
				std::lock_guard lock(m_nfc_mutex);
				m_nfc_active_generation = m_nfc_requested_generation.load();
				m_nfc_discovery_ms = m_nfc_requested_timeout;
				m_nfc_write = std::exchange(m_nfc_queued_write, std::nullopt);
				m_nfc_outcome = {.state = m_nfc_write ? NfcScanState::Writing : NfcScanState::Scanning,
					.generation = m_nfc_active_generation,
					.message = m_nfc_write ? "Keep the amiibo on the GamePad while saving" : "Hold an amiibo against the GamePad"};
				m_nfc_status = m_nfc_outcome;
			}
			m_nfc_aborted_operation = NfcOperation::ReadT2T;
			m_nfc_poll_after = now;
			if (!m_protocol_ready.load())
			{
				finish_nfc(NfcScanState::Failed, 0, "Connect the GamePad before scanning.");
				return;
			}
			queue_status("NFC scan " + std::to_string(requested) + " starting");
			send_nfc(NfcStage::Starting, barista::drh::BuildNfcStartup(), now);
		}
		if (m_nfc_stage == NfcStage::Idle)
			return;

		const bool cancel = m_nfc_cancel_generation.load() == m_nfc_active_generation;
		if (cancel && (!m_nfc_write || !m_nfc_write->submitted) &&
			(m_nfc_stage == NfcStage::Starting || m_nfc_stage == NfcStage::RequestingRead ||
			 m_nfc_stage == NfcStage::Waiting || m_nfc_stage == NfcStage::RequestingWrite) &&
			transaction.stage == CommandStage::Idle)
		{
			m_nfc_outcome.state = NfcScanState::Cancelled;
			m_nfc_outcome.message = "Scan cancelled";
			send_nfc(NfcStage::Aborting, barista::drh::BuildNfcOperation(NfcOperation::Abort), now);
		}

		if (m_nfc_stage == NfcStage::Waiting || m_nfc_stage == NfcStage::WaitingForWrite)
		{
			const bool writing = m_nfc_stage == NfcStage::WaitingForWrite;
			if (now >= m_nfc_deadline)
			{
				m_nfc_aborted_operation = writing ? NfcOperation::ResultCheck : NfcOperation::ReadT2T;
				m_nfc_outcome.state = m_nfc_write ? NfcScanState::Failed : NfcScanState::NotFound;
				m_nfc_outcome.message = m_nfc_write ? "The GamePad timed out before the save could be verified." :
					barista::drh::NfcResultMessage(barista::drh::kNfcResultTimeout);
				send_nfc(NfcStage::Aborting, barista::drh::BuildNfcOperation(NfcOperation::Abort), now);
			}
			else if (now >= m_nfc_poll_after && (m_nfc_input_status.load() & barista::drh::kNfcStatusCommandDone) != 0)
				send_nfc(writing ? NfcStage::WriteResult : NfcStage::Collecting,
					BuildNfcOperation(writing ? NfcOperation::ResultCheck : NfcOperation::ReadT2T), now);
			return;
		}
		if (m_nfc_stage == NfcStage::AbortWait)
		{
			// The aborted read still has to be collected before the reader
			// accepts a shutdown.
			if ((m_nfc_input_status.load() & barista::drh::kNfcStatusCommandDone) != 0 || now >= m_nfc_deadline)
			{
				send_nfc(NfcStage::Draining, barista::drh::BuildNfcOperation(m_nfc_aborted_operation), now);
			}
			return;
		}

		// A step whose query exhausted its retries returns to Idle unanswered.
		if (transaction.stage == CommandStage::Idle && m_nfc_step_sent && now < transaction.next_due)
		{
			const bool shutting_down = m_nfc_stage == NfcStage::ShuttingDown;
			m_nfc_step_sent = false;
			if (shutting_down)
			{
				m_nfc_stage = NfcStage::Idle;
				publish_nfc(m_nfc_outcome);
			}
			else
				finish_nfc(NfcScanState::Failed, 0, "The GamePad didn't answer the NFC request.");
			return;
		}
		// A lost ack must not cause a second physical write. Collect the result
		// of the original command and verify its pages even if the ack was lost.
		if (m_nfc_stage == NfcStage::RequestingWrite && transaction.stage != CommandStage::Idle && now >= transaction.next_due)
		{
			transaction.stage = CommandStage::Idle;
			transaction.next_due = std::chrono::steady_clock::time_point::max();
			m_nfc_stage = NfcStage::WaitingForWrite;
			return;
		}
		if (transaction.stage == CommandStage::Idle && now >= transaction.next_due)
		{
			if (m_nfc_stage == NfcStage::RequestingWrite)
			{
				if (now >= m_nfc_write->commit_deadline)
				{
					finish_nfc(NfcScanState::Failed, 0, "The save timed out before writing to the amiibo.");
					return;
				}
				m_nfc_write->submitted = true;
				m_nfc_deadline = now + std::chrono::seconds(12);
			}
			m_nfc_step_sent = true;
		}
		service_command(transaction, now, false);
	}

	void service_brightness(std::chrono::steady_clock::time_point now)
	{
		const uint64_t requested = m_brightness_request_generation.load();
		if (requested == 0 || requested == m_brightness_completed_generation)
			return;
		CommandTransaction& transaction = m_command_transactions[2];
		if (transaction.stage == CommandStage::Idle && transaction.generation != requested)
		{
			transaction.generation = requested;
			transaction.payload = BuildLcdBrightnessCommand(m_requested_brightness.load());
			transaction.next_due = now;
		}
		service_command(transaction, now, false);
	}

	// Runs the camera start-up commands and keeps the UVC/UAC request in step
	// with the camera and microphone switches.
	void service_media(std::chrono::steady_clock::time_point now)
	{
		const MediaSwitch camera = m_requested_camera.load();
		CommandTransaction& setup = m_command_transactions[3];
		if (camera == MediaSwitch::On && m_camera_state == CameraState::Off && m_uvc_uac_reply_seen.load())
		{
			m_camera_state = CameraState::Reading;
			setup.payload = BuildCameraReadCommand();
			setup.stage = CommandStage::Idle;
			setup.next_due = now;
			queue_status("GamePad camera: starting");
		}
		else if (camera != MediaSwitch::On && m_camera_state != CameraState::Off)
		{
			m_camera_state = CameraState::Off;
			setup.stage = CommandStage::Idle;
			setup.next_due = std::chrono::steady_clock::time_point::max();
		}
		if (m_camera_state == CameraState::Reading || m_camera_state == CameraState::Writing)
			service_command(setup, now, false);

		const MediaSwitch applied_camera = m_camera_state == CameraState::On ? MediaSwitch::On :
			camera == MediaSwitch::Unset ? MediaSwitch::Unset : MediaSwitch::Off;
		const MediaSwitch microphone = m_requested_microphone.load();
		if (applied_camera == m_applied_camera && microphone == m_applied_microphone)
			return;
		if (applied_camera != m_applied_camera)
			queue_status(applied_camera == MediaSwitch::On ? "GamePad camera: on" : "GamePad camera: off");
		if (microphone != m_applied_microphone)
			queue_status(microphone == MediaSwitch::On ? "GamePad microphone: on" : "GamePad microphone: off");
		m_applied_camera = applied_camera;
		m_applied_microphone = microphone;
		CommandTransaction& uvc = m_command_transactions[1];
		if (!m_uvc_uac_response.empty())
			SynchronizeUvcUacRequest(uvc.payload, m_uvc_uac_response, microphone, applied_camera);
		if (uvc.stage == CommandStage::Idle)
			uvc.next_due = now;
	}

	void service_command(CommandTransaction& transaction,
		std::chrono::steady_clock::time_point now, bool completed_permanently)
	{
		if (completed_permanently)
			return;
		if (transaction.stage == CommandStage::Idle)
		{
			if (now >= transaction.next_due)
				send_command_attempt(transaction, now);
			return;
		}
		if (now < transaction.next_due)
			return;
		if (transaction.attempts >= kCommandMaxAttempts)
		{
			++m_command_timeouts;
			queue_status("Command timeout query=" +
				std::string(CommandQueryTypeName(transaction.query_type)) + " seq=" +
				std::to_string(transaction.sequence) + " attempts=" +
				std::to_string(transaction.attempts));
			transaction.stage = CommandStage::Idle;
			transaction.next_due = now + kCommandTimeout;
			return;
		}
		++m_command_retries;
		send_command_attempt(transaction, now);
	}

	void mark_protocol_ready(RuntimeChannel channel)
	{
		if (!m_protocol_ready.exchange(true))
			queue_status(channel == RuntimeChannel::Input
				? "DRC protocol active; receiving GamePad input"
				: "DRC protocol traffic active");
		if (channel == RuntimeChannel::Input)
		{
			m_input_seen.store(true);
			maybe_mark_session_ready();
		}
	}

	void maybe_mark_session_ready()
	{
		if (m_session_ready_announced || !m_input_seen.load() || !m_uvc_uac_reply_seen.load())
			return;
		m_session_ready_announced = true;
		m_ready_event.store(true);
		queue_status("DRC session ready: input active and UVC/UAC keepalive synchronized");
	}

	void monitor_input(std::span<const uint8_t> packet)
	{
		const InputSnapshot current = DecodeInput(packet);
		const auto now = std::chrono::steady_clock::now();
		m_waiting_for_streaming.store(current.waiting_for_streaming);
		m_battery_charge.store(current.battery_charge);
		m_battery_charge_valid.store(true);
		if (!m_waiting_stream_state_valid ||
			current.waiting_for_streaming != m_last_waiting_for_streaming)
		{
			queue_status(std::string("GamePad streaming state: ") +
				(current.waiting_for_streaming ? "waiting" : "active"));
			m_last_waiting_for_streaming = current.waiting_for_streaming;
			m_waiting_stream_state_valid = true;
		}
		const bool buttons_changed = !m_input_snapshot_valid ||
			current.buttons != m_last_input_snapshot.buttons;
		bool sticks_changed = !m_input_snapshot_valid;
		if (m_input_snapshot_valid)
		{
			for (size_t i = 0; i < current.sticks.size(); ++i)
			{
				const int delta = static_cast<int>(current.sticks[i]) -
					static_cast<int>(m_last_input_snapshot.sticks[i]);
				if (std::abs(delta) >= kStickLogThreshold)
				{
					sticks_changed = true;
					break;
				}
			}
		}

		if (buttons_changed || (sticks_changed &&
			(now - m_last_input_report >= kStickLogInterval)))
		{
			queue_status(FormatInput(current));
			m_last_input_snapshot = current;
			m_last_input_report = now;
			m_input_snapshot_valid = true;
		}
	}

	void queue_status(std::string value)
	{
		std::lock_guard lock(m_queue_mutex);
		m_status.push_back(std::move(value));
	}

	bool open_ap_tsf_clock(std::string& error)
	{
		const std::filesystem::path device = std::filesystem::path("/sys/class/net") / m_config.interface_name;
		std::error_code ec;
		const auto driver = std::filesystem::canonical(device / "device/driver", ec);
		if (ec || driver.filename() != "rtw89_8852be")
		{
			error = "AP TSF clock option requires verified rtw89_8852be bank 0 port 0";
			return false;
		}
		const auto phy = std::filesystem::canonical(device / "phy80211", ec);
		if (ec)
		{
			error = "cannot resolve AP PHY for TSF register reads";
			return false;
		}
		const auto path = (std::filesystem::path("/sys/kernel/debug/ieee80211") /
			phy.filename() / "rtw89/read_reg").string();
		m_ap_clock = std::make_unique<ApTsfClock>([path]() { return ReadApPortTsf(path); });
		if (!m_ap_clock->update())
		{
			error = "cannot sample AP TSF registers; check root/debugfs access (no fallback)";
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
		if (!m_ap_clock->update())
		{
			error = "AP port-0 TSF is not advancing reliably; refusing clock selection";
			return false;
		}
		queue_status("Media clock: actual RTL8852BE AP TSF bank=0 port=0; "
			"100ms register sampling, no RX-counter offset; do not run register probes concurrently");
		return true;
	}

	void open_tsf_file()
	{
		std::vector<std::string> paths;
		if (const char* override_path = std::getenv("DRCD_TSF_FILE"); override_path && *override_path)
			paths.emplace_back(override_path);
		paths.emplace_back("/sys/class/net/" + m_config.interface_name + "/device/tsf");
		paths.emplace_back("/sys/class/net/" + m_config.interface_name + "/tsf");
		for (const auto& path : paths)
		{
			m_tsf_fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
			if (m_tsf_fd >= 0)
			{
				queue_status("Media clock: hardware Wi-Fi TSF from " + path);
				return;
			}
		}
	}

	void open_tsf_monitor()
	{
		if (m_config.tsf_monitor_interface.empty())
		{
			queue_status("Media clock: transport-relative fallback (hardware Wi-Fi TSF unavailable)");
			return;
		}
		const unsigned int interface_index = ::if_nametoindex(m_config.tsf_monitor_interface.c_str());
		if (interface_index == 0)
		{
			queue_status("Media clock: TSF monitor " + m_config.tsf_monitor_interface +
				" unavailable; using transport-relative fallback");
			return;
		}

		m_tsf_monitor_fd = ::socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK,
			htons(ETH_P_ALL));
		if (m_tsf_monitor_fd < 0)
		{
			queue_status("Media clock: could not open TSF monitor " +
				m_config.tsf_monitor_interface + ": " + std::strerror(errno));
			return;
		}
		const int timestamping = 1;
		if (::setsockopt(m_tsf_monitor_fd, SOL_SOCKET, SO_TIMESTAMPNS,
			&timestamping, sizeof(timestamping)) != 0)
		{
			queue_status("Media clock: could not enable kernel monitor receive timestamps");
			::close(m_tsf_monitor_fd);
			m_tsf_monitor_fd = -1;
			return;
		}
		sockaddr_ll address{};
		address.sll_family = AF_PACKET;
		address.sll_protocol = htons(ETH_P_ALL);
		address.sll_ifindex = static_cast<int>(interface_index);
		if (::bind(m_tsf_monitor_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
		{
			queue_status("Media clock: could not bind TSF monitor " +
				m_config.tsf_monitor_interface + ": " + std::strerror(errno));
			::close(m_tsf_monitor_fd);
			m_tsf_monitor_fd = -1;
			return;
		}
		queue_status("Media clock: waiting for hardware TSF on " +
			m_config.tsf_monitor_interface + "; kernel RX timestamps remove socket queue delay");
#ifdef BARISTA_EXPERIMENTAL_MONITOR_CLOCK
		queue_status("Media clock experiment: least-delay monitor estimator; window=1000ms buckets=100ms downward_slew=1000ppm jump_limit=10000us");
#else
		queue_status("Media clock: latest monitor sample (baseline)");
#endif
	}

	void drain_tsf_monitor()
	{
		std::array<uint8_t, 8192> packet{};
		for (;;)
		{
			alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(timespec))> control{};
			iovec buffer{packet.data(), packet.size()};
			msghdr message{};
			message.msg_iov = &buffer;
			message.msg_iovlen = 1;
			message.msg_control = control.data();
			message.msg_controllen = control.size();
			const ssize_t size = ::recvmsg(m_tsf_monitor_fd, &message, 0);
			if (size < 0)
			{
				if (errno == EINTR)
					continue;
				break;
			}
			if (size == 0)
				break;
			if (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC))
				continue;
			std::optional<int64_t> receivedNs;
			for (auto* header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
			{
				if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_TIMESTAMPNS &&
					header->cmsg_len >= CMSG_LEN(sizeof(timespec)))
				{
					timespec received{};
					std::memcpy(&received, CMSG_DATA(header), sizeof(received));
					receivedNs = int64_t(received.tv_sec) * 1000000000 + received.tv_nsec;
				}
			}
			if (!receivedNs) continue;
			const auto steadyBefore = SteadyMicroseconds();
			const auto realtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
			const auto steadyAfter = SteadyMicroseconds();
			if (steadyAfter - steadyBefore > 100) continue;
			const auto sampledAt = MonitorTsfSampleTime(
				steadyBefore + (steadyAfter - steadyBefore) / 2, realtimeNs, *receivedNs);
			if (!sampledAt) continue;
			const auto tsf = ReadRadiotapTsf(
				std::span<const uint8_t>(packet.data(), static_cast<size_t>(size)));
			if (!tsf.has_value())
				continue;
			bool first_sample;
			{
				std::lock_guard clock_lock(m_clock_mutex);
				first_sample = !m_monitor_clock.Initialized();
				if (!m_monitor_clock.Update(*tsf, *sampledAt))
					continue;
			}
			if (first_sample)
				queue_status("Media clock synchronized to hardware TSF=" + std::to_string(*tsf));
		}
	}

	void close_sockets()
	{
		for (int* fd : {&m_message_fd, &m_video_fd, &m_audio_fd, &m_input_fd,
			&m_command_fd, &m_unknown_fd})
		{
			if (*fd >= 0)
				::close(*fd);
			*fd = -1;
		}
		if (m_tsf_fd >= 0)
			::close(m_tsf_fd);
		m_tsf_fd = -1;
		if (m_tsf_monitor_fd >= 0)
			::close(m_tsf_monitor_fd);
		m_tsf_monitor_fd = -1;
		m_ap_clock.reset();
		std::lock_guard clock_lock(m_clock_mutex);
		m_monitor_clock = {};
	}

	RuntimeTransportConfig m_config;
	sockaddr_in m_gamepad_address{};
	int m_message_fd = -1;
	int m_input_fd = -1;
	int m_command_fd = -1;
	int m_video_fd = -1;
	int m_audio_fd = -1;
	int m_unknown_fd = -1;
	int m_tsf_fd = -1;
	int m_tsf_monitor_fd = -1;
	std::unique_ptr<ApTsfClock> m_ap_clock;
	mutable std::mutex m_clock_mutex;
#ifdef BARISTA_EXPERIMENTAL_MONITOR_CLOCK
	MonitorTsfEstimator m_monitor_clock;
#else
	MonitorTsfClock m_monitor_clock;
#endif
	std::mutex m_lifecycle_mutex;
	std::thread m_thread;
	std::atomic_bool m_stop{false};
	std::atomic_bool m_running{false};
	std::atomic_bool m_protocol_ready{false};
	std::atomic_bool m_ready_event{false};
	std::atomic_bool m_link_reset_requested{false};
	std::atomic_bool m_disconnected_event{false};
	std::atomic_bool m_video_resync_event{false};
	std::atomic_uint64_t m_command_packets{0};
	std::atomic_uint64_t m_command_retries{0};
	std::atomic_uint64_t m_command_timeouts{0};
	std::atomic_uint64_t m_uvc_uac_replies{0};
	std::atomic_uint64_t m_input_packets{0};
	std::atomic_uint64_t m_message_packets{0};
	std::atomic_uint64_t m_video_packets_received{0};
	std::atomic_uint64_t m_audio_packets_received{0};
	std::atomic_uint64_t m_unknown_packets_received{0};
	std::atomic_uint64_t m_video_packets_sent{0};
	std::atomic_uint64_t m_audio_packets_sent{0};
	std::atomic_uint64_t m_command_packets_sent{0};
	std::atomic_uint64_t m_send_errors{0};
	std::atomic_uint64_t m_video_resync_requests{0};
	std::atomic_bool m_uic_reply_seen{false};
	std::atomic_bool m_uvc_uac_reply_seen{false};
	std::atomic_bool m_input_seen{false};
	std::atomic_bool m_battery_charge_valid{false};
	std::atomic_uint8_t m_battery_charge{0};
	std::atomic_bool m_waiting_for_streaming{true};
	bool m_session_ready_announced = false;
	bool m_input_snapshot_valid = false;
	bool m_waiting_stream_state_valid = false;
	bool m_last_waiting_for_streaming = true;
	InputSnapshot m_last_input_snapshot{};
	std::chrono::steady_clock::time_point m_last_input_report{};
	std::chrono::steady_clock::time_point m_clock_origin{};
	uint16_t m_next_sequence = 0;
	std::array<CommandTransaction, 5> m_command_transactions{};
	// NFC scan, driven by service_nfc() on the worker thread.
	NfcStage m_nfc_stage = NfcStage::Idle;
	bool m_nfc_step_sent = false;
	uint16_t m_nfc_discovery_ms = 0;
	uint32_t m_nfc_active_generation = 0;
	std::chrono::steady_clock::time_point m_nfc_deadline{};
	barista::api::NfcScanStatus m_nfc_outcome;
	std::optional<NfcWrite> m_nfc_write;
	std::optional<NfcWrite> m_nfc_queued_write; // protected by m_nfc_mutex
	std::chrono::steady_clock::time_point m_nfc_poll_after{};
	NfcOperation m_nfc_aborted_operation = NfcOperation::ReadT2T;
	std::atomic_uint32_t m_nfc_requested_generation{0};
	std::atomic_uint64_t m_nfc_cancel_generation{UINT64_MAX};
	uint16_t m_nfc_requested_timeout = 15000; // protected by m_nfc_mutex
	std::atomic_uint8_t m_nfc_input_status{0};
	mutable std::mutex m_nfc_mutex;
	barista::api::NfcScanStatus m_nfc_status;
	enum class CameraState
	{
		Off,
		Reading,
		Writing,
		On,
	};
	CameraState m_camera_state = CameraState::Off;
	std::atomic<MediaSwitch> m_requested_camera{MediaSwitch::Unset};
	std::atomic<MediaSwitch> m_requested_microphone{MediaSwitch::Unset};
	MediaSwitch m_applied_camera = MediaSwitch::Unset;
	MediaSwitch m_applied_microphone = MediaSwitch::Unset;
	std::atomic_uint8_t m_requested_brightness{3};
	std::atomic_uint64_t m_brightness_request_generation{0};
	uint64_t m_brightness_completed_generation = 0;
	mutable std::mutex m_calibration_mutex;
	MotionCalibration m_motion_calibration;
	std::atomic_bool m_uic_refresh_requested{false};
	std::vector<uint8_t> m_uvc_uac_response;
	mutable std::mutex m_queue_mutex;
	std::deque<RuntimePacket> m_packets;
	std::deque<std::string> m_status;
};

RuntimeTransport::RuntimeTransport() : m_impl(std::make_unique<Impl>()) {}
RuntimeTransport::~RuntimeTransport() = default;
bool RuntimeTransport::start(const RuntimeTransportConfig& config, std::string& error) { return m_impl->start(config, error); }
void RuntimeTransport::stop() { m_impl->stop(); }
bool RuntimeTransport::send(RuntimeChannel channel, std::span<const uint8_t> payload,
	std::string& error, bool* would_block) { return m_impl->send(channel, payload, error, would_block); }
std::optional<RuntimePacket> RuntimeTransport::receive() { return m_impl->receive(); }
std::optional<std::string> RuntimeTransport::consume_status_event() { return m_impl->consume_status_event(); }
bool RuntimeTransport::consume_ready_event() { return m_impl->consume_ready_event(); }
bool RuntimeTransport::consume_disconnected_event() { return m_impl->consume_disconnected_event(); }
bool RuntimeTransport::consume_video_resync_event() { return m_impl->consume_video_resync_event(); }
RuntimeTransportStats RuntimeTransport::stats() const { return m_impl->stats(); }
MotionCalibration RuntimeTransport::motion_calibration() const { return m_impl->motion_calibration(); }
void RuntimeTransport::notify_link_disconnect() { m_impl->notify_link_disconnect(); }
void RuntimeTransport::report_status(std::string status) { m_impl->report_status(std::move(status)); }
void RuntimeTransport::set_lcd_brightness(uint8_t level) { m_impl->set_lcd_brightness(level); }
void RuntimeTransport::set_camera_enabled(bool enabled) { m_impl->set_camera_enabled(enabled); }
void RuntimeTransport::set_microphone_enabled(bool enabled) { m_impl->set_microphone_enabled(enabled); }
uint32_t RuntimeTransport::start_nfc_scan(uint16_t discovery_timeout_ms) { return m_impl->start_nfc_scan(discovery_timeout_ms); }
std::optional<uint32_t> RuntimeTransport::try_start_nfc_scan(uint16_t timeout) { return m_impl->try_start_nfc_scan(timeout); }
bool RuntimeTransport::start_nfc_write(uint32_t generation, std::span<const uint8_t> expected, std::span<const uint8_t> desired)
{
	return m_impl->start_nfc_write(generation, expected, desired);
}
void RuntimeTransport::cancel_nfc_scan() { m_impl->cancel_nfc_scan(); }
void RuntimeTransport::cancel_nfc_scan(uint32_t generation) { m_impl->cancel_nfc_scan(generation); }
barista::api::NfcScanStatus RuntimeTransport::nfc_scan() const { return m_impl->nfc_scan(); }
uint32_t RuntimeTransport::timestamp_us() const { return m_impl->timestamp_us(); }
}
