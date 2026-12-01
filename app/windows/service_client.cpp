#include "host_service.h"
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QThread>
#include <windows.h>

namespace barista::windows
{
bool ReadServicePipe(const QString& name, DWORD expectedPid, QString& result)
{
    QDeadlineTimer startup(10000);
    QLocalSocket pipe;
    while (!startup.hasExpired())
    {
        pipe.connectToServer(name, QIODevice::ReadOnly);
        if (pipe.waitForConnected(250)) break;
        pipe.abort();
        QThread::msleep(50);
    }
    ULONG pid = 0;
    if (pipe.state() != QLocalSocket::ConnectedState ||
        !GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(pipe.socketDescriptor()), &pid) || pid != expectedPid)
    {
        result = QStringLiteral("Could not verify the Windows service connection.");
        return false;
    }
    pipe.setReadBufferSize(8193);
    QDeadlineTimer deadline(220000);
    while (!pipe.canReadLine() && pipe.bytesAvailable() < 8193 && !deadline.hasExpired() &&
        pipe.state() == QLocalSocket::ConnectedState)
        pipe.waitForReadyRead(1000);
    if (!pipe.canReadLine() || pipe.bytesAvailable() > 8192)
    {
        result = QStringLiteral("Windows service did not return a complete status.");
        return false;
    }
    const auto message = QJsonDocument::fromJson(pipe.readLine()).object();
    if (!message.value("ok").isBool() || !message.value("result").isString())
    {
        result = QStringLiteral("Unrecognized Windows service reply.");
        return false;
    }
    result = message.value("result").toString();
    return message.value("ok").toBool();
}

std::optional<bool> InstalledGuestStatus(QString& result)
{
    auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) { result = QStringLiteral("Cannot query the Windows service manager."); return false; }
    auto service = OpenServiceW(manager, HostServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    const DWORD openError = service ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(manager);
    if (!service)
    {
        if (openError == ERROR_SERVICE_DOES_NOT_EXIST) return std::nullopt;
        result = QStringLiteral("Cannot open the Windows backend service (%1).").arg(openError);
        return false;
    }
    // A single on-demand check owns the guest and pipe until it shuts down.
    if (!StartServiceW(service, 0, nullptr))
    {
        const auto error = GetLastError();
        CloseServiceHandle(service);
        result = error == ERROR_SERVICE_ALREADY_RUNNING ? QStringLiteral("A guest check is already running.") :
            QStringLiteral("Cannot start the Windows backend service (%1).").arg(error);
        return false;
    }
    SERVICE_STATUS_PROCESS status{};
    DWORD bytes = 0;
    QDeadlineTimer startup(10000);
    while (!startup.hasExpired() && QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
        reinterpret_cast<BYTE*>(&status), sizeof(status), &bytes) && status.dwCurrentState == SERVICE_START_PENDING)
        QThread::msleep(50);
    CloseServiceHandle(service);
    if (status.dwCurrentState != SERVICE_RUNNING || !status.dwProcessId)
    {
        result = QStringLiteral("Windows backend service failed to become ready.");
        return false;
    }
    return ReadServicePipe(StatusPipeName, status.dwProcessId, result);
}
}
