#include "iwd_handoff.h"

#include <QCoreApplication>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QStringList>
#include <cstdio>

namespace
{
using Interfaces = QMap<QString, QVariantMap>;
using Objects = QMap<QDBusObjectPath, Interfaces>;
const QString iwdPath = "/net/connman/iwd/0/3";
const QString nmPath = "/org/freedesktop/NetworkManager/Devices/3";

struct Radio
{
    bool managed = true;
    bool powered = true;
    QString mode = "station";
    QString temporary;
    QString fail;
    QString loseReply;
    QStringList changes;
} radio;

// Both fake services live on the same private session bus as the client.
class WifiServices : public QDBusVirtualObject
{
public:
    QString introspect(const QString&) const override { return {}; }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& bus) override
    {
        const auto args = message.arguments();
        const auto method = message.member();
        auto error = [&] {
            return bus.send(message.createErrorReply(QDBusError::Failed, "Mock Wi-Fi failure"));
        };
        if (message.path() == "/" && message.interface() == "org.freedesktop.DBus.ObjectManager" &&
            method == "GetManagedObjects")
        {
            const QVariantMap properties{{"Name", "wlan0"}, {"Mode", radio.mode}, {"Powered", radio.powered}};
            const Objects devices{{QDBusObjectPath(iwdPath), {{"net.connman.iwd.Device", properties}}}};
            return bus.send(message.createReply(QVariant::fromValue(devices)));
        }
        if (message.path() == "/org/freedesktop/NetworkManager" &&
            message.interface() == "org.freedesktop.NetworkManager" && method == "GetDeviceByIpIface")
        {
            if (args.value(0).toString() != "wlan0") return error();
            return bus.send(message.createReply(QVariant::fromValue(QDBusObjectPath(nmPath))));
        }
        if (message.interface() != "org.freedesktop.DBus.Properties") return error();
        const QString property = args.value(1).toString();
        bool* value = nullptr;
        const auto device = args.value(0).toString();
        if (message.path() == nmPath && device == "org.freedesktop.NetworkManager.Device" && property == "Managed")
            value = &radio.managed;
        if (message.path() == iwdPath && device == "net.connman.iwd.Device" && property == "Powered")
            value = &radio.powered;
        if (!value) return error();
        if (method == "Get")
            return bus.send(message.createReply(QVariant::fromValue(QDBusVariant(*value))));
        if (method != "Set" || !args.value(2).canConvert<QDBusVariant>()) return error();
        const bool enabled = args.at(2).value<QDBusVariant>().variant().toBool();
        const QString change = property + (enabled ? "+" : "-");
        radio.changes.append(change);
        if (radio.fail == change) return error();
        *value = enabled;
        if (radio.loseReply == change) {
            radio.loseReply.clear();
            return bus.send(message.createErrorReply(QDBusError::NoReply, "Reply lost"));
        }
        return bus.send(message.createReply());
    }
};

bool Expect(const QStringList& expected)
{
    if (radio.changes == expected) return true;
    std::fprintf(stderr, "expected [%s], got [%s]\n", qPrintable(expected.join(", ")),
                 qPrintable(radio.changes.join(", ")));
    return false;
}
}

// Link this fixture instead of the kernel interface implementation.
namespace barista
{
SessionInterface::~SessionInterface() = default;

bool SessionInterface::Create(const QString& base, const QString& name)
{
    radio.changes.append("create");
    if (radio.fail == "create" || base != "wlan0" || name.isEmpty() || name.size() > 15 || name == base ||
        radio.managed || radio.powered || !radio.temporary.isEmpty()) return false;
    radio.temporary = name;
    return true;
}

bool SessionInterface::Remove()
{
    radio.changes.append("remove");
    radio.temporary.clear();
    return true;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    qDBusRegisterMetaType<Interfaces>();
    qDBusRegisterMetaType<Objects>();
    auto bus = QDBusConnection::sessionBus();
    WifiServices wifi;
    if (!bus.registerVirtualObject("/", &wifi, QDBusConnection::SubPath) ||
        !bus.registerService("org.freedesktop.NetworkManager")) return 1;

    auto passthrough = [&](const QString& base) {
        barista::IwdHandoff handoff(bus);
        return handoff.Acquire(base) && handoff.Interface() == base && handoff.Release() &&
               radio.changes.isEmpty();
    };
    if (!passthrough("wlan0")) return 2; // No iwd service.
    if (!bus.registerService("net.connman.iwd") || !passthrough("wlan1")) return 3;
    {
        // Never take over an existing hotspot.
        radio.mode = "ap";
        barista::IwdHandoff handoff(bus);
        if (handoff.Acquire("wlan0") || !radio.changes.isEmpty()) return 9;
    }

    for (const bool managed : {false, true})
    {
        for (const bool powered : {false, true})
        {
            radio = {};
            radio.managed = managed;
            radio.powered = powered;
            QStringList expected;
            if (managed) expected << "Managed-";
            if (powered) expected << "Powered-";
            expected << "create";
            {
                barista::IwdHandoff handoff(bus);
                if (!handoff.Acquire("wlan0") || radio.temporary.isEmpty() ||
                    handoff.Acquire("wlan0") || handoff.Interface() != radio.temporary ||
                    !Expect(expected)) return 4;
                // An interrupted session must also clean up in the destructor.
                if (managed && powered && (!handoff.Release() || !handoff.Release())) return 5;
            }
            expected << "remove";
            if (powered) expected << "Powered+";
            if (managed) expected << "Managed+";
            if (!Expect(expected) || radio.managed != managed || radio.powered != powered ||
                !radio.temporary.isEmpty()) return 6;
        }
    }

    for (const auto* failure : {"Managed-", "Powered-", "create"})
    {
        radio = {};
        radio.fail = failure;
        barista::IwdHandoff handoff(bus);
        if (handoff.Acquire("wlan0") || handoff.Failure().isEmpty() ||
            !radio.changes.contains(failure) || !radio.managed || !radio.powered ||
            !radio.temporary.isEmpty()) return 7;
        if (radio.fail != "create" && radio.changes.contains("create")) return 8;
    }

    // Losing access to iwd during cleanup must not strand NetworkManager.
    radio = {};
    {
        barista::IwdHandoff handoff(bus);
        if (!handoff.Acquire("wlan0")) return 10;
        radio.fail = "Powered+";
        if (handoff.Release() || !radio.managed || !radio.temporary.isEmpty()) return 11;
    }
    if (!Expect({"Managed-", "Powered-", "create", "remove", "Powered+", "Managed+"})) return 12;

    radio = {};
    barista::IwdHandoff handoff(bus);
    if (!handoff.Acquire("wlan0")) return 13;
    radio.loseReply = "Managed+";
    if (!handoff.Release() || !radio.managed || !radio.powered ||
        !Expect({"Managed-", "Powered-", "create", "remove", "Powered+", "Managed+", "Managed+"})) return 14;

    // A failed rollback needs separate advice even when the worker never ran.
    radio = {};
    radio.fail = "Managed+";
    radio.loseReply = "Powered-";
    if (handoff.Acquire("wlan0") || !handoff.RollbackFailed() || !radio.powered ||
        !Expect({"Managed-", "Powered-", "Powered+", "Managed+"})) return 15;
    return 0;
}
