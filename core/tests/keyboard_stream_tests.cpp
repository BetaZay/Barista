#include <barista/barista.hpp>
#include <array>
#include <algorithm>
#include "api/controller.h"
#include "drh/encoder/media_streamer.h"
#include "drh/runtime_transport.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
template<class Function> void Wait(Function condition, const char* stage)
{
    for (int count = 0; count < 400; ++count)
    {
        if (condition()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    throw std::runtime_error(std::string("keyboard engine timeout: ") + stage);
}
}
int main()
{
    char directory[] = "/tmp/barista-keyboard-stream-XXXXXX";
    Check(mkdtemp(directory), "temporary directory");
    const auto path = std::string(directory) + "/media.sock";
    setenv("BARISTA_MUG_SOCKET", path.c_str(), 1);
    setenv("BARISTA_HOME_MENU", "1", 1);
    unsetenv("BARISTA_IDLE_I420");
    unsetenv("DRCD_ALL_IDR");
    unsetenv("DRCD_REAL_REPLAY");

    // Observe actual frame starts on the mock GamePad, independent of the
    // order of the video header options. No wall-clock pacing assumptions.
    const int video = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    Check(video >= 0, "video socket");
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(50120);
    inet_pton(AF_INET, "127.0.0.4", &peer.sin_addr);
    Check(bind(video, reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) == 0, "bind mock GamePad video");
    auto nextFrameIsIdr = [&]
    {
        bool idr = false;
        Wait([&]
        {
            std::array<uint8_t, 16> header{};
            while (recv(video, header.data(), header.size(), 0) == ssize_t(header.size()))
            {
                if (!(header[2] & 0x40)) continue;
                idr = std::find(header.begin() + 8, header.end(), 0x80) != header.end();
                return true;
            }
            return false;
        }, "video frame");
        return idr;
    };
    auto expectTransition = [&](const char* message)
    {
        // Allow already encoded frames, but never wait for the periodic IDR.
        for (int i = 0; i < 8; ++i)
            if (nextFrameIsIdr()) return;
        throw std::runtime_error(message);
    };

    barista::drh::RuntimeTransport transport;
    std::string error;
    Check(transport.start({.console_address = "127.0.0.3", .gamepad_address = "127.0.0.4"}, error), "start mock transport");
    barista::drh::MediaStreamer media(transport, "");
    Check(media.start(error), "start engine");
    barista::GamePad client;
    Check(client.Open(path.c_str()) == BARISTA_OK, "connect client");
    Wait([&] { return client.Connected(); }, "connect");
    Check(nextFrameIsIdr(), "expected startup IDR");
    // The SDK starts active. Its first connection can change the idle source
    // during startup, producing a second transition before prediction starts.
    if (nextFrameIsIdr()) Check(!nextFrameIsIdr(), "prediction never started");
    Check(client.RequestKeyboard(1, "Player name", "Link", 16) == BARISTA_OK, "first request");
    Check(client.RequestKeyboard(2, "Enter text") == BARISTA_OK, "second request");
    barista_keyboard_result result{};
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "result");
    Check(result.id == 2 && result.outcome == BARISTA_KEYBOARD_BUSY, "engine did not open first keyboard");
    int input = socket(AF_INET, SOCK_DGRAM, 0);
    Check(input >= 0, "input socket");
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_port = htons(50022);
    inet_pton(AF_INET, "127.0.0.3", &address.sin_addr);
    sockaddr_in sender{}; sender.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.4", &sender.sin_addr);
    Check(bind(input, reinterpret_cast<sockaddr*>(&sender), sizeof(sender)) == 0, "bind mock GamePad source");
    uint8_t sequence = 1;
    auto send = [&](uint32_t buttons)
    {
        std::array<uint8_t, 128> report{};
        report[0] = sequence++;
        for (size_t offset = 6; offset < 14; offset += 2)
        {
            report[offset] = 2;
            report[offset + 1] = 8; // Native neutral center is 2050, not zero.
        }
        if (buttons) { report[6] = 0x80; report[7] = 0x0c; } // Moving stick must be consumed.
        report[2] = buttons >> 8; report[3] = buttons; report[80] = buttons >> 16;
        Check(sendto(input, report.data(), report.size(), 0, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 128, "send native input");
        Wait([&]
        {
            barista_input received{};
            if (client.ReadInput(received) != BARISTA_OK || received.raw[0] != report[0]) return false;
            Check(barista::DecodeInput(received.raw).buttons == 0, "keyboard input escaped engine overlay");
            Check(barista::DecodeInput(received.raw).sticks == std::array<int, 4>{}, "keyboard stick input escaped");
            return true;
        }, "native input");
    };
    expectTransition("opening keyboard did not force IDR");
    Check(!nextFrameIsIdr(), "keyboard did not resume prediction");
    send(0x8000); // Type q.
    send(0);
    // The serial sender may already have a frame in flight and one being
    // encoded. Watch past both to include the edit and its successor.
    for (int i = 0; i < 4; ++i)
        Check(!nextFrameIsIdr(), "typing forced an IDR instead of a predicted update");
    send(0x8); // Done.
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "result");
    Check(result.id == 1 && result.outcome == BARISTA_KEYBOARD_SUBMITTED && std::string_view(result.text) == "Linkq", "engine text round trip");
    expectTransition("closing keyboard did not force IDR");
    close(video);
    send(0);
    Check(client.RequestKeyboard(3, "Old prompt", "private", 100, true) == BARISTA_OK, "old prompt");
    Check(client.RequestKeyboard(4, "Enter text") == BARISTA_OK, "busy probe");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "result");
    Check(result.id == 4 && result.outcome == BARISTA_KEYBOARD_BUSY, "old prompt not open");
    client.Close();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Check(client.Open(path.c_str()) == BARISTA_OK, "replacement connection");
    Wait([&] { return client.Connected(); }, "connect");
    Check(client.RequestKeyboard(5, "New prompt", "", 100) == BARISTA_OK, "replacement prompt");
    Check(client.RequestKeyboard(6, "Enter text") == BARISTA_OK, "replacement busy probe");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "result");
    Check(result.id == 6 && result.outcome == BARISTA_KEYBOARD_BUSY, "disconnected prompt blocked replacement");
    Check(client.CancelKeyboard(5) == BARISTA_OK, "cancel replacement");
    // A game can dismiss a form and open another before the next input tick.
    Check(client.RequestKeyboard(7, "Next prompt", "Yoshi", 16) == BARISTA_OK, "immediate replacement");
    Check(client.RequestKeyboard(8, "Enter text") == BARISTA_OK, "immediate replacement busy probe");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "result");
    Check(result.id == 5 && result.outcome == BARISTA_KEYBOARD_CANCELLED && !result.text[0], "cancel engine prompt");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "replacement open");
    Check(result.id == 8 && result.outcome == BARISTA_KEYBOARD_BUSY, "cancelled prompt blocked immediate replacement");
    send(0x8);
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; }, "replacement submission");
    Check(result.id == 7 && result.outcome == BARISTA_KEYBOARD_SUBMITTED && std::string_view(result.text) == "Yoshi", "replacement result");
    client.Close(); media.stop(); transport.stop(); close(input);
    std::filesystem::remove_all(directory);
    std::cout << "keyboard engine: request, native input consumption, result and reconnect passed\n";
}
