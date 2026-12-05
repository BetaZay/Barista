#include "host_service.h"
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <memory>
#include <QThread>
#include <windows.h>

namespace barista::windows
{
namespace
{
bool Exchange(const QString& name, DWORD expectedPid, const QString& method, const QVariantList& arguments,
              QVariant& result, QString& error)
{
    QDeadlineTimer startup(20000);
    const auto path = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle pipe(nullptr, CloseHandle);
    DWORD openError = ERROR_FILE_NOT_FOUND;
    while (!startup.hasExpired())
    {
        HANDLE raw = CreateFileW(path.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
            0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (raw != INVALID_HANDLE_VALUE) { pipe.reset(raw); break; }
        openError = GetLastError();
        if (openError != ERROR_PIPE_BUSY && openError != ERROR_FILE_NOT_FOUND) break;
        QThread::msleep(80);
    }
    if (!pipe)
    {
        if (openError == ERROR_PIPE_BUSY) error = "The Windows service pipe is busy. Try again shortly.";
        else if (openError == ERROR_FILE_NOT_FOUND) error = "The Windows service pipe is unavailable.";
        else error = QStringLiteral("Could not open the Windows service pipe (Windows error %1).").arg(openError);
        return false;
    }
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe.get(), &pid))
    {
        error = QStringLiteral("Could not query the Windows service pipe's process ID (Windows error %1).").arg(GetLastError());
        return false;
    }
    if (pid != expectedPid)
    {
        error = "The Windows pipe's process ID does not match the service manager.";
        return false;
    }
    const QJsonObject request{{"method", method}, {"args", QJsonArray::fromVariantList(arguments)}};
    const auto wire = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    DWORD count = 0;
    if (wire.size() > 8192 || !WriteFile(pipe.get(), wire.constData(), DWORD(wire.size()), &count, nullptr) ||
        count != DWORD(wire.size()))
    {
        error = QStringLiteral("Could not send the Windows service request.");
        return false;
    }
    QDeadlineTimer deadline(310000);
    QByteArray reply;
    while (!deadline.hasExpired() && reply.size() <= 65536 && !reply.endsWith('\n'))
    {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, &available, nullptr)) break;
        if (!available) { QThread::msleep(25); continue; }
        char buffer[4096];
        if (!ReadFile(pipe.get(), buffer, qMin<DWORD>(available,sizeof(buffer)), &count, nullptr) || !count) break;
        reply.append(buffer, count);
    }
    const auto msg = reply.size() <= 65536 && reply.endsWith('\n') ?
        QJsonDocument::fromJson(reply).object() : QJsonObject{};
    if (!msg.value("ok").isBool())
    {
        error = QStringLiteral("Windows service did not return a complete reply.");
        return false;
    }
    if (!msg.value("ok").toBool())
    {
        error = msg.value("error").toString("Windows service request failed.");
        return false;
    }
    result = msg.value("result").toVariant();
    return true;
}

std::optional<bool> Invoke(const QString& method, const QVariantList& args, QVariant& result, QString& error)
{
    auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) { error = "Cannot query the Windows service manager."; return false; }
    auto service = OpenServiceW(manager, HostServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    const DWORD openError = service ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(manager);
    if (!service)
    {
        if (openError == ERROR_SERVICE_DOES_NOT_EXIST) return std::nullopt;
        error = QStringLiteral("Cannot open the Barista service (%1).").arg(openError);
        return false;
    }
    const DWORD startError = StartServiceW(service, 0, nullptr) ? ERROR_SUCCESS : GetLastError();
    if (startError != ERROR_SUCCESS && startError != ERROR_SERVICE_ALREADY_RUNNING)
    {
        CloseServiceHandle(service);
        error = QStringLiteral("Cannot start the Barista service (%1).").arg(startError);
        return false;
    }
    SERVICE_STATUS_PROCESS status{};
    DWORD bytes = 0;
    QDeadlineTimer deadline(10000);
    while (!deadline.hasExpired() && QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
        reinterpret_cast<BYTE*>(&status), sizeof(status), &bytes) && status.dwCurrentState == SERVICE_START_PENDING)
        QThread::msleep(50);
    CloseServiceHandle(service);
    if (status.dwCurrentState != SERVICE_RUNNING || !status.dwProcessId)
    {
        error = "Windows backend service failed to become ready.";
        return false;
    }
    return Exchange(StatusPipeName, status.dwProcessId, method, args, result, error);
}
}

bool CallHost(const QString& method, const QVariantList& args, QVariant& result, QString& error)
{
    const auto ok = Invoke(method, args, result, error);
    if (!ok.has_value()) error = "Install the offline Barista package to use the Windows backend.";
    return ok.value_or(false);
}

std::optional<bool> InstalledGuestStatus(QString& result)
{
    QVariant reply;
    const auto ok = Invoke("CheckLinuxBackend", {}, reply, result);
    if (ok.value_or(false)) result = reply.toString();
    return ok;
}

bool ReadServicePipe(const QString& name, DWORD expectedPid, QString& result, const QString& method)
{
    QVariant reply;
    const bool ok = Exchange(name, expectedPid, method, {}, reply, result);
    if (ok) result = reply.toString();
    return ok;
}
}
