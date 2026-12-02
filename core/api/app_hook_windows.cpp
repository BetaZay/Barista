#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <winrt/Windows.Data.Json.h>
#include "api/app_hook_wire.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace barista::api
{
namespace
{
using namespace mug;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Digest = std::array<uint8_t, 32>;

struct Endpoint
{
    uint16_t port;
    Digest key;
};

bool discover(Endpoint &endpoint, const std::atomic_bool &stopping)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return false;
    SC_HANDLE service = OpenServiceW(manager, L"Barista", SERVICE_QUERY_STATUS);
    CloseServiceHandle(manager);
    if (!service)
        return false;
    SERVICE_STATUS_PROCESS status{};
    DWORD n = 0;
    const BOOL queried = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status),
                                              sizeof(status), &n);
    CloseServiceHandle(service);
    if (!queried || status.dwCurrentState != SERVICE_RUNNING)
        return false;
    winrt::file_handle pipe(CreateFileW(LR"(\\.\pipe\Barista.Status.v1)", FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
                                   0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                   nullptr));
    if (!pipe)
        return false;
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe.get(), &pid) || pid != status.dwProcessId)
        return false;
    constexpr char query[] = "{\"method\":\"GetAppHook\",\"args\":[]}\n";
    if (!WriteFile(pipe.get(), query, sizeof(query) - 1, &n, nullptr) || n != sizeof(query) - 1)
        return false;
    std::string reply;
    const auto deadline = Clock::now() + 2s;
    while (!stopping && Clock::now() < deadline && reply.size() < 4096)
    {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, &available, nullptr))
            return false;
        if (!available)
        {
            std::this_thread::sleep_for(10ms);
            continue;
        }
        char buf[512];
        if (!ReadFile(pipe.get(), buf, std::min<DWORD>(available, sizeof(buf)), &n, nullptr) || !n)
            return false;
        reply.append(buf, n);
        if (reply.back() == '\n')
            break;
    }
    if (reply.empty() || reply.back() != '\n')
        return false;
    const auto response = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(reply));
    if (!response.GetNamedBoolean(L"ok", false))
        return false;
    const auto result = response.GetNamedObject(L"result");
    const double port = result.GetNamedNumber(L"port");
    if (!(port >= 1 && port <= 65535) || port != static_cast<int>(port))
        return false;
    const auto token = result.GetNamedString(L"token");
    if (token.size() != 64)
        return false;
    for (size_t i = 0; i < token.size(); ++i)
    {
        const wchar_t c = token[i];
        const int digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
        if (digit < 0)
            return false;
        if (i % 2 == 0)
            endpoint.key[i / 2] = static_cast<uint8_t>(digit << 4);
        else
            endpoint.key[i / 2] |= static_cast<uint8_t>(digit);
    }
    endpoint.port = static_cast<uint16_t>(port);
    return true;
}

bool transfer(SOCKET sock, uint8_t *p, size_t size, bool writing)
{
    while (size)
    {
        const int n = writing ? send(sock, reinterpret_cast<const char *>(p), static_cast<int>(size), 0)
                              : recv(sock, reinterpret_cast<char *>(p), static_cast<int>(size), 0);
        if (n <= 0)
            return false;
        p += n;
        size -= n;
    }
    return true;
}

bool proof(const Digest &key, std::string_view role, const Digest &client, const Digest &server, Digest &result)
{
    std::vector<uint8_t> message(role.begin(), role.end());
    message.insert(message.end(), client.begin(), client.end());
    message.insert(message.end(), server.begin(), server.end());
    return BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()),
                      message.data(), static_cast<ULONG>(message.size()), result.data(),
                      static_cast<ULONG>(result.size())) == 0;
}

bool authenticate(SOCKET sock, const Digest &key)
{
    Digest client{}, server{}, received{}, expected{};
    uint8_t magic[] = {'B', 'M', 'H', '1'};
    if (BCryptGenRandom(nullptr, client.data(), static_cast<ULONG>(client.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) ||
        !transfer(sock, magic, sizeof(magic), true) || !transfer(sock, client.data(), 32, true) ||
        !transfer(sock, server.data(), 32, false) || !transfer(sock, received.data(), 32, false) ||
        !proof(key, "host", client, server, expected) || received != expected ||
        !proof(key, "app", client, server, expected) || !transfer(sock, expected.data(), 32, true))
        return false;
    uint8_t accepted = 0;
    return transfer(sock, &accepted, 1, false) && accepted == 1;
}

bool packet(SOCKET sock, uint32_t type, uint32_t id, uint32_t offset, std::span<const uint8_t> payload)
{
    if (payload.size() > Chunk)
        return false;
    std::array<uint8_t, 20 + Chunk> bytes;
    put(bytes.data(), static_cast<uint32_t>(16 + payload.size()));
    put(bytes.data() + 4, 0x3147554d);
    put(bytes.data() + 8, type);
    put(bytes.data() + 12, id);
    put(bytes.data() + 16, offset);
    std::copy(payload.begin(), payload.end(), bytes.begin() + 20);
    return transfer(sock, bytes.data(), 20 + payload.size(), true);
}

bool frame(SOCKET sock, uint32_t type, uint32_t id, const Rgb &rgb, const std::atomic_bool &stopping)
{
    if (rgb.bytes.empty())
        return true;
    const auto i420 = AppHook::rgb_to_i420(rgb.bytes, rgb.width, rgb.height);
    for (size_t i = 0; i < i420.size(); i += Chunk)
        if (stopping || !packet(sock, type, id, static_cast<uint32_t>(i),
                                std::span(i420).subspan(i, std::min(Chunk, i420.size() - i))))
            return false;
    return true;
}
} // namespace

class AppHook::Impl
{
  public:
    explicit Impl(bool server) : server(server) {}
    bool server;
    mutable std::mutex mutex;
    std::thread worker;
    std::atomic_bool stopping{false}, linked{false};
    bool active = false, rumble = false;
    Rgb pending, idle;
    uint64_t revision = 0, idleRevision = 0;
    std::vector<int16_t> pcm;
    std::array<uint8_t, 128> input{};
    Clock::time_point inputTime{};
    std::deque<KeyboardCommand> commands;
    std::deque<KeyboardResult> results;
    std::string reason;

    bool receive(SOCKET sock)
    {
        uint8_t header[4];
        if (!transfer(sock, header, sizeof(header), false))
            return false;
        const size_t size = get(header);
        if (size < 16 || size > 16 + Chunk)
            return false;
        std::array<uint8_t, 16 + Chunk> record;
        if (!transfer(sock, record.data(), size, false) || get(record.data()) != 0x3147554d)
            return false;
        const uint32_t type = get(record.data() + 4);
        std::lock_guard lock(mutex);
        if (type == Input && size == 144)
        {
            std::copy_n(record.data() + 16, 128, input.data());
            inputTime = Clock::now();
        }
        else if (type == Reject)
        {
            reason.assign(reinterpret_cast<const char *>(record.data() + 16), size - 16);
            return false;
        }
        else if (type == KeyboardReply && size >= 20 && get(record.data() + 16) <= 2 && results.size() < 16)
        {
            KeyboardResult result{get(record.data() + 8), static_cast<KeyboardOutcome>(get(record.data() + 16)),
                                  std::string(reinterpret_cast<const char *>(record.data() + 20), size - 20)};
            std::vector<uint32_t> chars;
            if (!result.id || !Utf8Characters(result.text, chars) || chars.size() > 1024 ||
                (result.outcome != KeyboardOutcome::Submitted && !result.text.empty()))
                return false;
            results.push_back(std::move(result));
        }
        else
            return false;
        return true;
    }

    void session(SOCKET sock)
    {
        uint32_t id = 0;
        uint64_t lastIdle = 0;
        Clock::time_point heartbeat{};
        bool lastActive = false, lastRumble = false;
        {
            std::lock_guard lock(mutex);
            linked = true;
            ++revision;
            reason.clear();
        }
        while (!stopping)
        {
            Rgb next, logo;
            bool on, vibrating;
            std::vector<int16_t> audio;
            std::deque<KeyboardCommand> keyboard;
            {
                std::lock_guard lock(mutex);
                next = std::exchange(pending, {});
                if (lastIdle != idleRevision)
                {
                    logo = idle;
                    lastIdle = idleRevision;
                }
                audio.swap(pcm);
                keyboard.swap(commands);
                on = active;
                vibrating = active && rumble;
            }
            const auto now = Clock::now();
            if (now >= heartbeat || lastActive != on || lastRumble != vibrating)
            {
                const uint8_t a = on, r = vibrating;
                if (!packet(sock, Active, 0, 0, {&a, 1}) || !packet(sock, Rumble, 0, 0, {&r, 1}))
                    break;
                lastActive = on;
                lastRumble = vibrating;
                heartbeat = now + 250ms;
            }
            for (const auto &cmd : keyboard)
            {
                auto data = cmd.cancel ? std::vector<uint8_t>{} : EncodeKeyboard(cmd.request);
                if (!packet(sock, cmd.cancel ? KeyboardCancel : KeyboardOpen, cmd.request.id, 0, data))
                    return;
            }
            const std::span<const uint8_t> audioBytes(reinterpret_cast<const uint8_t *>(audio.data()),
                                                      audio.size() * 2);
            for (size_t i = 0; i < audioBytes.size(); i += Chunk)
                if (!packet(sock, Pcm, 0, 0, audioBytes.subspan(i, std::min(Chunk, audioBytes.size() - i))))
                    return;
            if (!frame(sock, Idle, ++id, logo, stopping) || !frame(sock, Video, ++id, next, stopping))
                break;
            WSAPOLLFD fd{sock, POLLRDNORM, 0};
            const int ready = WSAPoll(&fd, 1, 2);
            if (ready < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
                break;
            if (ready && !receive(sock))
                break;
        }
    }

    void run()
    {
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            return;
        try
        {
            winrt::init_apartment();
            while (!stopping)
            {
                Endpoint endpoint{};
                bool found = false;
                try
                {
                    found = discover(endpoint, stopping);
                }
                catch (const winrt::hresult_error &)
                {
                }
                if (found && !stopping)
                {
                    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                    if (sock != INVALID_SOCKET)
                    {
                        DWORD timeout = 1500;
                        int noDelay = 1;
                        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout),
                                   sizeof(timeout));
                        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout),
                                   sizeof(timeout));
                        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&noDelay),
                                   sizeof(noDelay));
                        sockaddr_in addr{};
                        addr.sin_family = AF_INET;
                        addr.sin_port = htons(endpoint.port);
                        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                        if (connect(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0 &&
                            authenticate(sock, endpoint.key))
                            session(sock);
                        closesocket(sock);
                        std::lock_guard lock(mutex);
                        if (linked)
                            ++revision;
                        linked = false;
                        inputTime = {};
                        pcm.clear();
                        commands.clear();
                        results.clear();
                        pending = {};
                    }
                }
                for (int i = 0; i < 20 && !stopping; ++i)
                    std::this_thread::sleep_for(50ms);
            }
            winrt::uninit_apartment();
        }
        catch (const winrt::hresult_error &)
        {
        }
        WSACleanup();
    }
};

AppHook::AppHook(bool server) : m_impl(std::make_unique<Impl>(server)) {}
AppHook::~AppHook()
{
    stop();
}
bool AppHook::start(const std::string &path, std::string &error)
{
    if (m_impl->server || (path != "" && path != "barista://local"))
    {
        error = "Choose the local Barista Windows service.";
        return false;
    }
    if (m_impl->worker.joinable())
    {
        error = "AppHook already started";
        return false;
    }
    m_impl->stopping = false;
    m_impl->worker = std::thread([this] { m_impl->run(); });
    return true;
}
void AppHook::stop()
{
    m_impl->stopping = true;
    if (m_impl->worker.joinable())
        m_impl->worker.join();
}
bool AppHook::connected() const
{
    return m_impl->linked;
}
void AppHook::set_active(bool active)
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->active = active;
    if (!active)
    {
        m_impl->pending = {};
        m_impl->pcm.clear();
        m_impl->rumble = false;
    }
}
void AppHook::submit_rgb(std::vector<uint8_t> rgb, unsigned width, unsigned height, bool idle)
{
    if (!width || !height || width > 8192 || height > 8192 || rgb.size() != size_t(width) * height * 3)
        return;
    std::unique_lock lock(m_impl->mutex, std::try_to_lock);
    if (!lock)
        return;
    if (idle)
    {
        m_impl->idle = {std::move(rgb), width, height};
        ++m_impl->idleRevision;
    }
    else
        m_impl->pending = {std::move(rgb), width, height};
}
void AppHook::submit_pcm(std::span<const int16_t> samples)
{
    if (samples.size() % 2 || samples.size() > MaxAudioSamples)
        return;
    std::unique_lock lock(m_impl->mutex, std::try_to_lock);
    if (!lock || !m_impl->linked || !m_impl->active)
        return;
    auto &audio = m_impl->pcm;
    audio.insert(audio.end(), samples.begin(), samples.end());
    if (audio.size() > MaxAudioSamples)
        audio.erase(audio.begin(), audio.end() - MaxAudioSamples);
}
void AppHook::submit_rumble(bool on)
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->rumble = on;
}
bool AppHook::read_input(std::array<uint8_t, 128> &report) const
{
    std::lock_guard lock(m_impl->mutex);
    if (!m_impl->linked || Clock::now() - m_impl->inputTime > 500ms)
        return false;
    report = m_impl->input;
    return true;
}
bool AppHook::request_keyboard(const KeyboardRequest &r)
{
    std::lock_guard lock(m_impl->mutex);
    if (!m_impl->linked || !ValidKeyboard(r) || m_impl->commands.size() >= 16)
        return false;
    m_impl->commands.push_back({r, false, 0});
    return true;
}
bool AppHook::cancel_keyboard(uint32_t id)
{
    std::lock_guard lock(m_impl->mutex);
    if (!id || !m_impl->linked || m_impl->commands.size() >= 16)
        return false;
    KeyboardCommand cmd;
    cmd.cancel = true;
    cmd.request.id = id;
    m_impl->commands.push_back(std::move(cmd));
    return true;
}
bool AppHook::read_keyboard_result(KeyboardResult &result)
{
    std::lock_guard lock(m_impl->mutex);
    if (m_impl->results.empty())
        return false;
    result = std::move(m_impl->results.front());
    m_impl->results.pop_front();
    return true;
}
uint64_t AppHook::connection_revision() const
{
    std::lock_guard lock(m_impl->mutex);
    return m_impl->revision;
}
std::string AppHook::rejection_reason() const
{
    std::lock_guard lock(m_impl->mutex);
    return m_impl->reason;
}
bool AppHook::set_idle_frame(std::span<const uint8_t>)
{
    return false;
}
void AppHook::submit_input(std::span<const uint8_t>) {}
bool AppHook::read_rumble() const
{
    return false;
}
bool AppHook::read_video(std::span<uint8_t>, bool &active)
{
    active = false;
    return false;
}
void AppHook::read_pcm(std::span<uint8_t> out)
{
    std::fill(out.begin(), out.end(), 0);
}
bool AppHook::read_keyboard_command(KeyboardCommand &)
{
    return false;
}
bool AppHook::submit_keyboard_result(const KeyboardResult &, uint64_t)
{
    return false;
}
AppHook::ConnectedAppInfo AppHook::connected_app() const
{
    return {};
}
bool AppHook::read_app_lock(const std::string &, ConnectedAppInfo &)
{
    return false;
}
uint64_t AppHook::idle_revision() const
{
    std::lock_guard lock(m_impl->mutex);
    return m_impl->idleRevision;
}
} // namespace barista::api
