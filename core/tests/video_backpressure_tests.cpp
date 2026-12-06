#include "drh/encoder/media_streamer.h"
#include "drh/runtime_transport.h"

#include <arpa/inet.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <span>
#include <thread>
#include <vector>

namespace
{
// Accessed only by the serial video worker until media.stop() joins it.
enum class Stage { FirstP, Retry, BlockP, Blocked, BlockRecovery, CompleteRecovery, ResumeP, HardError };
Stage stage = Stage::FirstP;
std::vector<uint8_t> failed_packet;
unsigned dropped_frames = 0;
bool order_ok = true;

int Fail(int code)
{
	errno = code;
	return -1;
}
}

extern "C" ssize_t __real_sendto(int, const void*, size_t, int, const sockaddr*, socklen_t);
extern "C" ssize_t __wrap_sendto(int fd, const void* data, size_t size, int flags,
	const sockaddr* destination, socklen_t length)
{
	if (destination && destination->sa_family == AF_INET &&
		ntohs(reinterpret_cast<const sockaddr_in*>(destination)->sin_port) == 50120 && size >= 16)
	{
		const std::span packet(static_cast<const uint8_t*>(data), size);
		const bool begin = packet[2] & 0x40;
		const bool end = packet[2] & 0x10;
		const bool idr = std::find(packet.begin() + 8, packet.begin() + 16, 0x80) != packet.begin() + 16;
		switch (stage)
		{
		case Stage::FirstP:
			if (idr || !begin) break;
			failed_packet.assign(packet.begin(), packet.end());
			stage = Stage::Retry;
			return Fail(EAGAIN);
		case Stage::Retry:
			order_ok &= std::ranges::equal(packet, failed_packet);
			stage = Stage::BlockP;
			break;
		case Stage::BlockP:
		case Stage::BlockRecovery:
			if (begin || end) break;
			order_ok &= idr == (stage == Stage::BlockRecovery);
			failed_packet.assign(packet.begin(), packet.end());
			++dropped_frames;
			stage = Stage::Blocked;
			return Fail(EWOULDBLOCK);
		case Stage::Blocked:
			// Refuse this datagram for its entire frame budget. Sending any
			// other datagram is legal only at the beginning of a fresh IDR.
			if (std::ranges::equal(packet, failed_packet)) return Fail(EAGAIN);
			order_ok &= begin && idr && !std::equal(packet.begin()+4, packet.begin()+8, failed_packet.begin()+4);
			stage = dropped_frames == 1 ? Stage::BlockRecovery : Stage::CompleteRecovery;
			break;
		case Stage::CompleteRecovery:
			order_ok &= idr && !begin;
			if (end) stage = Stage::ResumeP;
			break;
		case Stage::ResumeP:
			if (idr) break;
			if (end) stage = Stage::HardError;
			break;
		case Stage::HardError:
			return Fail(EIO);
		}
	}
	return __real_sendto(fd, data, size, flags, destination, length);
}

int main()
{
	using namespace std::chrono_literals;
	char directory[] = "/tmp/barista-video-backpressure-XXXXXX";
	if (!mkdtemp(directory)) return 1;
	setenv("DRCD_MEDIA_DUMP_DIR", directory, 1);
	unsetenv("BARISTA_MUG_SOCKET");
	unsetenv("DRCD_REAL_REPLAY");
	unsetenv("DRCD_ALL_IDR");
	barista::drh::RuntimeTransport transport;
	barista::drh::MediaStreamer media(transport, "", true);
	std::string error;
	unsigned drops_reported = 0;
	bool fatal = false;
	if (transport.start({.console_address = "127.0.0.71", .gamepad_address = "127.0.0.72"}, error) &&
		media.start(error))
	{
		const auto deadline = std::chrono::steady_clock::now() + 8s;
		while (!fatal && std::chrono::steady_clock::now() < deadline)
		{
			while (auto event = transport.consume_status_event())
			{
				if (event->starts_with("Video send backpressure")) ++drops_reported;
				if (event->starts_with("Video send failed")) fatal = true;
			}
			std::this_thread::sleep_for(2ms);
		}
	}
	media.stop();
	transport.stop();
	std::filesystem::remove_all(directory);
	if (!fatal || stage != Stage::HardError || !order_ok || drops_reported != 2)
	{
		std::cerr << "Video backpressure regression: stage=" << static_cast<int>(stage)
			<< " packet order=" << order_ok << " drops reported=" << drops_reported
			<< " fatal=" << fatal << " " << error << '\n';
		return 1;
	}
}
