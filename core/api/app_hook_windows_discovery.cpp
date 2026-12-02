#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Data.Json.h>
#include "api/app_hook_windows_discovery.h"
#include <algorithm>
#include <chrono>
#include <thread>

namespace barista::api::windows
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
bool DiscoverEndpoint(Endpoint &endpoint, const std::atomic_bool &stopping)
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
}
