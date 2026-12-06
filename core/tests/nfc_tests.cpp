// NFC: protocol encoding plus a loopback GamePad that answers the transport's
// NFC commands the way the real reader does.
#include "api/nfc.h"
#include "drh/nfc_protocol.h"
#include "drh/runtime_transport.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>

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

uint16_t read_le16(const uint8_t* data) { return static_cast<uint16_t>(data[0] | data[1] << 8); }

std::vector<uint8_t> command_packet(uint16_t type, uint16_t query, uint16_t sequence, const std::vector<uint8_t>& payload = {})
{
	std::vector<uint8_t> packet(8 + payload.size());
	auto put = [&](size_t at, uint16_t value) { packet[at] = static_cast<uint8_t>(value); packet[at + 1] = static_cast<uint8_t>(value >> 8); };
	put(0, type); put(2, query); put(4, static_cast<uint16_t>(payload.size())); put(6, sequence);
	std::copy(payload.begin(), payload.end(), packet.begin() + 8);
	return packet;
}

int bind_udp(const char* address, uint16_t port)
{
	const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
	expect(fd >= 0, "could not create UDP socket");
	const int one = 1;
	(void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	expect(::inet_pton(AF_INET, address, &local.sin_addr) == 1, "bad address");
	expect(::bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0, "could not bind UDP socket");
	return fd;
}

const std::array<uint8_t, 7> kUid{0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
const std::array<uint8_t, 8> kNtagVersion{0, 4, 4, 2, 1, 0, 0x11, 3};

std::vector<uint8_t> amiibo_pages()
{
	std::vector<uint8_t> pages(barista::api::Ntag215Bytes);
	for (size_t i = 0; i < pages.size(); ++i) pages[i] = static_cast<uint8_t>(i * 7 + 3);
	std::copy_n(kUid.begin(), 3, pages.begin());
	std::copy(kUid.begin() + 3, kUid.end(), pages.begin() + 4);
	// Capability container and an amiibo identification block.
	pages[12] = 0xf1; pages[13] = 0x10; pages[14] = 0xff; pages[15] = 0xee;
	const uint8_t id[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02};
	std::copy(std::begin(id), std::end(id), pages.begin() + 84);
	return pages;
}

// A fake GamePad: answers keepalive commands, streams input reports carrying
// the NFC status nibble, and runs the NFC reader.
struct FakeGamePad
{
	int command_fd = bind_udp("127.0.0.2", 50123);
	int input_fd = bind_udp("127.0.0.2", 0);
	uint8_t nfc_status = 0;
	uint8_t read_result = 0;
	bool tag_present = true;
	bool corrupt_write = false;
	bool drop_write_reply = false;
	std::vector<uint8_t> pages = amiibo_pages();
	std::vector<uint8_t> operations; // NFC operations in the order received
	std::vector<uint8_t> read_start_body;

	~FakeGamePad() { ::close(command_fd); ::close(input_fd); }

	void send_input()
	{
		std::array<uint8_t, 128> input{};
		input[5] = 80;
		input[80] = nfc_status;
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_port = htons(50022);
		::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
		(void)::sendto(input_fd, input.data(), input.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
	}

	std::vector<uint8_t> nfc_reply(uint8_t operation, const uint8_t* body)
	{
		std::vector<uint8_t> inner{0x00};
		switch (operation)
		{
		case 0x14:
			read_start_body.assign(body, body + 64);
			nfc_status = tag_present ? 0x01 : 0x00; // the read finishes in the background
			break;
		case 0x15:
		{
			nfc_status = 0;
			inner[0] = read_result;
			std::vector<uint8_t> read(0x3ef);
			read[1] = 0x02;
			read[3] = static_cast<uint8_t>(kUid.size());
			std::copy(kUid.begin(), kUid.end(), read.begin() + 4);
			std::copy(kNtagVersion.begin(), kNtagVersion.end(), read.begin() + 14);
			read[38] = 4;
			for (size_t i = 0; i < barista::drh::kNtag215Ranges.size(); ++i)
			{
				read[39 + i * 2] = barista::drh::kNtag215Ranges[i].first;
				read[40 + i * 2] = barista::drh::kNtag215Ranges[i].last;
			}
			std::copy(pages.begin(), pages.end(), read.begin() + 47);
			read[47 + 0x3a0] = 0x5a;
			inner.insert(inner.end(), read.begin(), read.end());
			break;
		}
		case 0x16:
		{
			expect(std::equal(kUid.begin(), kUid.end(), body + 3), "firmware targets the observed UID");
			expect(std::all_of(body + 10, body + 17, [](uint8_t mask) { return mask == 0xff; }), "UID fully masked");
			expect(std::equal(kNtagVersion.begin(), kNtagVersion.end(), body + 17), "firmware targets the NTAG215 version");
			expect(body[0x3ef] == 1 && body[0x3f0] == 0, "standard GamePad password authentication requested");
			expect(body[29] > 0 && body[29] <= 4, "valid number of write slots");
			for (size_t i = 0; i < body[29]; ++i)
			{
				const auto* slot = body + 30 + 0xf2 * i;
				const unsigned page = slot[0], bytes = slot[1], end = page + bytes / 4;
				expect(bytes && bytes <= 240 && bytes % 4 == 0, "slot length is bytes");
				expect((page >= 4 && end <= 13) || (page >= 32 && end <= 130), "only mutable pages are programmed");
				std::copy_n(slot + 2, bytes, pages.begin() + page * 4);
			}
			if (corrupt_write) pages[132] ^= 0x01;
			nfc_status = 1;
			break;
		}
		case 0x04:
			inner.insert(inner.end(), kUid.begin(), kUid.end());
			nfc_status = 0;
			break;
		case 0x05:
			nfc_status = 0x01; // the aborted read completes
			break;
		default:
			break;
		}
		std::vector<uint8_t> payload{0x7e, 0x01, 0x00, 0x08, 0x00, 0x09, 0x05, 0x10, 0x00, 0x00,
			static_cast<uint8_t>(inner.size() >> 8), static_cast<uint8_t>(inner.size())};
		payload.insert(payload.end(), inner.begin(), inner.end());
		return payload;
	}

	void serve(int timeout_ms)
	{
		send_input();
		pollfd descriptor{command_fd, POLLIN, 0};
		if (::poll(&descriptor, 1, timeout_ms) <= 0)
			return;
		std::array<uint8_t, 2048> request{};
		sockaddr_in console{};
		socklen_t size_of = sizeof(console);
		const ssize_t size = ::recvfrom(command_fd, request.data(), request.size(), 0, reinterpret_cast<sockaddr*>(&console), &size_of);
		if (size < 8 || read_le16(request.data()) != 0)
			return;
		const uint16_t query = read_le16(request.data() + 2);
		const uint16_t sequence = read_le16(request.data() + 6);
		auto send = [&](const std::vector<uint8_t>& packet) {
			(void)::sendto(command_fd, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&console), size_of);
		};
		send(command_packet(1, query, sequence));
		std::vector<uint8_t> payload;
		if (query == 1)
			payload.assign(16, 0);
		else if (request[14] == 0x05 && request[15] == 0x10)
		{
			const int expected = request[20] == 0x16 ? 1024 : 592;
			expect(size == 8 + 12 + expected, "NFC query size matches operation");
			expect((request[18] << 8 | request[19]) == expected, "NFC body size is big-endian");
			operations.push_back(request[20]);
			payload = nfc_reply(request[20], request.data() + 20);
			if (request[20] == 0x16 && drop_write_reply) return;
		}
		else
		{
			payload = {0x7e, 0x01, 0x00, 0x08, 0x00, 0x09, request[14], request[15], 0x00, 0x00};
			if (request[14] == 0x05 && request[15] == 0x06)
			{
				payload.resize(12 + 0x304);
				payload[10] = 0x03; payload[11] = 0x04;
			}
			else
				payload.insert(payload.end(), {0x00, 0x00});
		}
		send(command_packet(2, query, sequence, payload));
	}
};

barista::api::NfcScanStatus run_until_settled(FakeGamePad& pad, barista::drh::RuntimeTransport& transport, uint32_t generation)
{
	using namespace std::chrono;
	const auto deadline = steady_clock::now() + seconds(8);
	while (steady_clock::now() < deadline)
	{
		pad.serve(20);
		const auto status = transport.nfc_scan();
		if (status.generation == generation && status.state != barista::api::NfcScanState::Scanning &&
			status.state != barista::api::NfcScanState::Writing)
			return status;
	}
	return transport.nfc_scan();
}

void test_protocol()
{
	const auto start = barista::drh::BuildNfcReadT2TStart(15000, 1500);
	expect(start.size() == 12 + 592, "read start query size");
	expect(start[6] == 5 && start[7] == 0x10 && start[12] == 0x14, "read start header and operation");
	expect(start[13] == 0x3a && start[14] == 0x98, "discovery timeout is big-endian milliseconds");
	expect(start[37] == 0x00 && start[38] == 0x00 && start[39] == 0x05 && start[40] == 0xdc, "command timeout is big-endian");
	expect(start[41] == 4 && start[42] == 0 && start[43] == 33 && start[48] == 102 && start[49] == 134, "page ranges cover 0-134");
	expect(start[50] == 0, "no password authentication");
	size_t pages = 0;
	for (const auto& range : barista::drh::kNtag215Ranges) pages += range.last - range.first + 1u;
	expect(pages == barista::api::Ntag215Pages, "ranges cover every NTAG215 page exactly");

	barista::drh::NfcReply reply;
	std::string reason;
	const std::vector<uint8_t> bad{0x7e, 0x01, 0, 8, 0, 9, 5, 0x10, 0, 0, 0, 5, 0};
	expect(!barista::drh::ParseNfcReply(bad, reply, reason), "length mismatch rejected");
	const std::vector<uint8_t> good{0x7e, 0x01, 0, 8, 0, 9, 5, 0x10, 0, 0, 0, 1, 0x01};
	expect(barista::drh::ParseNfcReply(good, reply, reason) && reply.result == 1 && reply.body.empty(), "result-only reply");

	barista::api::NfcTag tag;
	tag.pages = amiibo_pages();
	const auto id = barista::api::AmiiboId(tag);
	expect(id && (*id)[7] == 0x02, "amiibo ID read from pages 21-22");
	tag.pages[12] = 0;
	expect(!barista::api::AmiiboId(tag), "non-amiibo tags have no amiibo ID");
	expect(barista::api::HexEncode(std::vector<uint8_t>{0x0a, 0xff}) == "0aff", "hex encode");
	const auto decoded = barista::api::HexDecode("0AfF");
	expect(decoded && decoded->size() == 2 && (*decoded)[1] == 0xff, "hex decode");
	expect(!barista::api::HexDecode("0g"), "invalid hex rejected");
	expect(barista::api::ParseNfcScanState("not-found") == barista::api::NfcScanState::NotFound, "state names round-trip");
}

void test_scan()
{
	FakeGamePad pad;
	barista::drh::RuntimeTransport transport;
	std::string error;
	expect(transport.start({.console_address = "127.0.0.1", .gamepad_address = "127.0.0.2"}, error), "start transport");
	for (int i = 0; i < 10; ++i) pad.serve(20);

	auto lease = transport.try_start_nfc_scan(15000);
	expect(lease.has_value(), "an available reader grants a scan lease");
	auto generation = *lease;
	expect(!transport.try_start_nfc_scan(15000), "a second reader cannot replace a pending scan");
	transport.cancel_nfc_scan(generation - 1);
	auto status = run_until_settled(pad, transport, generation);
	expect(status.state == barista::api::NfcScanState::Found, "a presented amiibo is read");
	expect(pad.operations == std::vector<uint8_t>({0x00, 0x14, 0x15, 0x06}), "startup, read start, read, shutdown");
	expect(pad.read_start_body.size() == 64 && pad.read_start_body[1] == 0x3a && pad.read_start_body[2] == 0x98, "discovery timeout sent");
	expect(status.tag && status.tag->uid == std::vector<uint8_t>(kUid.begin(), kUid.end()), "UID decoded");
	expect(status.tag->pages == amiibo_pages(), "all 540 bytes of pages decoded in order");
	expect(status.tag->version[1] == 0x04 && status.tag->signature[0] == 0x5a, "version and signature decoded");

	auto before = status.tag->pages;
	auto saved = before;
	saved[18]++;
	saved[20] ^= 7;
	saved[32 * 4] ^= 2;
	saved[129 * 4] ^= 4;
	for (unsigned offset : {0u, 8u, 12u, 16u, 19u, 52u, 84u, 96u, 520u, 524u, 532u, 536u})
	{
		auto invalid = saved;
		invalid[offset]++;
		expect(!transport.start_nfc_write(generation, before, invalid), "immutable data rejected before queueing");
	}
	expect(!transport.start_nfc_write(generation - 1, before, saved), "old generation rejected");
	expect(!transport.start_nfc_write(generation, saved, before), "old pages required");
	pad.operations.clear();
	pad.drop_write_reply = true;
	expect(transport.start_nfc_write(generation, before, saved), "write accepted");
	expect(!transport.try_start_nfc_scan(15000), "a scan cannot preempt an accepted save");
	expect(!transport.start_nfc_write(generation, before, saved), "simultaneous write rejected");
	status = run_until_settled(pad, transport, ++generation);
	expect(status.state == barista::api::NfcScanState::Written && status.tag && status.tag->pages == saved, "confirmed complete save");
	expect(pad.operations == std::vector<uint8_t>({0, 0x14, 0x15, 0x16, 4, 0x14, 0x15, 6}), "preflight, single write, result and readback despite dropped reply");
	pad.drop_write_reply = false;

	pad.operations.clear();
	pad.pages[0x100]++;
	expect(transport.start_nfc_write(generation, saved, before), "new save queued");
	status = run_until_settled(pad, transport, ++generation);
	expect(status.state == barista::api::NfcScanState::Failed && !status.tag, "physical image changed since scan");
	expect(std::find(pad.operations.begin(), pad.operations.end(), 0x16) == pad.operations.end(), "stale preimage never reaches hardware write");

	generation = transport.start_nfc_scan(1000);
	status = run_until_settled(pad, transport, generation);
	pad.corrupt_write = true;
	expect(transport.start_nfc_write(generation, status.tag->pages, before), "rescan can start another save");
	status = run_until_settled(pad, transport, ++generation);
	expect(status.state == barista::api::NfcScanState::Failed && !status.tag, "mismatched readback never reports success");

	pad.operations.clear();
	pad.read_result = barista::drh::kNfcResultTimeout;
	generation = transport.start_nfc_scan(15000);
	status = run_until_settled(pad, transport, generation);
	expect(status.state == barista::api::NfcScanState::NotFound && !status.tag, "a reader timeout reports no tag");
	expect(pad.operations.back() == 0x06, "the reader is shut down after a timeout");

	pad.operations.clear();
	pad.read_result = 0;
	pad.tag_present = false;
	generation = transport.start_nfc_scan(15000);
	for (int i = 0; i < 20 && pad.operations.size() < 2; ++i) pad.serve(20);
	transport.cancel_nfc_scan();
	status = run_until_settled(pad, transport, generation);
	expect(status.state == barista::api::NfcScanState::Cancelled, "a scan can be cancelled");
	expect(pad.operations == std::vector<uint8_t>({0x00, 0x14, 0x05, 0x15, 0x06}), "abort, collect, shutdown");
	transport.stop();
}

void test_disconnected()
{
	barista::drh::RuntimeTransport transport;
	std::string error;
	expect(transport.start({.console_address = "127.0.0.1", .gamepad_address = "127.0.0.3"}, error), "start transport");
	const auto generation = transport.start_nfc_scan(5000);
	barista::api::NfcScanStatus status;
	for (int i = 0; i < 100; ++i)
	{
		status = transport.nfc_scan();
		if (status.generation == generation && status.state != barista::api::NfcScanState::Scanning) break;
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	expect(status.state == barista::api::NfcScanState::Failed, "scanning needs a connected GamePad");
	transport.stop();
}
}

int main()
{
	test_protocol();
	test_scan();
	test_disconnected();
	std::cout << "nfc tests passed\n";
	return 0;
}
