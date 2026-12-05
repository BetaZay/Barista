#pragma once

#include "app_hook_clients.h"
#include "guest_console.h"
#include "guest_reply.h"
#include <QJsonObject>
#include <QProcess>
#include <atomic>

namespace barista::windows
{
class GuestSession final
{
public:
    explicit GuestSession(const std::atomic_bool& stopping) : m_stopping(stopping) {}
    ~GuestSession();
    bool start(const QString& busId, const QString& stateFile, QString& error);
    GuestReply call(QJsonObject request, QJsonValue& result, QString& error);
    bool close(int timeoutMs = 20000, QString* error = nullptr);
    bool running() const { return m_process.state() != QProcess::NotRunning; }
    QJsonObject appHook(quint32 pipeClientPid);
    void resolveAppHookClient(QJsonObject& status) const { m_appHookClients.identify(m_mediaPort, status); }

private:
    QString m_controlError;
    GuestConsole m_console;
    QProcess m_process;
    const std::atomic_bool& m_stopping;
    void* m_job = nullptr;
    quint16 m_mediaPort = 0;
    QByteArray m_mediaToken;
    AppHookClients m_appHookClients;
};
}
