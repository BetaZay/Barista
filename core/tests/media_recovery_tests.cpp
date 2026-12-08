#include "drh/runtime_transport.h"
#include "drh/encoder/media_streamer.h"
#include "api/app_hook.h"
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <thread>
#include <unistd.h>

namespace { std::atomic_bool failFormat{false}; }
extern "C" ssize_t __real_sendto(int, const void*, size_t, int, const sockaddr*, socklen_t);
extern "C" ssize_t __wrap_sendto(int fd, const void* data, size_t size, int flags,
                                 const sockaddr* address, socklen_t length)
{
    if (address && address->sa_family == AF_INET && size == 32 &&
        ntohs(reinterpret_cast<const sockaddr_in*>(address)->sin_port) == 50121 && failFormat.exchange(false))
    {
        errno = ENETUNREACH;
        return -1;
    }
    return __real_sendto(fd, data, size, flags, address, length);
}

int main()
{
    using namespace std::chrono;
    char directory[] = "/tmp/barista-media-recovery-XXXXXX";
    if (!mkdtemp(directory)) return 1;
    const std::string endpoint = std::string(directory) + "/media.sock";
    setenv("BARISTA_MUG_SOCKET", endpoint.c_str(), 1);
    unsetenv("BARISTA_IDLE_I420");
    unsetenv("DRCD_REAL_REPLAY");
    setenv("BARISTA_HOME_MENU", "0", 1);
    int video = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    sockaddr_in peer{}; peer.sin_family = AF_INET; peer.sin_port = htons(50120);
    inet_pton(AF_INET, "127.0.0.2", &peer.sin_addr);
    if (video < 0 || bind(video, reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) < 0) return 2;
    barista::drh::RuntimeTransport transport;
    std::string error;
    if (!transport.start({.console_address="127.0.0.1", .gamepad_address="127.0.0.2"}, error)) return 3;
    barista::drh::MediaStreamer media(transport, "");
    if (!media.start(error)) return 4;
    barista::api::AppHook client(false);
    if (!client.start(endpoint, error)) return 5;
    auto waitFor = [&](auto predicate, int milliseconds = 4000) {
        const auto until = steady_clock::now() + std::chrono::milliseconds(milliseconds);
        while (steady_clock::now() < until)
        {
            client.set_active(true);
            client.submit_rgb(std::vector<uint8_t>(12, 180), 2, 2);
            if (predicate()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        return false;
    };
    auto frameArrived = [&](bool requireIdr) {
        uint8_t bytes[2048]; ssize_t count;
        while ((count = recv(video, bytes, sizeof(bytes), 0)) > 0)
            if (count >= 16 && (bytes[2] & 0x40) && (!requireIdr || (bytes[2] & 0x80))) return true;
        return false;
    };
    if (!waitFor([&] { return client.connected() && frameArrived(false); })) return 6;
    const auto connectionBefore = client.connection_revision();
    failFormat.store(true); // The next actual format send fails like a range-loss send.
    if (!waitFor([&] { return !media.running(); })) return 7;
    if (!transport.stats().running || transport.stats().send_errors != 1) return 8;
    // Discard the old stream's buffered packets before requiring a new IDR.
    while (frameArrived(false)) {}
    if (!media.start(error)) return 9; // Same path used by the backend's recovery poll.
    if (!waitFor([&] { return media.running() && client.connected() &&
        client.connection_revision() != connectionBefore && frameArrived(true); })) return 10;
    // The existing client object reconnects; no new desktop capture/permission is needed.
    const auto before = transport.stats().video_packets_sent;
    if (!waitFor([&] { return transport.stats().video_packets_sent > before + 20; })) return 11;
    media.stop();
    client.stop();

    // A replay worker exits itself after a failed send. Its std::thread
    // remains joinable even after the worker has cleared its running flag.
    const std::string recording = std::string(directory) + "/replay";
    {
        const uint8_t header[20] = {'D','R','C','R','E','P','0','1',2};
        const uint8_t videoRecord[7] = {0,0,0,0,0,17,0};
        const uint8_t idr[17] = {0,0,0x40,0,0,0,0,0,0x80};
        const uint8_t formatRecord[7] = {0,0,0,0,1,32,0};
        const uint8_t format[32] = {};
        std::ofstream file(recording, std::ios::binary);
        auto write = [&](const auto& bytes) {
            file.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
        };
        write(header); write(videoRecord); write(idr); write(formatRecord); write(format);
        if (!file) return 12;
    }
    unsetenv("BARISTA_MUG_SOCKET");
    setenv("DRCD_REAL_REPLAY", recording.c_str(), 1);
    barista::drh::MediaStreamer replay(transport, "", true);
    failFormat.store(true);
    if (!replay.start(error)) return 13;
    const auto deadline = steady_clock::now() + seconds(2);
    while (replay.running() && steady_clock::now() < deadline)
        std::this_thread::sleep_for(milliseconds(5));
    if (replay.running() || failFormat.load()) return 14;
    // Let the replay loop finish its 17 ms inter-loop delay and exit.
    std::this_thread::sleep_for(milliseconds(100));
    const auto audioBeforeRestart = transport.stats().audio_packets_sent;
    if (!replay.start(error)) return 15;
    const auto restartDeadline = steady_clock::now() + seconds(2);
    while (transport.stats().audio_packets_sent == audioBeforeRestart && steady_clock::now() < restartDeadline)
        std::this_thread::sleep_for(milliseconds(5));
    if (transport.stats().audio_packets_sent == audioBeforeRestart) return 16;
    replay.stop();
    transport.stop(); close(video); unlink(recording.c_str()); rmdir(directory);
    std::cout << "Injected format-send failure: failed health, worker cleanup, fresh IDR and existing-client recovery passed\n";
}
