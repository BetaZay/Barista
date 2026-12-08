#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

// A bounded stereo S16LE queue. PipeWire converts the output mix to 48 kHz.
// This object is accessed under DesktopAudioCapture's mutex.
class DesktopAudioBuffer
{
public:
    static constexpr size_t Capacity = 4800 * 2; // At most 100 ms; discard oldest on overload.
    void Push(std::span<const uint8_t> bytes, size_t offset, size_t size, int stride);
    std::vector<int16_t> Take(bool deliver = true);
    void Clear() { m_head = m_count = 0; }
private:
    std::array<int16_t, Capacity> m_samples{};
    size_t m_head = 0, m_count = 0;
};

class DesktopAudioCapture
{
public:
    DesktopAudioCapture();
    ~DesktopAudioCapture();
    bool Start(std::string& error);
    void Stop();
    std::vector<int16_t> Take(bool deliver = true);
    std::string Error();
private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
