#include "iwd_handoff.h"

#include <QDBusConnectionInterface>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QUuid>
#include <utility>

namespace barista
{
namespace
{
constexpr auto Iwd = "net.connman.iwd";
constexpr auto IwdDevice = "net.connman.iwd.Device";
constexpr auto NetworkManager = "org.freedesktop.NetworkManager";
constexpr auto NmDevice = "org.freedesktop.NetworkManager.Device";
constexpr auto Properties = "org.freedesktop.DBus.Properties";
using Interfaces = QMap<QString, QVariantMap>;
using Objects = QMap<QDBusObjectPath, Interfaces>;

QDBusMessage Call(const QDBusConnection& bus, const QString& owner, const QString& path,
                  const QString& interface, const QString& method, const QVariantList& args = {})
{
    auto request = QDBusMessage::createMethodCall(owner, path, interface, method);
    request.setAutoStartService(false);
    request.setArguments(args);
    return bus.call(request, QDBus::Block, 2500);
}

bool SetFlag(const QDBusConnection& bus, const QString& owner, const QString& path,
             const QString& interface, const QString& property, bool enabled)
{
    const QVariantList args{interface, property, QVariant::fromValue(QDBusVariant(enabled))};
    auto reply = Call(bus, owner, path, Properties, "Set", args);
    // Restoration is idempotent. Allow one retry for a lost reply, while
    // still addressing the original daemon and device.
    if (enabled && reply.type() == QDBusMessage::ErrorMessage &&
        QDBusError(reply).type() == QDBusError::NoReply)
        reply = Call(bus, owner, path, Properties, "Set", args);
    return reply.type() == QDBusMessage::ReplyMessage;
}
}

IwdHandoff::IwdHandoff(QDBusConnection bus) : m_bus(std::move(bus))
{
    qDBusRegisterMetaType<Interfaces>();
    qDBusRegisterMetaType<Objects>();
}

IwdHandoff::~IwdHandoff()
{
    Release();
}

bool IwdHandoff::Fail(const QString& reason)
{
    m_failure = reason;
    m_rollbackFailed = !Release();
    return false;
}

bool IwdHandoff::Acquire(const QString& base)
{
    if (!m_interface.isEmpty() || base.isEmpty()) return false;
    m_failure.clear();
    m_rollbackFailed = false;
    m_interface = base;

    // Never start iwd by probing it. Pin both peers to their current bus
    // owners so a service restart cannot redirect our cleanup to a new device.
    if (!m_bus.interface()) return Fail("system bus unavailable");
    const auto owner = m_bus.interface()->serviceOwner(Iwd);
    if (!owner.isValid()) {
        if (owner.error().name() == "org.freedesktop.DBus.Error.NameHasNoOwner") return true;
        return Fail("cannot check iwd owner");
    }
    if (owner.value().isEmpty()) return true;
    m_iwdOwner = owner.value();
    const QDBusReply<Objects> reply = Call(m_bus, m_iwdOwner, "/",
        "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
    if (!reply.isValid()) return Fail("cannot inspect iwd devices");

    const auto devices = reply.value();
    QVariantMap device;
    for (auto it = devices.cbegin(); it != devices.cend(); ++it) {
        const auto properties = it.value().value(IwdDevice);
        if (properties.value("Name").toString() != base) continue;
        m_iwdDevice = it.key().path();
        device = properties;
        break;
    }
    if (device.isEmpty()) return true;
    if (device.value("Mode").toString() != "station" ||
        device.value("Powered").typeId() != QMetaType::Bool)
        return Fail("iwd device is not an available station");

    const auto nm = m_bus.interface()->serviceOwner(NetworkManager);
    if (!nm.isValid() || nm.value().isEmpty()) return Fail("cannot check network manager");
    m_nmOwner = nm.value();
    const QDBusReply<QDBusObjectPath> path = Call(m_bus, m_nmOwner,
        "/org/freedesktop/NetworkManager", NetworkManager, "GetDeviceByIpIface", {base});
    if (path.isValid()) {
        m_nmDevice = path.value().path();
        const QDBusReply<QDBusVariant> managed = Call(m_bus, m_nmOwner, m_nmDevice,
            Properties, "Get", {NmDevice, "Managed"});
        if (!managed.isValid() || managed.value().variant().typeId() != QMetaType::Bool)
            return Fail("cannot read management state");
        m_restoreManaged = managed.value().variant().toBool();
        if (m_restoreManaged && !SetFlag(m_bus, m_nmOwner, m_nmDevice, NmDevice, "Managed", false))
            return Fail("cannot release network management");
    } else if (path.error().name() != "org.freedesktop.NetworkManager.UnknownDevice") {
        return Fail("cannot identify network device");
    }

    // iwd owns its station even after NetworkManager releases it. Leave that
    // netdev down and create a sibling on the same PHY. iwd ignores netdevs
    // created by other clients after it has initialized the radio.
    m_restorePower = device.value("Powered").toBool();
    if (m_restorePower && !SetFlag(m_bus, m_iwdOwner, m_iwdDevice, IwdDevice, "Powered", false))
        return Fail("cannot pause iwd station");
    const auto name = "barista" + QUuid::createUuid().toString(QUuid::Id128).left(8);
    if (!m_ap.Create(base, name)) return Fail("cannot create temporary AP interface");
    m_created = true;
    m_interface = name;
    return true;
}

bool IwdHandoff::Release()
{
    // Try each step even if the adapter disappeared or a daemon exited.
    bool ok = true;
    if (std::exchange(m_created, false) && !m_ap.Remove()) ok = false;
    if (std::exchange(m_restorePower, false) &&
        !SetFlag(m_bus, m_iwdOwner, m_iwdDevice, IwdDevice, "Powered", true)) ok = false;
    if (std::exchange(m_restoreManaged, false) &&
        !SetFlag(m_bus, m_nmOwner, m_nmDevice, NmDevice, "Managed", true)) ok = false;
    m_interface.clear();
    return ok;
}
}
