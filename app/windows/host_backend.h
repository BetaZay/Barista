#pragma once
#include "guest_session.h"
#include <QJsonArray>
#include <QJsonObject>

namespace barista::windows
{
class HostBackend final
{
public:
    explicit HostBackend(const std::atomic_bool& stopping) : m_guest(stopping), m_stopping(stopping) {}
    QJsonObject dispatch(const QString& sid, quint32 pipeClientPid, const QString& method, const QJsonArray& args);
private:
    GuestSession m_guest;
    const std::atomic_bool& m_stopping;
    QString m_owner;
    QString m_adapter;
    QString m_sessionId;
    void close();
    bool guestCall(const QString& method, QJsonValue& value, QString& error);
    void cachePads();
};
}
