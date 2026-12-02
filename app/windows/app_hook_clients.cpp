#include "app_hook_clients.h"
#include <QFileInfo>
#include <QScopeGuard>
#include <QtEndian>
#include <winsock2.h>
#include <windows.h>
#include <winternl.h>
#include <iphlpapi.h>

namespace barista::windows
{
namespace
{
struct Instance
{
    quint64 generation = 0;
    QString name;
};

Instance ProcessInstance(DWORD pid)
{
    // Recent Windows versions expose a unique process sequence number and
    // image basename without asking LocalService to open the desktop process.
    static const auto query = reinterpret_cast<decltype(&NtQuerySystemInformation)>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    // SystemBasicProcessInformation was added to the SDK after Windows 10.
    constexpr auto basicProcesses = static_cast<SYSTEM_INFORMATION_CLASS>(252);
    struct BasicProcess
    {
        ULONG next;
        HANDLE processId;
        HANDLE parentId;
        ULONG64 sequence;
        UNICODE_STRING image;
    };
    if (query)
    {
        std::vector<quint64> buffer(8192);
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            ULONG bytes = 0;
            const NTSTATUS result = query(basicProcesses, buffer.data(), static_cast<ULONG>(buffer.size() * sizeof(quint64)), &bytes);
            if (result == static_cast<NTSTATUS>(0xC0000004L)) // STATUS_INFO_LENGTH_MISMATCH
            {
                buffer.resize(bytes / sizeof(quint64) + 1024);
                continue;
            }
            if (result < 0) break;
            const auto* row = reinterpret_cast<const BasicProcess*>(buffer.data());
            for (;;)
            {
                if (HandleToULong(row->processId) == pid)
                    return {row->sequence, QString::fromWCharArray(row->image.Buffer, row->image.Length / sizeof(wchar_t))};
                if (!row->next) return {};
                row = reinterpret_cast<const BasicProcess*>(reinterpret_cast<const char*>(row) + row->next);
            }
        }
    }

    // Older Windows versions can identify accessible processes by start time.
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    const auto closeProcess = qScopeGuard([&] { CloseHandle(process); });
    FILETIME created{}, exited{}, kernel{}, user{};
    std::wstring path(32768, L'\0');
    DWORD chars = static_cast<DWORD>(path.size());
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user) ||
        !QueryFullProcessImageNameW(process, 0, path.data(), &chars)) return {};
    const quint64 time = (static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    return {time, QFileInfo(QString::fromWCharArray(path.data(), chars)).fileName()};
}
}

void AppHookClients::remember(quint32 pipeClientPid)
{
    if (!pipeClientPid) return;
    const auto instance = ProcessInstance(pipeClientPid);
    if (instance.name.isEmpty() || !instance.generation) return;

    // Discovery records belong exclusively to the current guest's verified owner.
    // Remember recent callers without retaining paths or a system-wide process list.
    std::erase_if(m_clients, [pipeClientPid](const Client& c) { return c.pid == pipeClientPid; });
    if (m_clients.size() == 32) m_clients.erase(m_clients.begin());
    m_clients.push_back({pipeClientPid, instance.name, instance.generation});
}

void AppHookClients::identify(quint16 mediaPort, QJsonObject& status) const
{
    if (!status.value("appConnected").toBool()) return;
    status["appName"] = QStringLiteral("Windows AppHook");
    status["appPid"] = 0;
    if (!mediaPort || m_clients.empty()) return;

    DWORD bytes = 0, result = ERROR_INSUFFICIENT_BUFFER;
    std::vector<DWORD> storage;
    // Connections can change between sizing and reading the system table.
    for (int attempt = 0; attempt < 4 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt)
    {
        storage.resize((bytes + sizeof(DWORD) - 1) / sizeof(DWORD));
        result = GetExtendedTcpTable(storage.empty() ? nullptr : storage.data(), &bytes, FALSE,
                                     AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
    }
    if (result != NO_ERROR || storage.empty()) return;
    const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(storage.data());
    const auto loopback = qToBigEndian<quint32>(INADDR_LOOPBACK);
    const auto port = qToBigEndian(mediaPort);
    quint32 pid = 0;
    for (DWORD i = 0; i < table->dwNumEntries; ++i)
    {
        const auto& row = table->table[i];
        if (row.dwState != MIB_TCP_STATE_ESTAB || row.dwLocalAddr != loopback ||
            row.dwRemoteAddr != loopback || static_cast<quint16>(row.dwRemotePort) != port) continue;
        if (pid) return; // A queued connector cannot take credit for the guest's active connection.
        pid = row.dwOwningPid;
    }
    for (const auto& client : m_clients)
    {
        if (client.pid != pid) continue;
        const auto current = ProcessInstance(pid);
        if (current.generation != client.generation || current.name != client.name) return;
        status["appName"] = client.name;
        status["appPid"] = static_cast<qint64>(pid);
        return;
    }
}
}
