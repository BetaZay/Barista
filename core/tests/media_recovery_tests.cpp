#include "drh/runtime_transport.h"
#include "drh/encoder/media_streamer.h"
#include <barista/barista.hpp>
#include <barista/engine.hpp>
#include <array>
#include <algorithm>
#include <arpa/inet.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <thread>
#include <unistd.h>

namespace {
std::atomic_int nextFormatError{0};
std::atomic_bool blockFormats{false};
}
extern "C" ssize_t __real_sendto(int, const void*, size_t, int, const sockaddr*, socklen_t);
extern "C" ssize_t __wrap_sendto(int fd, const void* data, size_t size, int flags,
                                 const sockaddr* address, socklen_t length)
{
    if (address && address->sa_family == AF_INET && size == 32 &&
        ntohs(reinterpret_cast<const sockaddr_in*>(address)->sin_port) == 50121)
    {
        const int injected = nextFormatError.exchange(0);
        if (injected || blockFormats.load())
        {
            errno = injected ? injected : EAGAIN;
            return -1;
        }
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
    blockFormats.store(true);
    if (!media.start(error)) return 4;
    barista::GamePad client;
    if (client.Open(endpoint.c_str()) != BARISTA_OK) return 5;
    auto waitFor = [&](auto predicate, int milliseconds = 4000) {
        const auto until = steady_clock::now() + std::chrono::milliseconds(milliseconds);
        while (steady_clock::now() < until)
        {
            client.SetActive(true);
            const std::vector<uint8_t> rgb(12, 180);
            client.SubmitVideo({BARISTA_RGB24, 2, 2, rgb.data(), rgb.size(), 0});
            if (predicate()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        return false;
    };
    auto frameArrived = [&](bool requireIdr) {
        uint8_t bytes[2048]; ssize_t count;
        while ((count = recv(video, bytes, sizeof(bytes), 0)) > 0)
            if (count >= 16 && (bytes[2] & 0x40) &&
                (!requireIdr || std::find(bytes + 8, bytes + 16, 0x80) != bytes + 16)) return true;
        return false;
    };
    // No video can precede its format packet, even if several format slots are missed.
    if (!waitFor([&] { return transport.stats().send_errors >= 3; }) ||
        !media.running() || transport.stats().video_packets_sent != 0)
    {
        std::cerr << "Repeated format EAGAIN did not hold video for a successful format send\n";
        return 17;
    }
    blockFormats.store(false);
    if (!waitFor([&] { return client.Connected() && frameArrived(true); })) return 6;
    const auto revision = [&] {
        barista_stats stats{};
        return client.Stats(stats) == BARISTA_OK ? stats.revision : uint64_t{0};
    };
    const auto connectionBefore = revision();
    const auto errorsBeforeTransient = transport.stats().send_errors;
    nextFormatError.store(EAGAIN);
    if (!waitFor([&] { return transport.stats().send_errors > errorsBeforeTransient; })) return 18;
    const auto videoAfterTransient = transport.stats().video_packets_sent;
    if (!waitFor([&] { return transport.stats().video_packets_sent > videoAfterTransient + 20; }) ||
        !media.running() || !client.Connected() || revision() != connectionBefore ||
        transport.stats().send_errors != errorsBeforeTransient + 1)
    {
        std::cerr << "Video did not resume on the same SDK connection after a format EAGAIN\n";
        return 19;
    }

    const auto errorsBeforeFatal = transport.stats().send_errors;
    nextFormatError.store(ENETUNREACH);
    if (!waitFor([&] { return !media.running(); })) return 7;
    if (!transport.stats().running || transport.stats().send_errors != errorsBeforeFatal + 1) return 8;
    const auto expected = std::string("Format scheduler failed; stopping media: format send failed: ") +
        std::strerror(ENETUNREACH) + " (errno=" + std::to_string(ENETUNREACH) + ")";
    if (!waitFor([&] {
        while (auto event = transport.consume_status_event())
            if (*event == expected) return true;
        return false;
    }))
    {
        std::cerr << "Missing fatal format send diagnostic: " << expected << '\n';
        return 20;
    }
    // Discard the old stream's buffered packets before requiring a new IDR.
    while (frameArrived(false)) {}
    if (!media.start(error)) return 9; // Same path used by the backend's recovery poll.
    if (!waitFor([&] { return media.running() && client.Connected() &&
        revision() != connectionBefore && frameArrived(true); })) return 10;
    // The existing client object reconnects; no new desktop capture/permission is needed.
    const auto before = transport.stats().video_packets_sent;
    if (!waitFor([&] { return transport.stats().video_packets_sent > before + 20; })) return 11;
    while (transport.consume_status_event()) {}
    const auto errorsBeforeStop = transport.stats().send_errors;
    blockFormats.store(true);
    if (!waitFor([&] { return transport.stats().send_errors >= errorsBeforeStop + 2; })) return 21;
    const auto stoppingAt = steady_clock::now();
    media.stop();
    if (steady_clock::now() - stoppingAt > seconds(2))
    {
        std::cerr << "Stopping under sustained format backpressure took longer than two seconds\n";
        return 22;
    }
    blockFormats.store(false);
    while (auto event = transport.consume_status_event())
    {
        if (event->find("Format scheduler failed") != std::string::npos)
        {
            std::cerr << "Normal shutdown reported a scheduler failure: " << *event << '\n';
            return 23;
        }
    }
    client.Close();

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
    nextFormatError.store(ENETUNREACH);
    if (!replay.start(error)) return 13;
    const auto deadline = steady_clock::now() + seconds(2);
    while (replay.running() && steady_clock::now() < deadline)
        std::this_thread::sleep_for(milliseconds(5));
    if (replay.running() || nextFormatError.load()) return 14;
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
    std::cout << "Format send backpressure, shutdown, fatal diagnostics and SDK recovery passed\n";
}
