#pragma once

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
    bool call(QJsonObject request, QJsonValue& result, QString& error);
    void close();
    bool running() const { return m_process.state() != QProcess::NotRunning; }
    QJsonObject appHook() const;
    void resolveAppHookClient(QJsonObject& status, const QString& ownerSid) const;

private:
    bool receive(QJsonObject& reply, int timeoutMs, QString& error);
    QProcess m_process;
    const std::atomic_bool& m_stopping;
    void* m_job = nullptr;
    quint16 m_mediaPort = 0;
    QByteArray m_mediaToken;
};
}
