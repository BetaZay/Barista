#include "api/app_hook_wire.h"
#include "api/nfc_reader.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace
{
using namespace barista::api;
using namespace barista::api::mug;

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

class FakeReader final : public NfcReader
{
    NfcScanStatus status;
public:
    std::atomic<uint32_t> cancelled{0};
    std::atomic<bool> hold{false};
    std::atomic<bool> submittedWrite{false};
    std::optional<uint32_t> try_start_nfc_scan(uint16_t timeout) override
    {
        if (timeout != 1000) return std::nullopt;
        ++status.generation;
        status.state = hold ? NfcScanState::Scanning : NfcScanState::Found;
        status.tag.emplace().pages.assign(Ntag215Bytes, 0x21);
        return status.generation;
    }
    bool start_nfc_write(uint32_t generation, std::span<const uint8_t> expected,
        std::span<const uint8_t> desired) override
    {
        if (generation != status.generation || !std::ranges::equal(expected, status.tag->pages)) return false;
        ++status.generation;
        status.state = submittedWrite ? NfcScanState::Writing : NfcScanState::Written;
        status.tag->pages.assign(desired.begin(), desired.end());
        return true;
    }
    void cancel_nfc_scan(uint32_t generation) override
    {
        if (generation != status.generation) return;
        if (submittedWrite && status.state == NfcScanState::Writing)
        {
            status.state = NfcScanState::Written;
            return;
        }
        status.state = NfcScanState::Cancelled;
        cancelled = generation;
    }
    NfcScanStatus nfc_scan() const override { return status; }
};

class Peer
{
    int fd;
public:
    explicit Peer(const std::string& path) : fd(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0))
    {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        expect(fd >= 0 && connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "NFC connect");
    }
    ~Peer() { close(fd); }
    void packet(Type type, uint32_t id, std::span<const uint8_t> data, uint32_t offset = 0) const
    {
        std::vector<uint8_t> packet(16 + data.size());
        put(packet.data(), 0x3147554d);
        put(packet.data() + 4, type);
        put(packet.data() + 8, id);
        put(packet.data() + 12, offset);
        std::copy(data.begin(), data.end(), packet.begin() + 16);
        expect(send(fd, packet.data(), packet.size(), MSG_NOSIGNAL) == ssize_t(packet.size()), "NFC send");
    }
    bool readable(int timeout) const
    {
        pollfd readable{fd, POLLIN, 0};
        return poll(&readable, 1, timeout) > 0;
    }
    std::vector<uint8_t> receive(Type type, uint32_t id) const
    {
        expect(readable(1000), "NFC reply timeout");
        std::vector<uint8_t> packet(16 + Chunk);
        auto size = recv(fd, packet.data(), packet.size(), 0);
        expect(size >= 16 && get(packet.data()) == 0x3147554d && get(packet.data() + 4) == type &&
            get(packet.data() + 8) == id && get(packet.data() + 12) == 0, "NFC reply header");
        return {packet.begin() + 16, packet.begin() + size};
    }
    void negotiate() const
    {
        packet(Active, MotionCapability, std::array<uint8_t, 1>{1}, NfcCapability);
        auto caps = receive(NfcCapabilities, 0);
        expect(caps.size() == 4 && get(caps.data()) == 3u, "NFC read and write advertised");
    }
    void result(uint32_t id, NfcOutcome outcome, uint32_t generation, std::span<const uint8_t> pages = {}) const
    {
        const auto data = receive(NfcReply, id);
        expect(data.size() == 8 + pages.size() && get(data.data()) == static_cast<uint32_t>(outcome) &&
            get(data.data() + 4) == generation && std::ranges::equal(std::span(data).subspan(8), pages),
            "NFC outcome, generation or verified pages");
    }
};
}

void test_app_hook_nfc(const std::string& path)
{
    FakeReader reader;
    AppHook server(reader);
    std::string error;
    expect(server.start(path, error), "NFC server start");
    const auto disconnected = [&] {
        for (unsigned i = 0; i != 200 && server.connected(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        expect(!server.connected(), "NFC peer disconnected");
    };
    std::array<uint8_t, 4> timeout;
    put(timeout.data(), 1000);
    std::array<uint8_t, 4 + 2 * Ntag215Bytes> write;
    auto expected = std::span(write).subspan(4, Ntag215Bytes);
    auto desired = std::span(write).subspan(4 + Ntag215Bytes);
    std::ranges::fill(expected, 0x21);
    std::ranges::fill(desired, 0x22);
    {
        Peer peer(path);
        peer.packet(Active, MotionCapability, std::array<uint8_t, 1>{1});
        expect(!peer.readable(75), "legacy heartbeat receives no NFC records");
        peer.negotiate();
        peer.packet(Active, MotionCapability, std::array<uint8_t, 1>{1}, NfcCapability);
        peer.packet(NfcScan, 11, timeout);
        peer.result(11, NfcOutcome::Found, 1, expected);
        put(write.data(), 2);
        peer.packet(NfcWrite, 12, write);
        peer.result(12, NfcOutcome::Failed, 0);
        put(write.data(), 1);
        peer.packet(NfcWrite, 13, write);
        peer.result(13, NfcOutcome::Written, 2, desired);
        put(write.data(), 2);
        std::ranges::copy(desired, expected.begin());
        desired[24]++;
        reader.submittedWrite = true;
        peer.packet(NfcWrite, 14, write);
        peer.packet(NfcCancel, 14, {});
        peer.result(14, NfcOutcome::Written, 3, desired);
    }
    disconnected();
    {
        Peer peer(path);
        peer.negotiate();
        put(write.data(), 3);
        std::ranges::copy(desired, expected.begin());
        peer.packet(NfcWrite, 21, write);
        peer.result(21, NfcOutcome::Failed, 0);
        reader.hold = true;
        peer.packet(NfcScan, 22, timeout);
        peer.packet(NfcCancel, 28, {});
        peer.packet(NfcScan, 23, timeout);
        peer.result(23, NfcOutcome::Busy, 0);
        expect(reader.cancelled == 0, "unrelated request cancellation");
        peer.packet(NfcCancel, 22, {});
        peer.result(22, NfcOutcome::Cancelled, 4);
        expect(reader.cancelled == 4, "cancel scoped to requested generation");
        peer.packet(NfcScan, 24, timeout);
        peer.packet(NfcScan, 25, timeout);
        peer.result(25, NfcOutcome::Busy, 0);
    }
    disconnected();
    server.stop();
    expect(reader.cancelled == 5, "disconnect cancels socket's own NFC operation");
}
