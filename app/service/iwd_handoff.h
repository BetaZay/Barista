#pragma once

#include "session_interface.h"

#include <QDBusConnection>
#include <QString>

namespace barista
{
// Owned by the service for the worker's entire lifetime, including AP restarts.
class IwdHandoff
{
public:
    explicit IwdHandoff(QDBusConnection bus);
    ~IwdHandoff();
    IwdHandoff(const IwdHandoff&) = delete;
    IwdHandoff& operator=(const IwdHandoff&) = delete;

    bool Acquire(const QString& base);
    QString Interface() const { return m_interface; }
    bool Release();
    QString Failure() const { return m_failure; }
    bool RollbackFailed() const { return m_rollbackFailed; }

private:
    bool Fail(const QString& reason);
    QDBusConnection m_bus;
    SessionInterface m_ap;
    QString m_interface, m_failure;
    QString m_iwdOwner, m_iwdDevice, m_nmOwner, m_nmDevice;
    bool m_restorePower = false, m_restoreManaged = false, m_created = false;
    bool m_rollbackFailed = false;
};
}
