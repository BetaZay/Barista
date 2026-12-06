#include "api/app_hook.h"
#include "api/app_hook_wire.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fstream>

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void test_app_hook_nfc(const std::string& path);
template<class F> void wait_for(F f)
{
    for (int i = 0; i < 400; ++i) { if (f()) return; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    throw std::runtime_error("timeout");
}
int main()
{
    char directory[] = "/tmp/drc-ipc-test-XXXXXX";
    check(mkdtemp(directory), "mkdtemp");
    const auto path = std::string(directory) + "/media.sock";
    try
    {
        test_app_hook_nfc(path);
        std::vector<uint8_t> black(6 * 6 * 3, 0), white(6 * 6 * 3, 255);
        auto converted = barista::api::AppHook::rgb_to_i420(black, 6, 6);
        check(converted.size() == barista::api::FrameBytes && converted[0] == 16 && converted.back() == 128, "black conversion");
        check(barista::api::AppHook::rgb_to_i420({}, 0, 0).empty(), "invalid conversion");
        // The red/green boundary of a five-pixel source falls inside a chroma block.
        const std::array<uint8_t, 15> stripes{255,0,0, 0,255,0, 255,255,255, 0,0,0, 0,0,255};
        const auto scaled = barista::api::AppHook::rgb_to_i420(stripes, 5, 1);
        constexpr auto lumaBytes = barista::api::Width * barista::api::Height;
        check(scaled[172] == 82 && scaled[173] == 144 && scaled[lumaBytes - 1] == 41, "scaled RGB luma");
        check(scaled[lumaBytes + 86] == 72 && scaled[lumaBytes * 5 / 4 + 86] == 137, "averaged chroma");
        check(scaled[lumaBytes * 5 / 4 - 1] == 240 && scaled.back() == 110, "blue chroma planes");
        std::atomic<uint64_t> calibratedRevision{0};
        barista::api::AppHook client(false, [&](const barista::GamePadMotion& motion, auto received, uint64_t revision) {
            if (motion.angularVelocityDegreesPerSecond[1] == -45.5f &&
                received <= std::chrono::steady_clock::now() && client.connection_revision() == revision)
                calibratedRevision = revision;
        });
        barista::api::AppHook server(true), duplicate(true);
        std::string error;
        const bool server_started = server.start(path, error);
        check(server_started, error.c_str());
        check(!duplicate.start(path, error), "must not replace existing socket");
        bool idleActive = true;
        std::vector<uint8_t> idleFrame(barista::api::FrameBytes);
        check(!server.set_idle_frame({converted.data(), 12}), "reject malformed fallback");
        check(server.set_idle_frame(converted), "set server fallback");
        check(server.read_video(idleFrame, idleActive) && !idleActive && idleFrame == converted,
            "server fallback before any connector");
        check(server.set_idle_frame({}), "clear server fallback for legacy behavior");
        client.submit_rgb(black, 6, 6, true);
        const bool client_started = client.start(path, error);
        check(client_started, error.c_str());
        wait_for([&] { return server.connected() && client.connected(); });
        bool active = false;
        std::vector<uint8_t> frame(barista::api::FrameBytes);
        wait_for([&] { return server.read_video(frame, active) && frame[0] == 16 && !active; });
        client.set_active(true);
        wait_for([&] { server.read_video(frame, active); return active; });
        client.submit_rgb(white, 6, 6);
        wait_for([&] { return server.read_video(frame, active) && frame[0] == 235 && active; });
        std::array<int16_t, 4> pcm{123, -456, 789, -1000}; client.submit_pcm(pcm);
        std::array<uint8_t, 8> audio{};
        wait_for([&] { server.read_pcm(audio); return audio[0] == 123; });
        check(audio[2] == 0x38 && audio[3] == 0xfe, "PCM endian/stereo");
        std::array<uint8_t, 128> input{}; input[2] = 42; server.submit_input(input);
        wait_for([&] { return client.read_input(input) && input[2] == 42; });
        barista::GamePadMotion calibrated{};
        calibrated.accelerationG = {-0.25f, 0.75f, 1.5f};
        calibrated.angularVelocityDegreesPerSecond = {12.25f, -45.5f, 90.0f};
        input[2] = 43;
        server.submit_input(input, calibrated);
        barista::GamePadMotion motion;
        std::array<uint8_t, 128> receivedReport;
        wait_for([&] { return client.read_input(receivedReport, motion) && receivedReport == input; });
        check(motion.accelerationG == calibrated.accelerationG &&
            motion.angularVelocityDegreesPerSecond == calibrated.angularVelocityDegreesPerSecond,
            "calibrated motion must accompany its original report");
        wait_for([&] { return calibratedRevision == client.connection_revision(); });
        auto invalidMotion = barista::api::mug::EncodeInput(input, calibrated);
        // Malformed IEEE floats and implausible finite values use raw report calibration.
        for (uint32_t bad : {0x7fc00000u, 0x7f800000u, 0x7f7fffffu})
        {
            barista::api::mug::put(invalidMotion.data() + 140, bad);
            check(barista::api::mug::DecodeInput(invalidMotion, motion) &&
                motion.angularVelocityDegreesPerSecond == barista::DecodeGamePadMotion(input).angularVelocityDegreesPerSecond,
                "ignore invalid calibration");
        }
        check(!barista::api::mug::DecodeInput(std::span(invalidMotion).first(151), motion),
            "reject truncated extension");
        check(!server.read_rumble(), "rumble defaults off");
        client.submit_rumble(true);
        wait_for([&] { return server.read_rumble(); });
        client.submit_rumble(false);
        wait_for([&] { return !server.read_rumble(); });
        client.set_active(false);
        wait_for([&] { return server.read_video(frame, active) && !active && frame[0] == 16; });
        client.stop();
        wait_for([&] { return !server.connected(); });
        check(!server.read_rumble(), "rumble cleared on disconnect");
        check(!client.read_input(input), "stale input disconnected");
        check(client.start(path, error), "reconnect start");
        wait_for([&] { return server.connected() && client.connected(); });
        client.stop();
        wait_for([&] { return !server.connected(); });
        // Malformed clients are disconnected, not allowed to poison the next frame.
        int raw = socket(AF_UNIX, SOCK_SEQPACKET, 0);
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        check(connect(raw, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "raw connect");
        wait_for([&] { return server.connected(); });
        const timeval timeout{2, 0};
        setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        server.submit_input(input, calibrated);
        std::array<uint8_t, 200> packet{};
        check(recv(raw, packet.data(), packet.size(), 0) == 16 + 128 &&
            std::equal(input.begin(), input.end(), packet.begin() + 16),
            "legacy client receives only original HID report after reconnect");
        const std::array<uint8_t, 16> invalid{};
        check(send(raw, invalid.data(), invalid.size(), MSG_NOSIGNAL) == 16, "invalid send");
        wait_for([&] { return !server.connected(); });
        close(raw);
        check(server.read_video(frame, active) && !active && frame[0] == 16, "idle survives bad client");
        // While connected, connector idle art takes precedence over service fallback logo.
        const auto logo = barista::api::AppHook::rgb_to_i420(std::vector<uint8_t>(108,100),6,6);
        check(server.set_idle_frame(logo), "set service logo");
        check(server.read_video(frame, active) && !active && frame == logo, "logo while disconnected");
        check(client.start(path, error), "logo test reconnect");
        wait_for([&] { return server.connected() && client.connected(); });
        client.submit_rgb(black,6,6,true);
        wait_for([&] { return server.read_video(frame, active) && !active && frame == converted; });
        client.set_active(true);
        wait_for([&] { server.read_video(frame,active); return active; });
        check(frame == converted, "connector logo until first active frame");
        client.submit_rgb(white,6,6);
        wait_for([&] { return server.read_video(frame,active) && active && frame[0] == 235; });
        // Static/paused active streams must not get replaced merely for being still.
        std::this_thread::sleep_for(std::chrono::milliseconds(1100));
        check(server.read_video(frame,active) && active && frame[0] == 235, "hold active paused frame");
        client.set_active(false);
        wait_for([&] { return server.read_video(frame,active) && !active && frame == converted; });
        client.set_active(true);
        client.submit_rgb(white,6,6);
        wait_for([&] { return server.read_video(frame,active) && active && frame[0] == 235; });
        // Test single connected app, .sock.lock file, and rejection of 2nd client:
        barista::api::AppHook::ConnectedAppInfo lock_info{};
        check(barista::api::AppHook::read_app_lock(path, lock_info), "lock file exists while connected");
        check(lock_info.connected && lock_info.pid == static_cast<uint32_t>(getpid()), "lock file has client pid");
        check(!lock_info.name.empty(), "lock file has process name");
        check(lock_info.idle_logo.find(".idle.i420") != std::string::npos, "lock file has idle logo path");
        check(access((path + ".idle.i420").c_str(), F_OK) == 0, "idle logo file saved next to socket");
        check(server.idle_revision() > 0, "idle_revision updated");
        check(server.connected_app().pid == static_cast<uint32_t>(getpid()), "server reports connected app");

        // A second client must be rejected with an explanation:
        barista::api::AppHook client2(false);
        std::string client2_err;
        client2.start(path, client2_err);
        wait_for([&] { return !client2.rejection_reason().empty(); });
        check(client2.rejection_reason().find("Busy: already connected to") != std::string::npos, "client2 receives rejection reason");
        check(server.connected(), "first client remains connected");
        client2.stop();

        client.stop();
        wait_for([&] { return !server.connected(); });
        check(!barista::api::AppHook::read_app_lock(path, lock_info), "lock file cleaned up on disconnect");
        check(access((path + ".idle.i420").c_str(), F_OK) == 0, "idle logo file preserved for daemon access");
        check(server.read_video(frame,active) && !active && frame == logo, "service logo replaces last game frame on disconnect");

        // Test auto-destroying stale lock files:
        const std::string lock_path = path + ".lock";
        {
            std::ofstream f(lock_path);
            f << "pid=99999999\nuid=" << geteuid() << "\napp=ghost\nconnected_at=1000\nlast_seen=1000\n";
        }
        check(access(lock_path.c_str(), F_OK) == 0, "stale lock created");
        check(!barista::api::AppHook::read_app_lock(path, lock_info), "stale lock auto-destroyed on read");
        check(access(lock_path.c_str(), F_OK) != 0, "stale lock unlinked");

        server.stop();
        check(access(path.c_str(), F_OK) != 0, "socket cleanup");
        check(access(lock_path.c_str(), F_OK) != 0, "lock file cleanup on server stop");
        check(access((path + ".idle.i420").c_str(), F_OK) != 0, "idle logo cleanup on server stop");
        rmdir(directory);
        std::cout << "AppHook tests passed\n";
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; rmdir(directory); return 1; }
}
