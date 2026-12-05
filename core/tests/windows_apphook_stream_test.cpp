#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include "api/app_hook_windows_discovery.h"
#include "api/app_hook_wire.h"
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
        if (hook.read_input(report) && report.back() == marker) return;
        std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("fragmented synthetic input did not arrive");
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

    AppHook hook(false);
    hook.set_active(true);
    std::string error;
    require(hook.start("", error), "cannot start AppHook");
    {
        Socket first(accept(listener.fd, nullptr, nullptr));
        handshake(first.fd);
        fragmentedInput(hook, first.fd, 31);
        media(hook, first.fd);
        // Disconnect in the middle of the following record header.
        sendAll(first.fd, std::array<uint8_t, 1>{144});
    }
    Socket second(accept(listener.fd, nullptr, nullptr));
    handshake(second.fd);
    fragmentedInput(hook, second.fd, 42);
    require(hook.connection_revision() >= 3, "reconnection was not published");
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
