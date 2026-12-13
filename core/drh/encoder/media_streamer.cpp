#include "drh/encoder/media_streamer.h"
#include "drh/encoder/gamepad_home_menu.h"
#include "drh/encoder/encoder.h"
#include "drh/encoder/x264/encoder.h"
#include "drh/encoder/x264/idr_stage_profile.h"
#include "real_replay.h"
#include "serial_video_sender.h"
#include "format_slot_scheduler.h"
#include "video_packet_schedule.h"

#include "drh/runtime_transport.h"
#include <barista/engine.hpp>
#include "drh/motion_calibration.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <span>
#include <time.h>
#include <vector>

namespace barista::drh
{
namespace
{
bool DefaultEnabled(const char* name)
{
	const char* value = std::getenv(name);
	return !value || std::strcmp(value, "0") != 0;
}

// Guest CPU accounting for the thread executing Encode(). Sample all calls:
// only the returned frame tells us whether the encoder actually emitted an IDR.
int64_t ThreadCpuNs()
{
	timespec ts{};
	if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return -1;
	return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

struct StageTotals
{
	std::array<int64_t, x264::profile::Count> ns{};
	uint64_t n{}, wall{}, cpu{}, codec_ns{};

	void add(uint64_t wall_us, uint64_t cpu_us, const x264::profile::Frame& frame)
	{
		++n; wall += wall_us; cpu += cpu_us;
		codec_ns += frame.end - frame.begin;
		for (size_t i = 0; i < ns.size(); ++i) ns[i] += frame.ns[i] * 20;
	}

	std::string csv() const
	{
		auto out = std::to_string(n) + "," + std::to_string(wall) + "," +
			std::to_string(cpu) + "," + std::to_string(codec_ns / 1000);
		for (auto value : ns) out += "," + std::to_string(value / 1000);
		return out;
	}
};

struct IdrProfile
{
	uint64_t count{}, wall{}, cpu{}, slow_count{}, slow_wall{}, slow_cpu{}, peak_wall{}, peak_cpu{};
	StageTotals stages, slow_stages;

	void record(uint64_t wall_us, uint64_t cpu_us, bool slow)
	{
		++count;
		wall += wall_us;
		cpu += cpu_us;
		if (slow) { ++slow_count; slow_wall += wall_us; slow_cpu += cpu_us; }
		if (wall_us > peak_wall) { peak_wall = wall_us; peak_cpu = cpu_us; }
		const auto& sample = x264::profile::frame;
		if (x264::profile::Enabled() && sample.valid) {
			stages.add(wall_us, cpu_us, sample);
			if (slow) slow_stages.add(wall_us, cpu_us, sample);
		}
	}

	std::string detail() const
	{
		return " idr_profile_n=" + std::to_string(count) +
			" idr_wall_us=" + std::to_string(wall) + " idr_cpu_us=" + std::to_string(cpu) +
			" idr_slow_n=" + std::to_string(slow_count) + " idr_slow_wall_us=" + std::to_string(slow_wall) +
			" idr_slow_cpu_us=" + std::to_string(slow_cpu) + " idr_peak_wall_us=" + std::to_string(peak_wall) +
			" idr_peak_cpu_us=" + std::to_string(peak_cpu) +
			(x264::profile::Enabled() ? " ks_all=" + stages.csv() + " ks_slow=" + slow_stages.csv() : "");
	}
};

constexpr bool VideoInitFlag(bool initialized, bool idr, bool recovery_init)
{
	return !initialized || (recovery_init && idr);
}
static_assert(VideoInitFlag(false, true, false));
static_assert(!VideoInitFlag(true, true, false));
static_assert(VideoInitFlag(true, true, true));
static_assert(!VideoInitFlag(true, false, true));

// The LCD has 854 visible columns, but the DRC H.264 surface is 54 complete
// macroblocks wide.  The GamePad uses a fixed 864x480 decoder configuration
// because SPS/PPS NAL units are not carried in the DRH stream.
constexpr size_t kWidth = DrcVideoWidth;
constexpr size_t kHeight = DrcVideoHeight;
constexpr size_t kRawFrameSize = DrcVideoFrameBytes;
// The real console and Vanilla control captures split raw DRH chunks at 1694
// bytes. Together with the 16-byte VSTRM header, this remains below the
// runtime session's 1800-byte IP MTU and preserves the observed boundaries.
constexpr size_t kMaxVideoPayload = 1694;
constexpr size_t kAudioFramesPerPacket = 416;
constexpr size_t kAudioSamplesPerPacket = kAudioFramesPerPacket * 2;
// Real-console PCM: 416 stereo frames at 48 kHz (1664 bytes per packet).
constexpr auto kAudioPacketPeriod = std::chrono::nanoseconds(
	kAudioFramesPerPacket * 1000000000ULL / 48000);
static_assert(kAudioPacketPeriod.count() == 8666666);
constexpr int kMacroblocksPerChunk = static_cast<int>(DrcVideoMacroblocksPerChunk);
constexpr auto kVideoFramePeriod = std::chrono::microseconds(16683);

void GeneratePattern(std::span<uint8_t> frame, uint64_t frame_number)
{
	// Neutral chroma, eight legal-range gray bars and a moving bright marker.
	std::fill(frame.begin() + kWidth * kHeight, frame.end(), 128);
	const size_t marker = (frame_number * 4) % kWidth;
	for (size_t y = 0; y < kHeight; ++y)
		for (size_t x = 0; x < kWidth; ++x)
			frame[y * kWidth + x] = (x + kWidth - marker) % kWidth < 16
				? 235 : static_cast<uint8_t>(16 + (x * 8 / kWidth) * 28);
}

void GenerateTone(std::span<uint8_t> pcm, uint32_t& phase)
{
	// 440 Hz, approximately -30 dBFS; explicitly serialize stereo s16le.
	for (size_t offset = 0; offset < pcm.size(); offset += 4)
	{
		const int16_t sample = static_cast<int16_t>(1000 * std::sin(
			6.283185307179586 * phase / 48000.0));
		const uint16_t bits = static_cast<uint16_t>(sample);
		pcm[offset] = pcm[offset + 2] = static_cast<uint8_t>(bits);
		pcm[offset + 1] = pcm[offset + 3] = static_cast<uint8_t>(bits >> 8);
		phase = (phase + 440) % 48000;
	}
}

std::string ShellQuote(const std::string& value)
{
	std::string result = "'";
	for (const char ch : value)
		result += ch == '\'' ? "'\\''" : std::string(1, ch);
	return result + "'";
}

bool ReadExact(FILE* pipe, std::span<uint8_t> output)
{
	size_t offset = 0;
	while (offset < output.size())
	{
		const size_t count = std::fread(output.data() + offset, 1, output.size() - offset, pipe);
		if (count == 0)
			return false;
		offset += count;
	}
	return true;
}

std::vector<uint8_t> BuildAudioPacket(std::span<const uint8_t> pcm, uint16_t sequence,
	uint32_t timestamp, bool vibrate = false)
{
	std::vector<uint8_t> packet(8 + pcm.size());
	packet[0] = static_cast<uint8_t>(0x20 | (vibrate ? 0x08 : 0) |
		((sequence >> 8) & 3)); // PCM 48 kHz, stereo, audio data
	packet[1] = static_cast<uint8_t>(sequence);
	packet[2] = static_cast<uint8_t>(pcm.size() >> 8);
	packet[3] = static_cast<uint8_t>(pcm.size());
	packet[4] = static_cast<uint8_t>(timestamp);
	packet[5] = static_cast<uint8_t>(timestamp >> 8);
	packet[6] = static_cast<uint8_t>(timestamp >> 16);
	packet[7] = static_cast<uint8_t>(timestamp >> 24);
	std::copy(pcm.begin(), pcm.end(), packet.begin() + 8);
	return packet;
}

std::vector<uint8_t> BuildVideoFormatPacket(uint32_t timestamp)
{
	std::vector<uint8_t> packet(32);
	packet[0] = 0x04; // video-format packet
	// Match all 2,032 authenticated reference format packets: their outer
	// length field is zero despite the 24-byte body. The remaining outer
	// bytes are constant in that capture; their meaning is not established.
	packet[4] = 0x11;
	packet[5] = 0x11;
	packet[6] = 0x81;
	packet[7] = 0x08;
	packet[8] = static_cast<uint8_t>(timestamp);
	packet[9] = static_cast<uint8_t>(timestamp >> 8);
	packet[10] = static_cast<uint8_t>(timestamp >> 16);
	packet[11] = static_cast<uint8_t>(timestamp >> 24);
	// Reference clock fields: 16000, 16000, 21000, 21000 (little endian).
	// Keep video_format zero and retain the live per-frame timestamp above.
	for (size_t offset : {size_t{12}, size_t{16}})
	{
		packet[offset] = 0x80;
		packet[offset + 1] = 0x3e;
	}
	for (size_t offset : {size_t{20}, size_t{24}})
	{
		packet[offset] = 0x08;
		packet[offset + 1] = 0x52;
	}
	return packet;
}

std::vector<uint8_t> BuildVideoPacket(std::span<const uint8_t> payload, uint16_t sequence,
	uint32_t timestamp, bool init, bool frame_begin, bool chunk_end, bool frame_end, bool idr,
	bool reference_options = false)
{
	std::vector<uint8_t> packet(16 + payload.size());
	packet[0] = static_cast<uint8_t>(0xf0 | ((sequence >> 8) & 3));
	packet[1] = static_cast<uint8_t>(sequence);
	packet[2] = static_cast<uint8_t>(0x08 | (init ? 0x80 : 0) | (frame_begin ? 0x40 : 0) |
		(chunk_end ? 0x20 : 0) | (frame_end ? 0x10 : 0) | ((payload.size() >> 8) & 7));
	packet[3] = static_cast<uint8_t>(payload.size());
	packet[4] = static_cast<uint8_t>(timestamp >> 24);
	packet[5] = static_cast<uint8_t>(timestamp >> 16);
	packet[6] = static_cast<uint8_t>(timestamp >> 8);
	packet[7] = static_cast<uint8_t>(timestamp);
	packet[8] = 0x83; // force decoding
	packet[9] = 0x85;
	packet[10] = 6; // macroblock rows per chunk
	size_t option = 11;
	if (idr)
		packet[option++] = 0x80;
	packet[option++] = 0x82;
	packet[option] = 0; // 59.94 Hz
	if (reference_options)
	{
		// Same options, in the order observed in authenticated console traffic.
		std::fill(packet.begin() + 8, packet.begin() + 16, 0);
		option = 8;
		if (idr)
			packet[option++] = 0x80;
		packet[option++] = 0x82;
		packet[option++] = 0;
		packet[option++] = 0x83;
		packet[option++] = 0x85;
		packet[option] = 6;
	}
	std::copy(payload.begin(), payload.end(), packet.begin() + 16);
	return packet;
}

void StampVideoFrame(uint32_t timestamp, std::vector<uint8_t>& format,
	std::vector<std::vector<uint8_t>>& packets)
{
	for (unsigned byte = 0; byte < 4; ++byte)
	{
		format[8 + byte] = static_cast<uint8_t>(timestamp >> (8 * byte));
		for (auto& packet : packets)
			packet[4 + byte] = static_cast<uint8_t>(timestamp >> (8 * (3 - byte)));
	}
}

std::vector<uint8_t> ReconstructIdr(const std::vector<std::vector<uint8_t>>& chunks)
{
	static constexpr std::array<uint8_t, 4> kStartCode{0x00, 0x00, 0x00, 0x01};
	static constexpr std::array<uint8_t, 11> kGamepadSps{
		0x67, 0x64, 0x00, 0x20, 0xac, 0x2b, 0x40, 0x6c, 0x1e, 0xf3, 0x68,
	};
	static constexpr std::array<uint8_t, 5> kGamepadPps{0x68, 0xee, 0x06, 0x0c, 0xe8};
	static constexpr std::array<uint8_t, 4> kIdrSliceHeader{0x25, 0xb8, 0x04, 0xff};

	std::vector<uint8_t> result;
	auto append = [&result](auto bytes) { result.insert(result.end(), bytes.begin(), bytes.end()); };
	append(kStartCode);
	append(kGamepadSps);
	append(kStartCode);
	append(kGamepadPps);
	append(kStartCode);
	append(kIdrSliceHeader);

	// Emulation-prevention bytes are inserted over the complete slice, including
	// chunk boundaries.  The transmitted DRH chunks themselves remain unescaped.
	int zero_count = 0;
	for (const auto& chunk : chunks)
	{
		for (const uint8_t byte : chunk)
		{
			if (zero_count >= 2 && byte <= 3)
			{
				result.push_back(3);
				zero_count = 0;
			}
			result.push_back(byte);
			zero_count = byte == 0 ? zero_count + 1 : 0;
		}
	}
	return result;
}

bool WriteBinaryFile(const std::filesystem::path& path, std::span<const uint8_t> bytes)
{
	std::ofstream output(path, std::ios::binary | std::ios::trunc);
	output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	return output.good();
}
}

MediaStreamer::MediaStreamer(barista::drh::RuntimeTransport& transport, std::string path,
	bool black_frames)
	: m_transport(transport), m_path(std::move(path)), m_black_frames(black_frames),
	  m_home_menu_enabled(DefaultEnabled("BARISTA_HOME_MENU")),
	  m_home_menu(std::make_unique<GamepadHomeMenu>())
{
	const char* configured_sound = std::getenv("BARISTA_HOME_MENU_SOUND");
	const std::filesystem::path sound_path = configured_sound && *configured_sound
		? configured_sound : BARISTA_HOME_MENU_SOUND;
	std::ifstream input(sound_path, std::ios::binary);
	std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),
		std::istreambuf_iterator<char>());
	if (bytes.size() % 4 == 0)
	{
		m_home_menu_sound.reserve(bytes.size() / 2);
		for (size_t offset = 0; offset < bytes.size(); offset += 2)
		{
			const uint16_t sample = static_cast<uint16_t>(bytes[offset]) |
				(static_cast<uint16_t>(bytes[offset + 1]) << 8);
			m_home_menu_sound.push_back(static_cast<int16_t>(sample));
		}
		m_home_menu_sound_cursor = m_home_menu_sound.size();
	}
}

MediaStreamer::~MediaStreamer() { stop(); }

bool MediaStreamer::reencode_replay(std::istream& input, std::ostream& output, std::string& error)
{
	auto encoder = x264::CreateEncoder(x264::OptionsFromEnvironment());
	if (!encoder || !encoder->IsValid()) { error = "replay encoder initialization failed"; return false; }
	std::vector<uint8_t> frame(kRawFrameSize);
	while (input.peek() != std::char_traits<char>::eof())
	{
		const int requested = input.get();
		if ((requested != 0 && requested != 1) || !input.read(reinterpret_cast<char*>(frame.data()), frame.size()))
		{ error = "truncated/invalid offline frame"; return false; }
		auto encoded = encoder->Encode(frame, requested == 1, error);
		if (!encoded || encoded->idr != bool(requested))
		{ if (error.empty()) error = "offline encoder changed frame type"; return false; }
		for (const auto& chunk : encoded->chunks)
		{
			const uint32_t size = chunk.bytes.size();
			const char header[]{char(size), char(size>>8), char(size>>16), char(size>>24)};
			output.write(header, sizeof(header));
			output.write(reinterpret_cast<const char*>(chunk.bytes.data()), size);
		}
		output.flush();
		if (!output) { error = "offline output failed"; return false; }
	}
	return true;
}

bool MediaStreamer::start(std::string& error)
{
	// A send/scheduler failure leaves joinable workers and the SDK
	// server behind. Reap them before starting a fresh IDR session.
	if (m_stop.load()) stop();
	if (m_running.exchange(true))
		return true;
	const char* media_socket = std::getenv("BARISTA_MUG_SOCKET");
	const bool external_media = media_socket && *media_socket;
	const char* replay_path = std::getenv("DRCD_REAL_REPLAY");
	if (replay_path && *replay_path)
	{
		if (!m_black_frames || external_media || !m_path.empty())
		{
			m_running.store(false);
			error = "DRCD_REAL_REPLAY requires --black without app or file input";
			return false;
		}
		try
		{
			auto replay = RealReplay::Load(replay_path);
			m_stop.store(false);
			m_transport.report_status("Real-console replay: encoded bytes/boundaries/relative timing preserved; fresh timestamps and sequences; no encoder");
			m_transport.report_status("Replay recovery policy: requests counted; next captured IDR handles recovery, no synthetic IDRs inserted");
			m_video_thread = std::thread([this, replay = std::move(replay)] {
				using namespace std::chrono;
				uint16_t video_seq = 0, audio_seq = 0;
				uint64_t loops = 0;
				while (!m_stop.load())
				{
					const auto origin = steady_clock::now();
					const uint32_t base = m_transport.timestamp_us() + replay.video_offset - 6250u;
					for (const auto& record : replay.packets)
					{
						const auto deadline = origin + microseconds(record.offset);
						while (!m_stop.load() && steady_clock::now() < deadline)
							std::this_thread::sleep_until(std::min(deadline, steady_clock::now() + milliseconds(2)));
						if (m_stop.load()) break;
						if (steady_clock::now() - deadline > milliseconds(20))
						{
							m_transport.report_status("Replay aborted: scheduler more than 20ms late; refusing catch-up burst");
							m_stop.store(true); break;
						}
						auto packet = record.data;
						const bool video = record.kind == 0;
						const size_t pos = record.kind == 1 ? 8 : 4;
						const uint32_t old_stamp = video ? (uint32_t(packet[4]) << 24) | (uint32_t(packet[5]) << 16) |
							(uint32_t(packet[6]) << 8) | packet[7] : RealReplay::LE(packet.data()+pos);
						const uint32_t stamp = base + (old_stamp - replay.video_stamp);
						for (size_t j=0; j<4; ++j) packet[pos+j] = static_cast<uint8_t>(stamp >> (video ? 24-8*j : 8*j));
						if (record.kind != 1)
						{
							auto& seq = video ? video_seq : audio_seq;
							packet[0] = (packet[0] & 0xfc) | ((seq >> 8) & 3);
							packet[1] = seq & 255; seq = (seq+1) & 1023;
						}
						std::string send_error;
						if (!m_transport.send(video ? barista::drh::RuntimeChannel::Video : barista::drh::RuntimeChannel::Audio, packet, send_error))
						{
							m_transport.report_status("Replay aborted: " + send_error);
							m_stop.store(true); break;
						}
					}
					m_transport.report_status("Replay loop=" + std::to_string(++loops) + " recovery_requests=" +
						std::to_string(m_transport.stats().video_resync_requests));
					// Loop seam is deliberately an IDR restart, not part of the original timing.
					std::this_thread::sleep_for(milliseconds(17));
				}
				m_running.store(false);
			});
			return true;
		}
		catch (const std::exception& ex)
		{
			m_running.store(false); error = ex.what(); return false;
		}
	}
	if (external_media && (!m_path.empty() || m_black_frames))
	{
		m_running.store(false);
		error = "BARISTA_MUG_SOCKET cannot be combined with file/black test modes";
		return false;
	}
	if (!external_media && !m_black_frames && !std::filesystem::is_regular_file(m_path))
	{
		m_running.store(false);
		error = "media file does not exist: " + m_path;
		return false;
	}
	m_encoder = x264::CreateEncoder(x264::OptionsFromEnvironment());
	if (!m_encoder || !m_encoder->IsValid())
	{
		m_encoder.reset();
		m_running.store(false);
		error = "could not initialize DRC x264 encoder";
		return false;
	}
	m_stop.store(false);
	m_audio_packets.store(0);
	if (external_media)
	{
		m_bridge = std::make_unique<barista::Engine>(m_transport);
		// The desktop service supplies a fixed-size surface, not a competing
		// media client. Keep Qt/image decoding outside the streaming engine.
		if (const char* idle_path = std::getenv("BARISTA_IDLE_I420"))
		{
			std::ifstream idle_file(idle_path, std::ios::binary);
			std::vector<uint8_t> idle(barista::api::FrameBytes);
			if (!idle_file.read(reinterpret_cast<char*>(idle.data()), idle.size()) ||
				idle_file.peek() != std::char_traits<char>::eof() || !m_bridge->set_idle_frame(idle))
			{
				error = "could not load Barista idle screen (expected 864x480 I420)";
				m_bridge.reset(); m_encoder.reset(); m_running.store(false);
				return false;
			}
		}
		if (!m_bridge->start(media_socket, error))
		{
			m_bridge.reset(); m_encoder.reset(); m_running.store(false);
			return false;
		}
		m_transport.report_status("libbarista listening at " + std::string(media_socket));
	}
	const char* generated = std::getenv("DRCD_GENERATED_AV");
	m_generated_pattern = m_black_frames && generated && std::strcmp(generated, "1") == 0;
	if (m_generated_pattern)
		m_transport.report_status("Generated A/V: moving grayscale pattern and quiet 440Hz tone; no FFmpeg");
	m_video_thread = std::thread([this] { video_loop(); });
	if (m_bridge)
		m_input_thread = std::thread([this] { input_loop(); });
	if (!m_black_frames || m_generated_pattern || m_bridge)
		m_audio_thread = std::thread([this] { audio_loop(); });
	return true;
}

void MediaStreamer::stop()
{
	m_stop.store(true);
	if (m_video_thread.joinable()) m_video_thread.join();
	if (m_audio_thread.joinable()) m_audio_thread.join();
	if (m_input_thread.joinable()) m_input_thread.join();
	m_bridge.reset();
	m_encoder.reset();
	m_running.store(false);
}

bool MediaStreamer::protocol_self_test(std::string& error)
{
	std::vector<uint8_t> generated_frame(kRawFrameSize);
	GeneratePattern(generated_frame, 0);
	const auto first_pattern = generated_frame;
	GeneratePattern(generated_frame, 1);
	std::array<uint8_t, 1664> generated_pcm{};
	uint32_t tone_phase = 0;
	GenerateTone(generated_pcm, tone_phase);
	if (generated_frame == first_pattern || generated_frame[0] != 16 ||
		generated_frame[4] != 235 || generated_frame[kWidth * kHeight] != 128 ||
		tone_phase != (416 * 440) % 48000 ||
		std::all_of(generated_pcm.begin(), generated_pcm.end(), [](uint8_t value) { return value == 0; }))
	{
		error = "generated pattern/tone validation failed";
		return false;
	}
	for (size_t offset = 0; offset < generated_pcm.size(); offset += 4)
		if (generated_pcm[offset] != generated_pcm[offset + 2] ||
			generated_pcm[offset + 1] != generated_pcm[offset + 3])
		{
			error = "generated tone stereo validation failed";
			return false;
		}
	auto encoder = x264::CreateEncoder(x264::OptionsFromEnvironment());
	if (!encoder || !encoder->IsValid())
	{
		error = "could not initialize the DRH x264 encoder";
		return false;
	}

	std::vector<uint8_t> frame(kRawFrameSize, 16);
	std::fill(frame.begin() + kWidth * kHeight, frame.end(), 128);
	auto encoded = encoder->Encode(frame, true, error);
	if (!encoded || !encoded->idr)
		return false;
	const auto& chunks = encoded->chunks;
	for (size_t index = 0; index < chunks.size(); ++index)
	{
		if (chunks[index].bytes.empty() ||
			chunks[index].firstMacroblock / kMacroblocksPerChunk != static_cast<int>(index))
		{
			error = "DRH chunk ordering or payload validation failed at chunk " +
				std::to_string(index);
			return false;
		}
	}

	const auto format = BuildVideoFormatPacket(0x12345678);
	const std::vector<uint8_t> expected_format{
		0x04, 0, 0, 0, 0x11, 0x11, 0x81, 0x08,
		0x78, 0x56, 0x34, 0x12, 0x80, 0x3e, 0, 0,
		0x80, 0x3e, 0, 0, 0x08, 0x52, 0, 0,
		0x08, 0x52, 0, 0, 0, 0, 0, 0};
	if (format != expected_format)
	{
		error = "video-format packet layout validation failed";
		return false;
	}

	const auto packet = BuildVideoPacket(chunks[0].bytes, 0x321, 0x12345678,
		true, true, true, false, true);
	if (packet.size() != chunks[0].bytes.size() + 16 || packet[0] != 0xf3 ||
		packet[1] != 0x21 || (packet[2] & 0xe8) != 0xe8 || packet[4] != 0x12 ||
		packet[5] != 0x34 || packet[6] != 0x56 || packet[7] != 0x78 ||
		packet[8] != 0x83 || packet[9] != 0x85 || packet[10] != 6 ||
		packet[11] != 0x80 || packet[12] != 0x82 || packet[13] != 0)
	{
		error = "VSTRM packet layout validation failed";
		return false;
	}
	const std::vector<uint8_t> maximum_payload(kMaxVideoPayload);
	const auto maximum_packet = BuildVideoPacket(maximum_payload, 0x321, 0x12345678,
		true, true, true, false, true);
	if (maximum_packet.size() != 16 + kMaxVideoPayload ||
		(maximum_packet[2] & 7) != (kMaxVideoPayload >> 8) ||
		maximum_packet[3] != (kMaxVideoPayload & 0xff))
	{
		error = "maximum VSTRM payload layout validation failed";
		return false;
	}
	for (const bool test_idr : {false, true})
	{
		const auto baseline = BuildVideoPacket(chunks[0].bytes, 0x321, 0x12345678,
			true, true, true, false, test_idr);
		const auto reference = BuildVideoPacket(chunks[0].bytes, 0x321, 0x12345678,
			true, true, true, false, test_idr, true);
		const std::array<uint8_t, 8> expected = test_idr
			? std::array<uint8_t, 8>{0x80, 0x82, 0, 0x83, 0x85, 6, 0, 0}
			: std::array<uint8_t, 8>{0x82, 0, 0x83, 0x85, 6, 0, 0, 0};
		if (reference.size() != baseline.size() ||
			!std::equal(expected.begin(), expected.end(), reference.begin() + 8) ||
			!std::equal(baseline.begin(), baseline.begin() + 8, reference.begin()) ||
			!std::equal(baseline.begin() + 16, baseline.end(), reference.begin() + 16))
		{
			error = "reference VSTRM option-order validation failed";
			return false;
		}
	}
	const std::vector<uint8_t> pcm(kAudioSamplesPerPacket * sizeof(int16_t));
	// Restamping must touch only timestamps, including across unsigned TSF wrap.
	for (const uint32_t stamp : {0x12345678u, uint32_t(1000u - 6250u)})
	{
		auto stamped_format = format;
		std::vector<std::vector<uint8_t>> stamped_packets{packet, packet};
		StampVideoFrame(stamp, stamped_format, stamped_packets);
		if (stamped_format != BuildVideoFormatPacket(stamp))
		{
			error = "send-time format timestamp mismatch";
			return false;
		}
		for (auto stamped : stamped_packets)
		{
			for (unsigned byte = 0; byte < 4; ++byte)
			{
				if (stamped[4 + byte] != static_cast<uint8_t>(stamp >> (8 * (3 - byte))))
				{
					error = "send-time video timestamp mismatch";
					return false;
				}
				stamped[4 + byte] = packet[4 + byte];
			}
			if (stamped != packet)
			{
				error = "send-time stamping changed video payload or flags";
				return false;
			}
		}
	}
	const auto audio = BuildAudioPacket(pcm, 0x321, 0x12345678);
	if (audio.size() != 1672 || audio[0] != 0x23 || audio[1] != 0x21 ||
		audio[2] != 0x06 || audio[3] != 0x80 || audio[4] != 0x78 ||
		audio[5] != 0x56 || audio[6] != 0x34 || audio[7] != 0x12)
	{
		error = "ASTRM PCM packet layout validation failed";
		return false;
	}
	const auto vibrating_audio = BuildAudioPacket(pcm, 0x321, 0x12345678, true);
	if (vibrating_audio[0] != 0x2b)
	{
		error = "ASTRM vibration flag validation failed";
		return false;
	}

	std::vector<std::vector<uint8_t>> chunk_bytes;
	for (const auto& chunk : chunks)
		chunk_bytes.push_back(chunk.bytes);
	const auto annex_b = ReconstructIdr(chunk_bytes);
	if (annex_b.size() <= 32)
	{
		error = "reconstructed Annex-B IDR is unexpectedly short";
		return false;
	}
	if (const char* dump_path = std::getenv("DRCD_MEDIA_SELF_TEST_DUMP"); dump_path && *dump_path)
	{
		if (!WriteBinaryFile(dump_path, annex_b))
		{
			error = "could not write DRH self-test artifact to " + std::string(dump_path);
			return false;
		}
	}
	return true;
}

void MediaStreamer::video_loop()
{
	FILE* pipe = nullptr;
	if (!m_black_frames && !m_bridge)
	{
		const std::string command = "ffmpeg -nostdin -loglevel error -stream_loop -1 -i " +
			ShellQuote(m_path) +
			" -an -vf scale=864:480,fps=60000/1001 -pix_fmt yuv420p -f rawvideo pipe:1";
		pipe = ::popen(command.c_str(), "r");
		if (!pipe) return;
	}
	std::vector<uint8_t> frame(kRawFrameSize);
	if (m_black_frames || m_bridge)
	{
		std::fill(frame.begin(), frame.begin() + kWidth * kHeight, 16);
		std::fill(frame.begin() + kWidth * kHeight, frame.end(), 128);
	}
	uint16_t sequence = 0;
	uint64_t frame_number = 0;
	uint64_t last_idr_frame = 0;
	bool initialized = false;
	bool force_idr = true;
	bool artifact_dumped = false;
	bool external_active = false;
	bool external_connected = false;
	uint64_t external_idle_revision = 0;
	uint64_t menu_keyframe_revision = 0;
	uint64_t encode_failures = 0;
	uint64_t late_video_starts = 0; // Serial sender only.
	uint64_t backpressure_drops = 0; // Serial sender only.
	bool awaiting_keyframe = false; // Serial sender only.
	std::atomic_bool request_keyframe{false};
	uint64_t interval_encode_us = 0;
	uint64_t interval_encode_max_us = 0;
	uint64_t interval_encoded_frames = 0;
	uint64_t interval_idr_frames = 0;
	uint64_t interval_idr_us = 0;
	uint64_t interval_predicted_frames = 0;
	uint64_t interval_predicted_us = 0;
	uint64_t interval_over_budget = 0;
	uint64_t interval_resync_events = 0;
	uint64_t interval_coalesced_events = 0;
	uint64_t interval_resume_samples = 0;
	uint64_t interval_sample_us = 0;
	std::atomic_uint64_t interval_sent{}, interval_dropped{}, interval_late{};
	std::atomic_uint64_t interval_late_tail{}, interval_long_frame{};
	const char* profile_option = std::getenv("DRCD_PROFILE_IDR");
	const bool profile_idr = profile_option && std::strcmp(profile_option, "1") == 0;
	IdrProfile idr_profile;
	// Covers IDR encoding/delivery, the empty slot, and the first resumed P.
	// This is a host lifecycle, not a claim about the pad's internal state.
	std::mutex recovery_mutex;
	VideoResyncPhases resync_phases(m_transport.stats().video_resync_requests);
	bool recovering = true;
	uint64_t recovery_generation = 0;
	const bool send_time_video = DefaultEnabled("DRCD_SEND_TIME_VIDEO");
	const bool recovery_init = DefaultEnabled("DRCD_IDR_INIT");
	const bool chunk_pacing = DefaultEnabled("DRCD_CHUNK_PACING");
	const char* all_idr_option = std::getenv("DRCD_ALL_IDR");
	const bool all_idr = all_idr_option && std::strcmp(all_idr_option, "1") == 0;
	// Only scheduled refreshes are optional. Startup, requested recovery,
	// source transitions and the format-only slot still use the same path.
	const char* periodic_idr_option = std::getenv("DRCD_PERIODIC_IDR");
	const bool periodic_idr = periodic_idr_option && std::strcmp(periodic_idr_option, "1") == 0;
	const bool sample_after_gap = m_bridge && !all_idr && DefaultEnabled("DRCD_SAMPLE_AFTER_GAP");
	m_transport.report_status(all_idr
		? "Video experiment: every frame independently encoded as IDR; increased encode/radio load expected"
		: periodic_idr ? "Video cadence: IDR after 60 frames without one; requested recovery remains immediate"
		: "Video cadence: no periodic IDR; requested recovery remains immediate");
	m_transport.report_status(chunk_pacing
		? "Video pacing: 0/3/6/9/11ms chunk starts; multi-packet IDR/P chunks spread through 2.5/5/7.5/10/13ms"
		: "Video chunk pacing disabled: whole-frame burst");
	if (chunk_pacing)
		m_transport.report_status("Video chunk deadlines: fixed to the published format slot; late first packets do not shift later chunks");
	m_transport.report_status("Video recovery experiment: IDR / format-only slot / P; reopen requests at resumed P start; DRCD_IDR_PAUSE retired");
	if (m_bridge && !all_idr)
		m_transport.report_status(sample_after_gap ? "Video source: sample after the published recovery gap"
			: "Video source: sample immediately after IDR submission");
	m_transport.report_status(recovery_init
		? "Video recovery experiment: init bit on every IDR packet"
		: "Video recovery: baseline init bit on first session frame only");
	m_transport.report_status(send_time_video
		? "Media sync: format AP TSF-1250us, video 5000us later with identical timestamp; PCM unchanged"
		: "Video timestamp: baseline before encoding and pacing sleep");
	const auto encoder_options = x264::OptionsFromEnvironment();
	m_transport.report_status("DRH native encoder: QP=" + std::to_string(encoder_options.gamepadQp) +
		", chroma QP offset=0, continuous CABAC slice");
	m_transport.report_status("Video encoder experiment: skip unused CAVLC residual serialization; preserve CABAC and reconstruction state");
	m_transport.report_status(encoder_options.disablePlanarPrediction
		? "Video planar prediction: disabled for GamePad compatibility"
		: "Video planar prediction: enabled; GamePad compatibility unverified");
	const bool reference_options = DefaultEnabled("DRCD_REFERENCE_VIDEO_OPTIONS");
	m_transport.report_status(reference_options
		? "Video options: reference console order (IDR / rate / decode / rows)"
		: "Video options: baseline order");
	m_transport.report_status(encoder_options.fastSearch
		? "Video encoder: MiniH264 fast search (preset 9)"
		: "Video encoder: MiniH264 default search (preset 5)");
	m_transport.report_status("Video prediction experiment: P-skip disabled; explicit inter coding and residual analysis retained");
	m_transport.report_status("Video motion experiment: zero motion vectors; explicit same-position inter prediction with residual corrections");
	m_transport.report_status("Video motion search setting: integer-pixel luma motion; fractional search disabled, preset 5 retained");
	m_transport.report_status("Video recovery: requested IDRs; cyclic intra-refresh is not implemented");
	SerialVideoSender sender;
	auto last_status = std::chrono::steady_clock::now();
	auto next_status = last_status + std::chrono::seconds(5);
	FormatSlotScheduler formats(m_stop, [&](std::optional<uint32_t> legacy) -> std::optional<uint32_t> {
		const uint32_t stamp = legacy ? *legacy : FormatVideoTimestamp(m_transport.timestamp_us());
		const auto packet = BuildVideoFormatPacket(stamp);
		std::string send_error;
		bool would_block = false;
		if (!m_transport.send(barista::drh::RuntimeChannel::Audio, packet, send_error, &would_block))
		{
			if (would_block) return std::nullopt;
			throw std::runtime_error("format send failed: " + send_error);
		}
		return stamp;
	}, [&](const std::string& reason) {
		m_stop.store(true);
		m_transport.report_status("Format scheduler failed; stopping media: " + reason);
	});
	m_transport.report_status("DRH encoder v2: finalized CABAC slice, logical six-row chunks, two-byte read-ahead, owned output");
	m_transport.report_status("Video pipeline: independent serial sender; at most one next frame encoding");
	while (!m_stop.load() && (m_black_frames || m_bridge || ReadExact(pipe, frame)))
	{
		const bool after_idr = m_bridge && frame_number == last_idr_frame + 1;
		std::chrono::steady_clock::time_point sample_started;
		if (m_bridge)
		{
			// The next slot is format-only anyway. Give the live source that
			// extra tick to advance, then use the usual one-slot encode budget.
			if (after_idr && sample_after_gap && !formats.WaitForRecoveryGap()) break;
			const bool connected = m_bridge->connected();
			if (connected != external_connected)
			{
				external_connected = connected;
				const auto app = m_bridge->connected_app();
				const std::string desc = app.name.empty() ? "" : (": " + app.name + " (PID " + std::to_string(app.pid) + ")");
				m_transport.report_status(connected ? ("libbarista client connected" + desc) : "libbarista client disconnected");
			}
			bool active = false;
			if (after_idr) sample_started = std::chrono::steady_clock::now();
			m_bridge->read_video(frame, active);
			const uint64_t current_idle_rev = m_bridge->idle_revision();
			if (active != external_active || current_idle_rev != external_idle_revision)
			{
				force_idr = true;
				external_active = active;
				external_idle_revision = current_idle_rev;
				m_transport.report_status(active ? "libbarista source: active" : "libbarista source: idle");
			}
		}
		if (m_generated_pattern)
			GeneratePattern(frame, frame_number);
		const uint64_t current_keyframe_revision = m_home_menu_enabled ? m_home_menu->keyframe_revision() : 0;
		if (current_keyframe_revision != menu_keyframe_revision)
		{
			menu_keyframe_revision = current_keyframe_revision;
			force_idr = true;
		}
		const uint8_t menu_opacity = m_home_menu_enabled ? m_home_menu->opacity() : 0;
		if (menu_opacity != 0)
		{
			const auto stats = m_transport.stats();
			m_home_menu->render(frame, stats.battery_charge_valid, stats.battery_charge,
				menu_opacity);
		}
		uint64_t frame_recovery_generation;
		{
			std::lock_guard lock(recovery_mutex);
			const bool resync_requested = m_transport.consume_video_resync_event();
			interval_resync_events += resync_requested;
			const bool coalesced = resync_requested && recovering;
			interval_coalesced_events += coalesced;
			force_idr = request_keyframe.exchange(false) || all_idr || (periodic_idr && frame_number - last_idr_frame >= 60) ||
				(resync_requested && !coalesced) || force_idr;
			if (force_idr) { recovering = true; ++recovery_generation; }
			frame_recovery_generation = recovery_generation;
		}
		// libdrc timestamps the input before encoding, then transmits the
		// completed frame on the following frame boundary.
		uint32_t timestamp = m_transport.timestamp_us();
		std::string error;
		const auto encode_started = std::chrono::steady_clock::now();
		const int64_t cpu_before = profile_idr ? ThreadCpuNs() : -1;
		auto encoded = m_encoder->Encode(frame, force_idr, error);
		const int64_t cpu_after = profile_idr ? ThreadCpuNs() : -1;
		const uint64_t encode_us = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - encode_started).count();
		interval_encode_us += encode_us;
		interval_encode_max_us = std::max(interval_encode_max_us, encode_us);
		++interval_encoded_frames;
		interval_over_budget += encode_us > static_cast<uint64_t>(kVideoFramePeriod.count());
		if (!encoded)
		{
			++encode_failures;
			if (encode_failures <= 3 || encode_failures % 100 == 0)
				m_transport.report_status("Media encoder rejected frame: " + error);
			force_idr = true;
			std::this_thread::sleep_for(kVideoFramePeriod);
			continue;
		}
		const bool idr = encoded->idr;
		auto chunks = std::move(encoded->chunks);
		if (idr)
		{
			last_idr_frame = frame_number;
			if (!force_idr)
			{
				std::lock_guard lock(recovery_mutex);
				recovering = true;
				frame_recovery_generation = ++recovery_generation;
			}
			++interval_idr_frames;
			interval_idr_us += encode_us;
			if (cpu_before >= 0 && cpu_after >= cpu_before)
				idr_profile.record(encode_us, (cpu_after - cpu_before) / 1000,
					encode_us > static_cast<uint64_t>(kVideoFramePeriod.count()));
		}
		else
		{
			++interval_predicted_frames;
			interval_predicted_us += encode_us;
		}
		auto format = BuildVideoFormatPacket(timestamp);
		std::vector<std::vector<uint8_t>> frame_packets;
		std::vector<std::chrono::microseconds> packet_offsets;
		for (size_t chunk_index = 0; chunk_index < chunks.size(); ++chunk_index)
		{
			auto remaining = std::span<const uint8_t>(chunks[chunk_index].bytes);
			const size_t packet_count = (remaining.size() + kMaxVideoPayload - 1) / kMaxVideoPayload;
			size_t chunk_packet = 0;
			bool first_packet = true;
			while (!remaining.empty())
			{
				const size_t count = std::min(kMaxVideoPayload, remaining.size());
				const bool last_packet = count == remaining.size();
				const auto packet = BuildVideoPacket(remaining.first(count), sequence++, timestamp,
					VideoInitFlag(initialized, idr, recovery_init), chunk_index == 0 && first_packet, last_packet,
					chunk_index + 1 == chunks.size() && last_packet, idr, reference_options);
				sequence &= 0x3ff;
				frame_packets.push_back(packet);
				packet_offsets.push_back(VideoPacketOffset(chunk_index, chunk_packet++, packet_count));
				remaining = remaining.subspan(count);
				first_packet = false;
			}
		}

		const bool dump_frame = !artifact_dumped && idr;
		artifact_dumped |= dump_frame;
		FormatSlotScheduler::Slot slot;
		if (!formats.Reserve(idr, send_time_video ? std::nullopt : std::optional(timestamp), slot))
			break;
		if (m_stop.load()) break;
		if (after_idr && !idr)
		{
			++interval_resume_samples;
			interval_sample_us += std::chrono::duration_cast<std::chrono::microseconds>(
				slot.published - sample_started).count();
		}
		const auto frame_deadline = slot.published +
			(send_time_video ? kFormatVideoLead : std::chrono::microseconds(0));
		timestamp = slot.timestamp;
		StampVideoFrame(timestamp, format, frame_packets);
		if (!sender.Submit([&, chunks = std::move(chunks), format = std::move(format),
			frame_packets = std::move(frame_packets), packet_offsets = std::move(packet_offsets), timestamp, idr, frame_number,
			dump_frame, frame_deadline, frame_recovery_generation, error = std::move(error)]() mutable {
		// Only video runs here. A format for the next frame may already be on
		// the audio socket; all video stays serialized with immutable timestamps.
		std::this_thread::sleep_until(frame_deadline);
		if (m_stop.load())
			return;
		const auto frame_send_started = std::chrono::steady_clock::now();
		const auto late_us = std::chrono::duration_cast<std::chrono::microseconds>(
			frame_send_started - frame_deadline).count();
		if (late_us >= 1000) ++interval_late;
		if (late_us >= 1000 && (++late_video_starts <= 3 || late_video_starts % 120 == 0))
			m_transport.report_status("Video start late by " + std::to_string(late_us) +
				"us; shared format/video timestamp preserved; late_starts=" + std::to_string(late_video_starts));
		// The producer can already have encoded a dependent frame when
		// the preceding send fails. Only a complete IDR restores the chain.
		if (!idr && awaiting_keyframe)
		{
			++interval_dropped;
			return;
		}
		{
			std::lock_guard lock(recovery_mutex);
			// Clear requests from the settling IDR/gap before the resumed P
			// starts. Requests during this P may describe a new failure.
			// An older P cannot reopen a newer recovery generation.
			const bool resumed = !idr && recovering && frame_recovery_generation == recovery_generation;
			if (resumed)
			{
				m_transport.consume_video_resync_event();
				recovering = false;
			}
			resync_phases.StartFrame(idr, resumed, m_transport.stats().video_resync_requests);
		}
		for (size_t packet_index = 0; packet_index < frame_packets.size(); ++packet_index)
		{
			if (chunk_pacing)
			{
				// The format packet already committed this frame's timeline.
				// A late first packet must not add its delay to every later chunk.
				std::this_thread::sleep_until(frame_deadline + packet_offsets[packet_index]);
				if (m_stop.load()) return;
			}
			bool would_block;
			while (!m_transport.send(barista::drh::RuntimeChannel::Video,
				frame_packets[packet_index], error, &would_block))
			{
				if (!would_block)
				{
					m_transport.report_status("Video send failed; stopping media to preserve reference order: " + error);
					m_stop.store(true);
					return;
				}
				// All datagrams share one frame budget. Retry the exact packet
				// without advancing its sequence number or sending the tail.
				if (std::chrono::steady_clock::now() >= frame_send_started + kVideoFramePeriod)
				{
					awaiting_keyframe = true;
					request_keyframe.store(true);
					++interval_dropped;
					if (++backpressure_drops <= 3 || backpressure_drops % 120 == 0)
						m_transport.report_status("Video send backpressure: dropped incomplete frame; requesting IDR; drops=" +
							std::to_string(backpressure_drops));
					return;
				}
				std::this_thread::sleep_for(std::chrono::microseconds(250));
				if (m_stop.load()) return;
			}
		}
		const auto completed = std::chrono::steady_clock::now();
		if (chunk_pacing && !packet_offsets.empty() &&
			completed >= frame_deadline + packet_offsets.back() + std::chrono::milliseconds(1))
			++interval_late_tail;
		// The next format may be sent before this frame's final packet. This
		// measures the host send window, not reception or decoding at the pad.
		if (completed >= frame_deadline + FormatSlotScheduler::Period -
			(send_time_video ? kFormatVideoLead : std::chrono::microseconds(0)))
			++interval_long_frame;
		++interval_sent;
		if (idr) awaiting_keyframe = false;
		if (dump_frame)
		{
			const char* configured_path = std::getenv("DRCD_MEDIA_DUMP_DIR");
			const std::filesystem::path dump_dir = configured_path && *configured_path
				? configured_path : "/tmp/drcd-media-dump";
			std::error_code filesystem_error;
			std::filesystem::create_directories(dump_dir, filesystem_error);
			bool dump_ok = !filesystem_error && WriteBinaryFile(dump_dir / "video-format.bin", format);
			std::vector<std::vector<uint8_t>> chunk_bytes;
			for (size_t index = 0; index < chunks.size(); ++index)
			{
				chunk_bytes.push_back(chunks[index].bytes);
				dump_ok = WriteBinaryFile(dump_dir /
					("chunk-" + std::to_string(index) + ".bin"), chunks[index].bytes) && dump_ok;
			}
			const auto annex_b = ReconstructIdr(chunk_bytes);
			dump_ok = WriteBinaryFile(dump_dir / "first-idr.h264", annex_b) && dump_ok;
			std::vector<uint8_t> datagrams;
			for (const auto& packet : frame_packets)
			{
				datagrams.push_back(static_cast<uint8_t>(packet.size() >> 8));
				datagrams.push_back(static_cast<uint8_t>(packet.size()));
				datagrams.insert(datagrams.end(), packet.begin(), packet.end());
			}
			dump_ok = WriteBinaryFile(dump_dir / "vstrm.datagrams", datagrams) && dump_ok;

			std::ofstream manifest(dump_dir / "manifest.txt", std::ios::trunc);
			manifest << "timestamp=" << timestamp << '\n'
				<< "chunks=" << chunks.size() << '\n'
				<< "datagrams=" << frame_packets.size() << '\n';
			for (size_t index = 0; index < chunks.size(); ++index)
				manifest << "chunk[" << index << "] size=" << chunks[index].bytes.size()
					<< " nal_type=" << chunks[index].nalType
					<< " ref_idc=" << chunks[index].referencePriority
					<< " first_mb=" << chunks[index].firstMacroblock
					<< " last_mb=" << chunks[index].lastMacroblock << '\n';
			dump_ok = manifest.good() && dump_ok;
			m_transport.report_status(dump_ok
				? "Captured first valid five-chunk IDR at " + dump_dir.string()
				: "Failed to capture complete first-IDR diagnostics at " + dump_dir.string());
		}
		if (frame_number == 0)
		{
			std::ostringstream details;
			details << "Media first frame: " << chunks.size() << " DRH chunks, "
				<< frame_packets.size() << " VSTRM packets, timestamp=" << timestamp;
			for (size_t index = 0; index < chunks.size(); ++index)
				details << " c" << index << '=' << chunks[index].bytes.size()
					<< "B/mb" << chunks[index].firstMacroblock << '-' << chunks[index].lastMacroblock;
			details << ", sends OK";
			m_transport.report_status(details.str());
		}
		}))
		{
			m_transport.report_status("Video sender failed; stopping media to preserve reference order");
			m_stop.store(true);
			break;
		}
		initialized = true;
		force_idr = force_idr && !idr;
		++frame_number;
		const auto now = std::chrono::steady_clock::now();
		if (now >= next_status)
		{
			const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(now - last_status).count();
			last_status = now;
			const auto slots = formats.TakeCounts();
			VideoResyncPhases::Counts requests;
			{
				std::lock_guard lock(recovery_mutex);
				requests = resync_phases.TakeCounts();
			}
			std::ostringstream pacing;
			pacing << " interval_us=" << elapsed_us << " video_slots=" << slots.video
				<< " gap_slots=" << slots.gaps << " empty_slots=" << slots.empty
				<< " blocked_formats=" << slots.blocked << " skipped_ticks=" << slots.skipped
				<< " clock_steps=" << slots.clockSteps << " max_clock_step_us=" << slots.maxClockStepUs
				<< " late_tails=" << interval_late_tail.exchange(0) << " crossed_period=" << interval_long_frame.exchange(0)
				<< " sent_frames=" << interval_sent.exchange(0) << " dropped_frames=" << interval_dropped.exchange(0)
				<< " late_starts=" << interval_late.exchange(0)
				<< " resync_settling=" << requests.settling << " resync_resumed=" << requests.resumed
				<< " resync_other=" << requests.other << " resume_samples=" << interval_resume_samples
				<< " resume_sample_avg_us=" << interval_sample_us / std::max<uint64_t>(1, interval_resume_samples);
			interval_resume_samples = interval_sample_us = 0;
			m_transport.report_status("Video encode timing: frames=" + std::to_string(interval_encoded_frames) +
				" qp=" + std::to_string(encoder_options.gamepadQp) +
				" avg_us=" + std::to_string(interval_encode_us / std::max<uint64_t>(1, interval_encoded_frames)) +
				" max_us=" + std::to_string(interval_encode_max_us) +
				" over_budget=" + std::to_string(interval_over_budget) +
				" idr_frames=" + std::to_string(interval_idr_frames) +
				" idr_avg_us=" + std::to_string(interval_idr_us / std::max<uint64_t>(1, interval_idr_frames)) +
				" p_frames=" + std::to_string(interval_predicted_frames) +
				" p_avg_us=" + std::to_string(interval_predicted_us / std::max<uint64_t>(1, interval_predicted_frames)) +
				" resync_events=" + std::to_string(interval_resync_events) +
				" coalesced_events=" + std::to_string(interval_coalesced_events) +
				(profile_idr ? idr_profile.detail() : ""));
			idr_profile = {};
			interval_encode_us = interval_encode_max_us = interval_encoded_frames = 0;
			interval_idr_frames = interval_idr_us = interval_predicted_frames = interval_predicted_us = 0;
			interval_over_budget = interval_resync_events = 0;
			interval_coalesced_events = 0;
			std::cout << "Media stream active: " << frame_number << " video frames, "
				<< m_audio_packets.load() << " audio packets" << std::endl;
			const auto stats = m_transport.stats();
			m_transport.report_status("Media UDP: video=" + std::to_string(stats.video_packets_sent) +
				" audio=" + std::to_string(stats.audio_packets_sent) +
				" command=" + std::to_string(stats.command_packets_sent) +
				" uvc_replies=" + std::to_string(stats.uvc_uac_replies) +
				" command_retries=" + std::to_string(stats.command_retries) +
				" command_timeouts=" + std::to_string(stats.command_timeouts) +
				" pad_streaming=" + (stats.waiting_for_streaming ? "waiting" : "active") +
				" errors=" + std::to_string(stats.send_errors) +
				" resync=" + std::to_string(stats.video_resync_requests) + pacing.str());
			next_status += std::chrono::seconds(5);
		}
	}
	if (!sender.Finish())
	{
		m_transport.report_status("Video sender failed while finishing media");
		m_stop.store(true);
	}
	formats.Finish();
	if (pipe)
		::pclose(pipe);
}

void MediaStreamer::input_loop()
{
    uint64_t keyboard_connection = 0;
	// Input must not wait for the next encoded frame (IDRs can take >60ms).
	m_transport.report_status("libbarista input forwarding: independent 1ms worker");
	while (!m_stop.load())
	{
        if (m_home_menu_enabled)
        {
            const auto connection = m_bridge->connection_revision();
            if (keyboard_connection != connection)
            {
                m_home_menu->cancel_keyboard();
                m_home_menu->take_keyboard_result();
                keyboard_connection = connection;
            }
            // A pending result keeps show_keyboard busy. Deliver native input
            // results and cancellations before accepting a replacement form.
            auto sendKeyboardResult = [&]
            {
                if (auto result = m_home_menu->take_keyboard_result())
                {
                    m_bridge->submit_keyboard_result(*result, keyboard_connection);
                    play_home_menu_sound();
                }
            };
            sendKeyboardResult();
            barista::api::KeyboardCommand command;
            for (unsigned count = 0; count < 16 && m_bridge->read_keyboard_command(command); ++count)
            {
                if (command.connectionRevision != keyboard_connection) continue;
                if (command.cancel)
                {
                    m_home_menu->cancel_keyboard(command.request.id);
                    sendKeyboardResult();
                }
                else if (!m_home_menu->show_keyboard(command.request))
                    m_bridge->submit_keyboard_result({command.request.id, barista::api::KeyboardOutcome::Busy, {}}, keyboard_connection);
                else play_home_menu_sound();
            }
        }
        else
        {
            barista::api::KeyboardCommand command;
            for (unsigned count = 0; count < 16 && m_bridge->read_keyboard_command(command); ++count)
                m_bridge->submit_keyboard_result({command.request.id,
                    command.cancel ? barista::api::KeyboardOutcome::Cancelled : barista::api::KeyboardOutcome::Busy,
                    {}}, command.connectionRevision);
        }
		// Bound the batch so shutdown cannot be starved by incoming traffic.
		for (unsigned count = 0; count < 256; ++count)
		{
			auto packet = m_transport.receive();
			if (!packet) break;
			if (packet->channel == barista::drh::RuntimeChannel::Input)
			{
				if (m_home_menu_enabled)
				{
					auto update = m_home_menu->process_input(packet->payload);
					if (update.brightness)
						m_transport.set_lcd_brightness(*update.brightness);
					if (update.play_sound)
						play_home_menu_sound();
				}
				const auto motion = barista::drh::CalibrateMotion(packet->payload, m_transport.motion_calibration());
				m_bridge->submit_input(packet->payload, motion);
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void MediaStreamer::play_home_menu_sound()
{
	std::lock_guard lock(m_home_menu_sound_mutex);
	if (!m_home_menu_sound.empty())
		m_home_menu_sound_cursor = 0;
}

void MediaStreamer::mix_home_menu_sound(std::span<uint8_t> pcm)
{
	std::lock_guard lock(m_home_menu_sound_mutex);
	for (size_t offset = 0; offset + 1 < pcm.size() &&
		m_home_menu_sound_cursor < m_home_menu_sound.size(); offset += 2)
	{
		const uint16_t bits = static_cast<uint16_t>(pcm[offset]) |
			(static_cast<uint16_t>(pcm[offset + 1]) << 8);
		const int mixed = static_cast<int16_t>(bits) +
			m_home_menu_sound[m_home_menu_sound_cursor++];
		const uint16_t output = static_cast<uint16_t>(static_cast<int16_t>(
			std::clamp(mixed, -32768, 32767)));
		pcm[offset] = static_cast<uint8_t>(output);
		pcm[offset + 1] = static_cast<uint8_t>(output >> 8);
	}
}

void MediaStreamer::audio_loop()
{
	FILE* pipe = nullptr;
	if (!m_generated_pattern && !m_bridge)
	{
		const std::string command = "ffmpeg -nostdin -loglevel error -stream_loop -1 -i " + ShellQuote(m_path) +
			" -vn -ac 2 -ar 48000 -f s16le pipe:1";
		pipe = ::popen(command.c_str(), "r");
		if (!pipe) return;
	}
	std::array<uint8_t, kAudioSamplesPerPacket * sizeof(int16_t)> pcm{};
	uint16_t sequence = 0;
	uint32_t tone_phase = 0;
	const char* reference_audio_option = std::getenv("DRCD_REFERENCE_AUDIO_TIME");
	const uint32_t audio_age_us = reference_audio_option &&
		std::strcmp(reference_audio_option, "1") == 0 ? 10000u : 0u;
	m_transport.report_status("PCM timestamp age: " + std::to_string(audio_age_us) + "us; size/cadence unchanged");
	auto next_packet = std::chrono::steady_clock::now();
	while (!m_stop.load() && (m_generated_pattern || m_bridge || ReadExact(pipe, pcm)))
	{
		if (m_bridge)
			m_bridge->read_pcm(pcm);
		if (m_generated_pattern)
			GenerateTone(pcm, tone_phase);
		mix_home_menu_sound(pcm);
		// FFmpeg startup and reads may block. Do not replay missed audio slots
		// as a burst; schedule from the first available block after a stall.
		next_packet = std::max(next_packet, std::chrono::steady_clock::now());
		std::this_thread::sleep_until(next_packet);
		const bool rumble_enabled = !m_home_menu_enabled || m_home_menu->rumble_enabled();
		const bool requested_rumble = m_bridge && m_bridge->read_rumble();
		const bool menu_rumble = m_home_menu_enabled && m_home_menu->rumble_active();
		const auto packet = BuildAudioPacket(pcm, sequence++,
			m_transport.timestamp_us() - audio_age_us,
			rumble_enabled && (requested_rumble || menu_rumble));
		sequence &= 0x3ff;
		std::string error;
		(void)m_transport.send(barista::drh::RuntimeChannel::Audio, packet, error);
		++m_audio_packets;
		next_packet += kAudioPacketPeriod;
	}
	if (pipe) ::pclose(pipe);
}
}
