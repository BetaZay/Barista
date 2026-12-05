#include "host_backend.h"
#include "host_service.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUuid>
#include <windows.h>
#include <sddl.h>
#include <atomic>

namespace
{
using namespace barista::windows;
SERVICE_STATUS_HANDLE statusHandle = nullptr;
std::atomic_bool stopping = false;
constexpr int RequestLimit = 8192;
constexpr int ReplyLimit = 65536;

void Report(DWORD state, DWORD error = NO_ERROR)
{
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwWin32ExitCode = error;
    if (state == SERVICE_RUNNING) status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    if (state == SERVICE_STOP_PENDING) { status.dwWaitHint = 40000; status.dwCheckPoint = 1; }
    SetServiceStatus(statusHandle, &status);
}

DWORD WINAPI Control(DWORD code, DWORD, void*, void*)
{
    if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN)
    {
        stopping.store(true);
        Report(SERVICE_STOP_PENDING);
    }
    return NO_ERROR;
}

// Every pending operation is reaped before its OVERLAPPED or buffer is reused.
DWORD Complete(HANDLE pipe, OVERLAPPED& op, DWORD error, QDeadlineTimer deadline, DWORD& count)
{
    if (error != ERROR_IO_PENDING) return error;
    while (!stopping && !deadline.hasExpired())
    {
        const DWORD waited = WaitForSingleObject(op.hEvent, 100);
        if (waited == WAIT_OBJECT_0)
            return GetOverlappedResult(pipe, &op, &count, FALSE) ? ERROR_SUCCESS : GetLastError();
        if (waited == WAIT_FAILED) break;
    }
    CancelIoEx(pipe, &op);
    GetOverlappedResult(pipe, &op, &count, TRUE);
    return stopping ? ERROR_OPERATION_ABORTED : ERROR_TIMEOUT;
}

DWORD Read(HANDLE pipe, HANDLE event, char* buffer, DWORD length, QDeadlineTimer deadline, DWORD& count)
{
    OVERLAPPED op{};
    op.hEvent = event;
    ResetEvent(event);
    if (ReadFile(pipe, buffer, length, &count, &op)) return ERROR_SUCCESS;
    return Complete(pipe, op, GetLastError(), deadline, count);
}

QString CallerSid(HANDLE pipe)
{
    // Named-pipe impersonation identifies the author of the most recent read.
    // OpenAsSelf allows querying an identification-level token.
    HANDLE token = nullptr;
    if (!ImpersonateNamedPipeClient(pipe)) return {};
    const BOOL opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    if (!RevertToSelf()) qFatal("Could not revert named pipe impersonation");
    if (!opened) return {};

    alignas(TOKEN_USER) BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    const BOOL read = GetTokenInformation(token, TokenUser, storage, sizeof(storage), &size);
    CloseHandle(token);
    LPWSTR text = nullptr;
    if (!read || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(storage)->User.Sid, &text)) return {};
    const QString sid = QString::fromWCharArray(text);
    LocalFree(text);
    return sid;
}

QJsonObject Error(const QString& message)
{
    return {{"ok", false}, {"error", message}};
}

DWORD Exchange(HANDLE pipe, HANDLE event, HostBackend& backend)
{
    QDeadlineTimer deadline(5000);
    QByteArray input;
    char buffer[1024];
    DWORD count = 0;
    while (!input.contains('\n') && input.size() < RequestLimit)
    {
        const DWORD length = static_cast<DWORD>(qMin<qsizetype>(sizeof(buffer), RequestLimit - input.size()));
        const DWORD error = Read(pipe, event, buffer, length, deadline, count);
        if (error != ERROR_SUCCESS) return error;
        if (!count) return ERROR_BROKEN_PIPE;
        input.append(buffer, count);
    }

    QJsonObject reply = Error("Invalid Windows service request.");
    if (stopping) return ERROR_OPERATION_ABORTED;
    if (input.indexOf('\n') == input.size() - 1)
    {
        const auto request = QJsonDocument::fromJson(input).object();
        if (request.value("method").isString() && request.value("args").isArray())
        {
            const QString sid = CallerSid(pipe);
            ULONG clientPid = 0;
            GetNamedPipeClientProcessId(pipe, &clientPid);
            reply = sid.isEmpty() ? Error("Unable to verify the Windows caller.")
                                  : backend.dispatch(sid, clientPid, request.value("method").toString(), request.value("args").toArray());
        }
    }

    auto wire = QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
    if (wire.size() > ReplyLimit)
        wire = QJsonDocument(Error("Windows service reply exceeds the size limit.")).toJson(QJsonDocument::Compact) + '\n';
    deadline = QDeadlineTimer(5000);
    qsizetype offset = 0;
    while (offset < wire.size())
    {
        OVERLAPPED op{};
        op.hEvent = event;
        ResetEvent(event);
        const DWORD remaining = static_cast<DWORD>(wire.size() - offset);
        if (!WriteFile(pipe, wire.constData() + offset, remaining, &count, &op))
        {
            const DWORD error = Complete(pipe, op, GetLastError(), deadline, count);
            if (error != ERROR_SUCCESS) return error;
        }
        if (!count) return ERROR_BROKEN_PIPE;
        offset += count;
    }

    // DisconnectNamedPipe discards unread data. The client closes after reading
    // the reply. An overlapped read lets SCM stop even if a client stays open.
    Read(pipe, event, buffer, 1, QDeadlineTimer(5000), count);
    return ERROR_SUCCESS;
}

DWORD Serve(const QString& name, bool managed, const QString& profilesDirectory = {})
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    // GR + FILE_WRITE_DATA. GENERIC_WRITE would also grant FILE_CREATE_PIPE_INSTANCE.
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;OW)(A;;GA;;;LS)(A;;0x12008b;;;IU)", SDDL_REVISION_1, &descriptor, nullptr))
        return GetLastError();
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const auto path = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
    const HANDLE pipe = CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
        FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, ReplyLimit, RequestLimit, 0, &attributes);
    const DWORD createError = pipe == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    LocalFree(descriptor);
    if (createError) return createError;
    const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) { const DWORD error = GetLastError(); CloseHandle(pipe); return error; }

    HostBackend backend(stopping, profilesDirectory);
    if (managed) Report(SERVICE_RUNNING);
    DWORD error = ERROR_SUCCESS;
    do
    {
        OVERLAPPED op{};
        op.hEvent = event;
        ResetEvent(event);
        DWORD count = 0;
        error = ConnectNamedPipe(pipe, &op) ? ERROR_SUCCESS : GetLastError();
        if (managed && error == ERROR_NO_DATA)
        {
            DisconnectNamedPipe(pipe);
            continue;
        }
        if (error == ERROR_PIPE_CONNECTED) error = ERROR_SUCCESS;
        error = Complete(pipe, op, error, managed ? QDeadlineTimer(QDeadlineTimer::Forever) : QDeadlineTimer(15000), count);
        if (error != ERROR_SUCCESS) break;
        error = Exchange(pipe, event, backend);
        DisconnectNamedPipe(pipe);
        // A client that times out or disconnects must not stop the service.
        if (managed) error = ERROR_SUCCESS;
    } while (managed && !stopping);

    CloseHandle(event);
    CloseHandle(pipe);
    return stopping ? ERROR_SUCCESS : error;
}

void WINAPI ServiceMain(DWORD, wchar_t**)
{
    statusHandle = RegisterServiceCtrlHandlerExW(HostServiceName, Control, nullptr);
    if (statusHandle) Report(SERVICE_STOPPED, Serve(StatusPipeName, true));
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // A separate private pipe lets the same worker run as an unprivileged
    // process in integration tests without registering a machine service.
    if (app.arguments().size() == 3 && app.arguments().at(1) == "--test-instance")
    {
        const QUuid id(app.arguments().at(2));
        QTemporaryDir profiles;
        if (id.isNull() || !profiles.isValid()) return 1;
        return Serve(QStringLiteral("Barista.Test.") + id.toString(QUuid::Id128), false, profiles.path()) == ERROR_SUCCESS ? 0 : 1;
    }
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<wchar_t*>(barista::windows::HostServiceName), ServiceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}
