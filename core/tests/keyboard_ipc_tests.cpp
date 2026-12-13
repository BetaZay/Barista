#include <barista/barista.hpp>
#include <barista/engine.hpp>
#include <array>
#include <algorithm>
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
template<class Function> void Wait(Function condition)
{
    for (int count = 0; count < 400; ++count)
    {
        if (condition()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    throw std::runtime_error("keyboard IPC timeout");
}
}
int main()
{
    using namespace barista::api;
    char directory[] = "/tmp/barista-keyboard-ipc-XXXXXX";
    Check(mkdtemp(directory), "temporary directory");
    const auto path = std::string(directory) + "/media.sock";
    barista::Engine server;
    barista::GamePad client;
    std::string error;
    Check(server.start(path, error), "start server");
    Check(client.Open(path.c_str()) == BARISTA_OK, "start client");
    Wait([&] { return client.Connected() && server.connected(); });
    KeyboardRequest request{42, "Player name", "caf\xc3\xa9", 5, true};
    auto submit = [&] { return client.RequestKeyboard(request.id, request.title.c_str(), request.initialText.c_str(), request.maxCharacters, request.password); };
    Check(submit() == BARISTA_OK, "request keyboard");
    KeyboardCommand command;
    Wait([&] { return server.read_keyboard_command(command); });
    Check(command.request.id == 42 && command.request.title == "Player name" &&
          command.request.initialText == request.initialText && command.request.maxCharacters == 5 &&
          command.request.password && !command.cancel, "request serialization");
    const auto revision = command.connectionRevision;
    Check(server.submit_keyboard_result({42, KeyboardOutcome::Submitted, "caf\xc3\xa9!"}, revision), "submit result");
    barista_keyboard_result result{};
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; });
    Check(result.id == 42 && result.outcome == BARISTA_KEYBOARD_SUBMITTED && std::string_view(result.text) == "caf\xc3\xa9!", "result serialization");
    Check(client.PollKeyboard(result) == BARISTA_NO_DATA, "result repeated");
    Check(client.CancelKeyboard(42) != BARISTA_OK, "completed command cancelled twice");
    Check(submit() == BARISTA_OK, "open command for cancellation");
    Wait([&] { return server.read_keyboard_command(command); });
    Check(!command.cancel && command.request.id == 42, "new prompt missing");
    Check(client.CancelKeyboard(42) == BARISTA_OK, "cancel request");
    Wait([&] { return server.read_keyboard_command(command); });
    Check(command.cancel && command.request.id == 42, "cancel serialization");
    Check(server.submit_keyboard_result({42, KeyboardOutcome::Cancelled, {}}, revision), "cancel result");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; });
    Check(result.outcome == BARISTA_KEYBOARD_CANCELLED && !result.text[0], "cancel content");
    Check(client.RequestKeyboard(99, "Busy probe") == BARISTA_OK, "open command for busy result");
    Wait([&] { return server.read_keyboard_command(command); });
    Check(!command.cancel && command.request.id == 99, "busy probe missing");
    Check(server.submit_keyboard_result({99, KeyboardOutcome::Busy, {}}, revision), "busy result");
    Wait([&] { return client.PollKeyboard(result) == BARISTA_OK; });
    Check(result.id == 99 && result.outcome == BARISTA_KEYBOARD_BUSY, "busy outcome");
    request.id = 0;
    Check(submit() != BARISTA_OK, "zero request ID");
    request.id = 42; request.maxCharacters = 3;
    Check(submit() != BARISTA_OK, "character limit");
    request.maxCharacters = 1025;
    Check(submit() != BARISTA_OK, "unbounded limit");
    request.maxCharacters = 10; request.initialText = std::string("\xed\xa0\x80");
    Check(submit() != BARISTA_OK, "UTF-8 surrogate accepted");
    Check(!server.submit_keyboard_result({42, KeyboardOutcome::Cancelled, "secret"}, revision), "cancel leaked text");
    client.Close();
    Wait([&] { return !server.connected(); });
    Check(!server.submit_keyboard_result({42, KeyboardOutcome::Submitted, "old"}, revision), "disconnected result accepted");
    Check(client.Open(path.c_str()) == BARISTA_OK, "reconnect");
    Wait([&] { return client.Connected() && server.connected(); });
    Check(server.connection_revision() != revision, "connection identity reused");
    Check(!server.submit_keyboard_result({42, KeyboardOutcome::Submitted, "old"}, revision), "old text reached replacement client");
    // Normal media/input remains usable by clients that never request a keyboard.
    std::array<uint8_t, 128> input{};
    input[3] = 0x80;
    server.submit_input(input);
    Wait([&] { barista_input received{}; return client.ReadInput(received) == BARISTA_OK && std::ranges::equal(received.raw, input); });
    client.Close(); server.stop();
    std::filesystem::remove_all(directory);
    std::cout << "keyboard IPC: UTF-8, requests/results, bounds, cancellation and connection ownership passed\n";
}
