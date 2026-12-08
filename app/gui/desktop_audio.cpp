#include "desktop_audio.h"
#include <algorithm>
#include <mutex>
#include <utility>
#ifdef BARISTA_DESKTOP_AUDIO
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <cerrno>
#include <cstring>
#endif

void DesktopAudioBuffer::Push(std::span<const uint8_t> bytes, size_t offset, size_t size, int stride)
{
    if (bytes.empty() || (stride != 0 && stride != 4)) return;
    offset %= bytes.size();
    size = std::min(size, bytes.size());
    size -= size % 4; // Never split a stereo frame.
    // Keep only the newest 100 ms, including when a single buffer is larger.
    if (size / 2 > Capacity)
    {
        offset = (offset + size - Capacity * 2) % bytes.size();
        size = Capacity * 2;
    }
    for (size_t i = 0; i < size; i += 2)
    {
        const uint16_t sample = uint16_t(bytes[(offset + i) % bytes.size()]) |
                                uint16_t(bytes[(offset + i + 1) % bytes.size()]) << 8;
        if (m_count == Capacity) { m_head = (m_head + 2) % Capacity; m_count -= 2; }
        m_samples[(m_head + m_count++) % Capacity] = static_cast<int16_t>(sample);
    }
}
std::vector<int16_t> DesktopAudioBuffer::Take(bool deliver)
{
    if (!deliver)
    {
        Clear();
        return {};
    }
    std::vector<int16_t> result(m_count);
    for (size_t i = 0; i < m_count; ++i) result[i] = m_samples[(m_head + i) % Capacity];
    Clear();
    return result;
}
class DesktopAudioCapture::Impl
{
public:
    std::mutex mutex;
    DesktopAudioBuffer buffer;
    std::string error;
#ifdef BARISTA_DESKTOP_AUDIO
    pw_thread_loop* loop = nullptr;
    pw_stream* stream = nullptr;
    bool loopStarted = false, formatValid = false;
    static void Process(void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        while (auto* queued = pw_stream_dequeue_buffer(self.stream))
        {
            auto* buffer = queued->buffer;
            if (self.formatValid && buffer && buffer->n_datas == 1)
            {
                const auto& plane = buffer->datas[0];
                if (plane.data && plane.chunk && !(plane.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED))
                {
                    std::unique_lock lock(self.mutex, std::try_to_lock);
                    if (lock) self.buffer.Push({static_cast<const uint8_t*>(plane.data), plane.maxsize},
                        plane.chunk->offset, plane.chunk->size, plane.chunk->stride);
                }
            }
            pw_stream_queue_buffer(self.stream, queued);
        }
    }
    static void Format(void* data, uint32_t id, const spa_pod* parameter)
    {
        if (id != SPA_PARAM_Format) return;
        auto& self = *static_cast<Impl*>(data);
        spa_audio_info_raw info{};
        self.formatValid = parameter && spa_format_audio_raw_parse(parameter, &info) >= 0 &&
            info.format == SPA_AUDIO_FORMAT_S16_LE && info.rate == 48000 && info.channels == 2;
        std::lock_guard lock(self.mutex);
        self.buffer.Clear();
        if (parameter && !self.formatValid) self.error = "The audio server did not provide 48 kHz stereo PCM.";
    }
    static void State(void* data, pw_stream_state, pw_stream_state state, const char* error)
    {
        if (state != PW_STREAM_STATE_ERROR && state != PW_STREAM_STATE_UNCONNECTED) return;
        auto& self = *static_cast<Impl*>(data);
        std::lock_guard lock(self.mutex);
        self.buffer.Clear();
        self.error = error ? error : "The system audio connection was closed.";
    }
#endif
};
DesktopAudioCapture::DesktopAudioCapture() : m_impl(std::make_unique<Impl>()) {}
DesktopAudioCapture::~DesktopAudioCapture() { Stop(); }
bool DesktopAudioCapture::Start(std::string& error)
{
    Stop();
#ifdef BARISTA_DESKTOP_AUDIO
    static std::once_flag initialized;
    std::call_once(initialized, [] { pw_init(nullptr, nullptr); });
    auto& self = *m_impl;
    self.loop = pw_thread_loop_new("barista-system-audio", nullptr);
    if (!self.loop) { error = "Could not create the system audio loop."; return false; }
    static const pw_stream_events events = [] {
        pw_stream_events result{};
        result.version = PW_VERSION_STREAM_EVENTS;
        result.process = &Impl::Process;
        result.param_changed = &Impl::Format;
        result.state_changed = &Impl::State;
        return result;
    }();
    // Sink capture is deliberate: never open the default microphone. No device,
    // connector or GPU name is pinned; the session manager selects the output.
    self.stream = pw_stream_new_simple(pw_thread_loop_get_loop(self.loop), "Barista system audio",
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture",
            PW_KEY_MEDIA_ROLE, "Game", PW_KEY_STREAM_CAPTURE_SINK, "true",
            PW_KEY_NODE_NAME, "barista-system-audio", PW_KEY_NODE_LATENCY, "480/48000", nullptr),
        &events, &self);
    if (!self.stream) { error = "Could not connect to PipeWire for system audio."; Stop(); return false; }
    uint8_t storage[1024];
    auto builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_S16_LE;
    info.rate = 48000;
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod* format = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
    const int result = pw_stream_connect(self.stream, PW_DIRECTION_INPUT, PW_ID_ANY,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), &format, 1);
    if (result < 0 || pw_thread_loop_start(self.loop) < 0)
    {
        error = "Could not start system audio capture.";
        Stop();
        return false;
    }
    self.loopStarted = true;
    return true;
#else
    error = "System audio capture requires PipeWire on Linux.";
    return false;
#endif
}
void DesktopAudioCapture::Stop()
{
#ifdef BARISTA_DESKTOP_AUDIO
    auto& self = *m_impl;
    if (self.loopStarted) pw_thread_loop_stop(self.loop);
    self.loopStarted = false;
    if (self.stream) pw_stream_destroy(self.stream);
    self.stream = nullptr;
    if (self.loop) pw_thread_loop_destroy(self.loop);
    self.loop = nullptr;
    self.formatValid = false;
#endif
    std::lock_guard lock(m_impl->mutex);
    m_impl->buffer.Clear();
    m_impl->error.clear();
}
std::vector<int16_t> DesktopAudioCapture::Take(bool deliver)
{
    std::lock_guard lock(m_impl->mutex);
    return m_impl->buffer.Take(deliver);
}
std::string DesktopAudioCapture::Error()
{
    std::lock_guard lock(m_impl->mutex);
    return std::exchange(m_impl->error, {});
}
