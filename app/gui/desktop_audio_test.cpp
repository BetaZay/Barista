#include "desktop_audio.h"
#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>

void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
int main(int argc, char** argv)
{
    try
    {
        if (argc > 1 && std::string(argv[1]) == "--live")
        {
            DesktopAudioCapture capture;
            std::string error;
            if (!capture.Start(error)) throw std::runtime_error(error);
            size_t samples = 0, nonzero = 0;
            for (int i = 0; i < 250; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                auto pcm = capture.Take();
                samples += pcm.size();
                for (auto sample : pcm) nonzero += sample != 0;
                error = capture.Error();
                Check(error.empty(), error.c_str());
            }
            capture.Stop();
            Check(capture.Take().empty(), "stop clears captured PCM");
            std::cout << "Captured stereo samples: " << samples << "; nonzero: " << nonzero << '\n';
            Check(samples > 48000, "system output monitor produced no audio frames");
            return 0;
        }
        DesktopAudioBuffer buffer;
        const std::array<uint8_t, 8> bytes{0, 0x80, 0xff, 0x7f, 0x34, 0x12, 0xfe, 0xff};
        buffer.Push(bytes, 0, 8, 4);
        Check(buffer.Take() == std::vector<int16_t>({-32768, 32767, 4660, -2}), "signed little endian stereo");
        Check(buffer.Take().empty(), "drain consumes samples");
        buffer.Push(bytes, 0, 4, 4);
        Check(buffer.Take(false).empty(), "disconnected drain discards pending audio");
        buffer.Push(bytes, 4, 4, 4);
        Check(buffer.Take() == std::vector<int16_t>({4660, -2}), "only new audio is delivered after reconnect");
        buffer.Push(bytes, 4, 8, 0);
        Check(buffer.Take() == std::vector<int16_t>({4660, -2, -32768, 32767}), "wrapped chunk and implicit stride");
        buffer.Push(bytes, 0, 7, 4);
        Check(buffer.Take() == std::vector<int16_t>({-32768, 32767}), "partial stereo frame discarded");
        buffer.Push(bytes, 0, 8, 2);
        buffer.Push({}, 0, 4, 4);
        Check(buffer.Take().empty(), "invalid layout rejected");
        for (size_t i = 0; i < DesktopAudioBuffer::Capacity / 2 + 1; ++i)
            buffer.Push(bytes, 0, 4, 4);
        auto full = buffer.Take();
        Check(full.size() == DesktopAudioBuffer::Capacity, "queue never exceeds 100 ms");
        for (size_t i = 0; i < full.size(); i += 2)
            Check(full[i] == -32768 && full[i + 1] == 32767, "overflow preserves stereo alignment");
        std::vector<uint8_t> large(DesktopAudioBuffer::Capacity * 2 + 8, 0);
        std::copy(bytes.begin(), bytes.end(), large.end() - 8);
        buffer.Push(large, 0, large.size(), 4);
        full = buffer.Take();
        Check(full.size() == DesktopAudioBuffer::Capacity && full.back() == -2 && full[full.size()-4] == -32768,
              "oversized chunk keeps newest samples");
        buffer.Push(bytes, 0, bytes.size(), 4);
        buffer.Clear();
        Check(buffer.Take().empty(), "clear releases stale sound");
#ifdef BARISTA_DESKTOP_AUDIO
        // Deliberately nonexistent server: no microphone, output device or daemon is needed.
        setenv("PIPEWIRE_REMOTE", "barista-audio-test-no-such-server", 1);
        DesktopAudioCapture capture;
        std::string error;
        const bool started = capture.Start(error);
        if (started)
        {
            for (int i = 0; i < 100 && error.empty(); ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                error = capture.Error();
            }
        }
        Check(!error.empty(), "missing server produces an actionable error");
        capture.Stop(); capture.Stop();
        Check(capture.Take().empty(), "failed start and repeated stop are safe");
#endif
        std::cout << "Desktop audio queue, stereo layout, overflow and capture failure tests passed\n";
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
