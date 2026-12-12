#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include "api/app_hook_windows_discovery.h"
#include "api/app_hook_wire.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
using namespace barista::api;
using namespace barista::api::mug;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Digest = std::array<uint8_t, 32>;
windows::Endpoint endpoint{};

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Socket
{
    SOCKET fd;
    ~Socket() { if (fd != INVALID_SOCKET) closesocket(fd); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    explicit Socket(SOCKET value) : fd(value) {}
};

void sendAll(SOCKET fd, std::span<const uint8_t> bytes)
{
    while (!bytes.empty())
    {
        const int n = send(fd, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0);
        require(n > 0, "test socket write failed");
        bytes = bytes.subspan(n);
    }
}

void receiveAll(SOCKET fd, std::span<uint8_t> bytes)
{
    while (!bytes.empty())
    {
        const int n = recv(fd, reinterpret_cast<char*>(bytes.data()), static_cast<int>(bytes.size()), 0);
        require(n > 0, "test socket read failed");
        bytes = bytes.subspan(n);
    }
}

Digest proof(std::string_view role, const Digest& client, const Digest& server)
{
    std::vector<uint8_t> data(role.begin(), role.end());
    data.insert(data.end(), client.begin(), client.end());
    data.insert(data.end(), server.begin(), server.end());
    Digest result{};
    require(BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, endpoint.key.data(), endpoint.key.size(),
                       data.data(), static_cast<ULONG>(data.size()), result.data(), result.size()) == 0,
            "cannot compute fixture proof");
    return result;
}

void handshake(SOCKET fd)
{
    require(fd != INVALID_SOCKET, "fixture accept failed");
    const DWORD timeout = 3000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    std::array<uint8_t, 4> magic{};
    Digest client{}, server{}, supplied{};
    receiveAll(fd, magic);
    require(magic == std::array<uint8_t, 4>{'B','M','H','1'}, "bad handshake magic");
    receiveAll(fd, client);
    sendAll(fd, server);
    sendAll(fd, proof("host", client, server));
    receiveAll(fd, supplied);
    require(supplied == proof("app", client, server), "wrong client proof");
    sendAll(fd, std::array<uint8_t, 1>{1});
}

void fragmentedInput(AppHook& hook, SOCKET fd, uint8_t marker)
{
    std::array<uint8_t, 148> message{};
    put(message.data(), 144);
    put(message.data()+4, 0x3147554d);
    put(message.data()+8, Input);
    message[20 + 21] = 64;
    message.back() = marker;
    sendAll(fd, std::span(message).first(2));
    std::this_thread::sleep_for(10ms);
    sendAll(fd, std::span(message).subspan(2, 45));
    std::this_thread::sleep_for(10ms);
    sendAll(fd, std::span(message).subspan(47));
    std::array<uint8_t, 128> report{};
    const auto deadline = Clock::now() + 2s;
    while (Clock::now() < deadline)
    {
        barista::GamePadMotion motion;
        if (hook.read_input(report, motion) && report.back() == marker)
        {
            require(motion.angularVelocityDegreesPerSecond ==
                barista::DecodeGamePadMotion(report).angularVelocityDegreesPerSecond, "legacy motion mismatch");
            return;
        }
        std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("fragmented synthetic input did not arrive");
}

void calibratedInput(AppHook& hook, SOCKET fd)
{
    std::array<uint8_t, 21> active{};
    receiveAll(fd, active);
    require(get(active.data()) == 17 && get(active.data() + 8) == Active &&
        get(active.data() + 12) == MotionCapability, "missing motion capability on first heartbeat");
    std::array<uint8_t, 20 + MotionInputBytes> record{};
    put(record.data(), 16 + MotionInputBytes);
    put(record.data() + 4, 0x3147554d);
    put(record.data() + 8, Input);
    record[20 + 2] = 123;
    const std::array<float, 6> channels = {-0.75f, 0.125f, 1.0f, 90.0f, -45.5f, 0.25f};
    for (size_t i = 0; i < channels.size(); ++i)
        put(record.data() + 20 + 128 + i * 4, std::bit_cast<uint32_t>(channels[i]));
    sendAll(fd, std::span(record).first(20 + 129));
    std::this_thread::sleep_for(10ms);
    sendAll(fd, std::span(record).subspan(20 + 129));
    std::array<uint8_t, 128> report;
    barista::GamePadMotion motion;
    const auto deadline = Clock::now() + 2s;
    while (Clock::now() < deadline)
    {
        if (hook.read_input(report, motion) && report[2] == 123)
        {
            require(std::equal(channels.begin(), channels.begin() + 3, motion.accelerationG.begin()) &&
                std::equal(channels.begin() + 3, channels.end(), motion.angularVelocityDegreesPerSecond.begin()),
                "joint motion and HID snapshot mismatch");
            return;
        }
        std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("calibrated input did not arrive");
}

void keyboard(AppHook& hook, SOCKET fd)
{
    auto command = [&](uint32_t type, uint32_t id)
    {
        const auto deadline = Clock::now() + 2s;
        while (Clock::now() < deadline)
        {
            std::array<uint8_t, 4> header{};
            receiveAll(fd, header);
            const auto length = get(header.data());
            require(length >= 16 && length <= 16 + Chunk, "invalid keyboard record length");
            std::vector<uint8_t> body(length);
            receiveAll(fd, body);
            require(get(body.data()) == 0x3147554d, "invalid keyboard record magic");
            const auto actual = get(body.data() + 4);
            if (actual == Active || actual == Rumble) continue;
            require(actual == type && get(body.data() + 8) == id && get(body.data() + 12) == 0,
                    "wrong keyboard command, ID or offset");
            return body;
        }
        throw std::runtime_error("keyboard command did not arrive");
    };
    auto reply = [&](uint32_t id, KeyboardOutcome outcome, const std::string& text)
    {
        std::vector<uint8_t> record(24 + text.size());
        put(record.data(), static_cast<uint32_t>(record.size() - 4));
        put(record.data() + 4, 0x3147554d);
        put(record.data() + 8, KeyboardReply);
        put(record.data() + 12, id);
        put(record.data() + 20, static_cast<uint32_t>(outcome));
        std::copy(text.begin(), text.end(), record.begin() + 24);
        sendAll(fd, std::span(record).first(22));
        sendAll(fd, std::span(record).subspan(22));
        KeyboardResult result;
        const auto deadline = Clock::now() + 2s;
        while (Clock::now() < deadline && !hook.read_keyboard_result(result))
            std::this_thread::sleep_for(2ms);
        require(result.id == id && result.outcome == outcome && result.text == text, "wrong keyboard result");
        require(!hook.read_keyboard_result(result), "duplicate keyboard result");
    };

    require(hook.request_keyboard({42, "Name", "caf\xc3\xa9", 5, true}), "cannot request keyboard");
    const auto open = command(KeyboardOpen, 42);
    require(open.size() == 37 && get(open.data() + 16) == 5 && get(open.data() + 20) == 1 &&
            get(open.data() + 24) == 4 && std::string(open.begin() + 28, open.end()) == "Namecaf\xc3\xa9",
            "incorrect prompt limit, flags, title or UTF-8 initial text");
    reply(42, KeyboardOutcome::Submitted, "caf\xc3\xa9!");
    require(hook.request_keyboard({43}) && hook.cancel_keyboard(43), "cannot cancel keyboard");
    command(KeyboardOpen, 43);
    require(command(KeyboardCancel, 43).size() == 16, "cancel must have no payload");
    reply(43, KeyboardOutcome::Cancelled, {});
}

void media(AppHook& hook, SOCKET fd)
{
    std::vector<uint8_t> rgb(24*24*3, 71);
    const auto expected = AppHook::rgb_to_i420(rgb, 24, 24);
    const std::array<int16_t, 4> samples{1,2,3,4};
    // The producer API may skip a sample when its try-lock contends. Keep
    // submitting identical fixtures until one complete frame and PCM arrive.
    std::jthread producer([&](std::stop_token stop) {
        while (!stop.stop_requested())
        {
            hook.submit_rgb(rgb, 24, 24);
            hook.submit_pcm(samples);
            std::this_thread::sleep_for(25ms);
        }
    });
    // Let the small receive window fill before reading the entire frame.
    std::this_thread::sleep_for(35ms);
    std::array<uint8_t, 4> header{};
    std::vector<uint8_t> video;
    bool pcm = false;
    const auto deadline = Clock::now() + 3s;
    while ((video.size() < expected.size() || !pcm) && Clock::now() < deadline)
    {
        receiveAll(fd, header);
        const auto length = get(header.data());
        require(length >= 16 && length <= 16+Chunk, "invalid media record length");
        std::vector<uint8_t> body(length);
        receiveAll(fd, body);
        require(get(body.data()) == 0x3147554d, "invalid media record magic");
        const auto type = get(body.data()+4);
        if (type == Video && video.size() < expected.size())
        {
            require(get(body.data()+12) == video.size(), "video chunk missing or reordered");
            video.insert(video.end(), body.begin()+16, body.end());
        }
        else if (type == Pcm)
        {
            const std::array<uint8_t, 8> wanted{1,0,2,0,3,0,4,0};
            require(length > 16 && (length-16) % wanted.size() == 0, "PCM size mismatch");
            for (size_t i = 16; i < length; ++i)
                require(body[i] == wanted[(i-16) % wanted.size()], "PCM mismatch");
            pcm = true;
        }
    }
    require(video == expected, "backpressured frame was damaged");
    require(pcm, "synthetic PCM did not arrive");
}

void run()
{
    Socket listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int smallWindow = 65536;
    setsockopt(listener.fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&smallWindow), sizeof(smallWindow));
    require(bind(listener.fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0 &&
            listen(listener.fd, 1) == 0, "cannot create private loopback listener");
    int size = sizeof(local);
    require(getsockname(listener.fd, reinterpret_cast<sockaddr*>(&local), &size) == 0, "cannot find test port");
    endpoint.port = ntohs(local.sin_port);

    std::atomic<uint64_t> lastRevision{0};
    AppHook hook(false, [&](const barista::GamePadMotion&, Clock::time_point received, uint64_t revision) {
        if (hook.connection_revision() == revision && received <= Clock::now())
            lastRevision = revision;
    });
    hook.set_active(true);
    std::string error;
    require(hook.start("", error), "cannot start AppHook");
    {
        Socket first(accept(listener.fd, nullptr, nullptr));
        handshake(first.fd);
        calibratedInput(hook, first.fd);
        fragmentedInput(hook, first.fd, 31);
        keyboard(hook, first.fd);
        media(hook, first.fd);
        // Disconnect in the middle of the following record header.
        sendAll(first.fd, std::array<uint8_t, 1>{144});
    }
    Socket second(accept(listener.fd, nullptr, nullptr));
    handshake(second.fd);
    fragmentedInput(hook, second.fd, 42);
    require(hook.connection_revision() >= 3, "reconnection was not published");
    const auto deadline = Clock::now() + 2s;
    while (lastRevision != hook.connection_revision() && Clock::now() < deadline)
        std::this_thread::sleep_for(2ms);
    require(lastRevision == hook.connection_revision(), "motion callback retained previous session");
    sendAll(second.fd, std::array<uint8_t, 1>{144});
    std::this_thread::sleep_for(40ms);
    const auto start = Clock::now();
    hook.stop();
    require(Clock::now()-start < 1s, "stopping waited for an incomplete network record");
    require(!hook.connected(), "stopped client is still connected");
}
}

namespace barista::api::windows
{
bool DiscoverEndpoint(Endpoint& result, const std::atomic_bool&)
{
    result = endpoint;
    return true;
}
}

int main()
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2,2), &wsa)) return 1;
    try { run(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; WSACleanup(); return 1; }
    WSACleanup();
    return 0;
}
