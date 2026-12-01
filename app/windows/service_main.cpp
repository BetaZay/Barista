#include "guest_status.h"
#include "host_service.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <windows.h>
#include <sddl.h>
#include <atomic>

namespace
{
using namespace barista::windows;
SERVICE_STATUS_HANDLE statusHandle = nullptr;
std::atomic_bool stopping = false;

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

DWORD Serve(const QString& name, bool managed)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;OW)(A;;GA;;;LS)(A;;GR;;;IU)", SDDL_REVISION_1, &descriptor, nullptr))
        return GetLastError();
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const auto path = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
    HANDLE pipe = CreateNamedPipeW(path.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED |
        FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 8192, 0, 0, &attributes);
    const DWORD createError = pipe == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    LocalFree(descriptor);
    if (createError) return createError;
    OVERLAPPED operation{};
    operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!operation.hEvent) { const auto error = GetLastError(); CloseHandle(pipe); return error; }
    if (managed) Report(SERVICE_RUNNING);
    DWORD error = ConnectNamedPipe(pipe, &operation) ? ERROR_SUCCESS : GetLastError();
    DWORD bytes = 0;
    if (error == ERROR_PIPE_CONNECTED) error = ERROR_SUCCESS;
    if (error == ERROR_IO_PENDING)
    {
        for (int i = 0; i < 60 && !stopping.load(); ++i)
            if (WaitForSingleObject(operation.hEvent, 250) != WAIT_TIMEOUT) break;
        if (!GetOverlappedResult(pipe, &operation, &bytes, FALSE))
        {
            error = GetLastError();
            CancelIoEx(pipe, &operation);
            GetOverlappedResult(pipe, &operation, &bytes, TRUE);
        }
        else error = ERROR_SUCCESS;
    }
    if (error == ERROR_SUCCESS && !stopping.load())
    {
        // Both paths are relative to the installed service binary. Client data
        // never selects an executable, disk, command, USB device or path.
        const auto runtime = QCoreApplication::applicationDirPath() + "/../runtime/";
        QString result;
        const bool ok = ReadGuestStatus(runtime + "guest.qcow2",
            runtime + "qemu/qemu-system-x86_64.exe", result, &stopping);
        const auto reply = QJsonDocument(QJsonObject{{"ok", ok}, {"result", result}})
            .toJson(QJsonDocument::Compact) + '\n';
        OVERLAPPED write{};
        write.hEvent = operation.hEvent;
        ResetEvent(write.hEvent);
        if (!WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &bytes, &write))
        {
            error = GetLastError();
            if (error == ERROR_IO_PENDING)
            {
                if (WaitForSingleObject(write.hEvent, 5000) != WAIT_OBJECT_0) CancelIoEx(pipe, &write);
                error = GetOverlappedResult(pipe, &write, &bytes, TRUE) ? ERROR_SUCCESS : GetLastError();
            }
        }
    }
    CloseHandle(operation.hEvent);
    CloseHandle(pipe);
    return error;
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
        if (id.isNull()) return 1;
        return Serve(QStringLiteral("Barista.Test.") + id.toString(QUuid::Id128), false) == ERROR_SUCCESS ? 0 : 1;
    }
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<wchar_t*>(barista::windows::HostServiceName), ServiceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}
