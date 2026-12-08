#include "portal_capture.h"
#include <QCoreApplication>
#include <QDBusContext>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusArgument>
#include <QDBusMetaType>
#include <QDBusUnixFileDescriptor>
#include <QDBusObjectPath>
#include <QEventLoop>
#include <QTimer>
#include <QDBusVirtualObject>
#include <QSize>
#include <cmath>
#include <cstdio>
#include <stdexcept>

struct PortalStream
{
    uint node;
    QVariantMap properties;
};
Q_DECLARE_METATYPE(PortalStream)
QDBusArgument &operator<<(QDBusArgument &argument, const PortalStream &stream)
{
    argument.beginStructure();
    argument << stream.node << stream.properties;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, PortalStream &stream)
{
    argument.beginStructure();
    argument >> stream.node >> stream.properties;
    argument.endStructure();
    return argument;
}

class Request : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")
  public:
    using QObject::QObject;
  signals:
    void Response(uint code, const QVariantMap &results);
  public slots:
    void Close()
    {
    }
};
class Session : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Session")
  public:
    int closes = 0;
  public slots:
    void Close()
    {
        ++closes;
    }
  signals:
    void Closed();
};
class Portal : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.ScreenCast")
  public:
    int creates = 0, selections = 0, starts = 0, remotes = 0;
    bool validOptions = true;
    Session session;
    QDBusObjectPath Reply(const QVariantMap &options, uint code, const QVariantMap &results)
    {
        auto bus = QDBusConnection::sessionBus();
        auto sender = message().service().mid(1);
        sender.replace('.', '_');
        const QString path = "/org/freedesktop/portal/desktop/request/" + sender + '/' +
                             options.value("handle_token").toString();
        auto *request = new Request(this);
        if (!bus.registerObject(
                path, request, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals))
            throw std::runtime_error("cannot register request");
        QTimer::singleShot(5, request,
                           [request, code, results] { emit request->Response(code, results); });
        return QDBusObjectPath(path);
    }
  public slots:
    QDBusObjectPath CreateSession(const QVariantMap &options)
    {
        ++creates;
        return Reply(options, 0,
                     {{"session_handle", QString("/org/freedesktop/portal/desktop/session/test")}});
    }
    QDBusObjectPath SelectSources(const QDBusObjectPath &, const QVariantMap &options)
    {
        ++selections;
        validOptions &= options.value("types").toUInt() == 3 &&
                        !options.value("multiple").toBool() &&
                        options.value("cursor_mode").toUInt() == 2;
        return Reply(options, 0, {});
    }
    QDBusObjectPath Start(const QDBusObjectPath &, const QString &, const QVariantMap &options)
    {
        ++starts;
        if (starts <= 2)
            return Reply(options, 1, {}); // Cancellation releases the session.
        return Reply(options, 0, {{"streams", QVariant::fromValue(QList<PortalStream>{{7, {}}})}});
    }
    QDBusUnixFileDescriptor OpenPipeWireRemote(const QDBusObjectPath &, const QVariantMap &)
    {
        ++remotes;
        sendErrorReply(QDBusError::Failed, "No real PipeWire stream in this fixture");
        return {};
    }
};

// Test the combined RemoteDesktop/ScreenCast lifecycle without a desktop or radio.
class PointerPortal : public QDBusVirtualObject
{
public:
    using QDBusVirtualObject::QDBusVirtualObject;
    bool valid = true, grant = true, mappingIds = true;
    bool highDpi = false, missingSize = false, singleSource = false;
    QPoint secondPosition{1920, 0};
    QSize secondSize{1280, 720};
    int remotes = 0, closes = 0, presses = 0, releases = 0, moves = 0;
    double x = 0, y = 0;
    QString introspect(const QString&) const override { return {}; }
    bool handleMessage(const QDBusMessage& message, const QDBusConnection& bus) override
    {
        const auto method = message.member();
        const auto args = message.arguments();
        if (method == "Close") { ++closes; bus.send(message.createReply()); return true; }
        if (method == "OpenPipeWireRemote")
        {
            ++remotes; // Keep the mock call pending while input is tested, no real PipeWire needed.
            return true;
        }
        if (method.startsWith("NotifyPointer"))
        {
            valid &= message.interface() == "org.freedesktop.portal.RemoteDesktop";
            if (method == "NotifyPointerMotionAbsolute")
            {
                valid &= args[2].toUInt() == 8;
                ++moves; x = args[3].toDouble(); y = args[4].toDouble();
            }
            else if (method == "NotifyPointerButton")
            {
                valid &= args[2].toInt() == 0x110;
                if (args[3].toUInt()) ++presses; else ++releases;
            }
            bus.send(message.createReply()); return true;
        }
        valid &= message.interface() == (method == "SelectSources" ?
            "org.freedesktop.portal.ScreenCast" : "org.freedesktop.portal.RemoteDesktop");
        const auto options = qdbus_cast<QVariantMap>(args.last());
        QVariantMap result;
        if (method == "CreateSession") result.insert("session_handle", QString("/org/freedesktop/portal/desktop/session/pointer"));
        if (method == "SelectDevices") valid &= options.value("types").toUInt() == 2;
        if (method == "SelectSources") valid &= options.value("types").toUInt() == 1 && options.value("multiple").toBool();
        if (method == "Start")
        {
            result.insert("devices", uint(grant ? 2 : 0));
            QVariantMap left{{"position", QVariant::fromValue(QPoint(0, 0))}, {"size", QVariant::fromValue(QSize(1920, 1080))}};
            QVariantMap right{{"position", QVariant::fromValue(secondPosition)}};
            if (!missingSize)
            {
                right.insert("size", QVariant::fromValue(highDpi ? secondSize * 2 : secondSize));
                if (highDpi) right.insert("logical_size", QVariant::fromValue(secondSize));
            }
            if (mappingIds) { left.insert("mapping_id", "screen-left"); right.insert("mapping_id", "screen-right"); }
            result.insert("streams", QVariant::fromValue(singleSource ? QList<PortalStream>{{8, right}} : QList<PortalStream>{{7, left}, {8, right}}));
        }
        auto sender = message.service().mid(1); sender.replace('.', '_');
        const auto path = "/org/freedesktop/portal/desktop/request/" + sender + '/' + options.value("handle_token").toString();
        bus.send(message.createReply(QVariant::fromValue(QDBusObjectPath(path))));
        QTimer::singleShot(5, this, [bus, path, result] {
            auto response = QDBusMessage::createSignal(path, "org.freedesktop.portal.Request", "Response");
            response.setArguments({uint(0), result}); bus.send(response);
        });
        return true;
    }
};
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    // Opt-in workstation check; CTest always uses the isolated mock portal below.
    if (app.arguments().contains("--live"))
    {
        PortalCapture capture;
        QObject::connect(&capture, &PortalCapture::Frame, &app,
                         [&](const QImage &image)
                         {
                             std::printf("Captured desktop frame: %d x %d\n", image.width(),
                                         image.height());
                             capture.Stop();
                             QTimer::singleShot(100, &app, [&] { app.exit(0); });
                         });
        QObject::connect(&capture, &PortalCapture::Error, &app,
                         [&](const QString &error)
                         {
                             std::fprintf(stderr, "%s\n", error.toUtf8().constData());
                             app.exit(1);
                         });
        QTimer::singleShot(60000, &app,
                           [&]
                           {
                               capture.Stop();
                               app.exit(2);
                           });
        const auto monitorOption = app.arguments().indexOf("--monitor");
        QRect geometry;
        const auto geometryOption = app.arguments().indexOf("--geometry");
        if (geometryOption >= 0)
        {
            const auto parts = app.arguments().value(geometryOption + 1).split(',');
            if (parts.size() == 4) geometry = QRect(parts[0].toInt(), parts[1].toInt(), parts[2].toInt(), parts[3].toInt());
        }
        capture.Start(app.arguments().contains("--pointer"),
                      monitorOption >= 0 ? app.arguments().value(monitorOption + 1) : QString(), geometry);
        return app.exec();
    }
    auto bus = QDBusConnection::sessionBus();
    qDBusRegisterMetaType<PortalStream>();
    qDBusRegisterMetaType<QList<PortalStream>>();
    Portal portal;
    if (!bus.registerService("org.freedesktop.portal.Desktop") ||
        !bus.registerObject("/org/freedesktop/portal/desktop", &portal,
                            QDBusConnection::ExportAllSlots) ||
        !bus.registerObject("/org/freedesktop/portal/desktop/session/test", &portal.session,
                            QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals))
        return 1;
    PortalCapture capture;
    int errors = 0;
    for (int trial = 0; trial < 3; ++trial)
    {
        QEventLoop loop;
        const auto connection =
            QObject::connect(&capture, &PortalCapture::Error, &loop,
                             [&](const QString &)
                             {
                                 ++errors;
                                 QTimer::singleShot(25, &loop, &QEventLoop::quit);
                             });
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        capture.Start();
        loop.exec();
        QObject::disconnect(connection);
        if (errors != trial + 1 || portal.session.closes != trial + 1)
            return 2;
    }
    const bool screenCastPassed = portal.validOptions && portal.creates == 3 && portal.selections == 3 &&
                   portal.starts == 3 && portal.remotes == 1;
    if (!screenCastPassed) return 3;
    bus.unregisterObject("/org/freedesktop/portal/desktop", QDBusConnection::UnregisterTree);
    bus.unregisterService("org.freedesktop.portal.Desktop");
    auto pointerBus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "pointer-fixture");
    PointerPortal pointer;
    if (!pointerBus.registerService("org.freedesktop.portal.Desktop") ||
        !pointerBus.registerVirtualObject("/org/freedesktop/portal/desktop", &pointer, QDBusConnection::SubPath)) return 4;
    auto wait = [](int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };
    auto until = [&](auto predicate) {
        for (int count = 0; count < 100 && !predicate(); ++count) wait(10);
        return predicate();
    };
    auto trial = [&](const QString& name, const QRect& geometry, double expectedX, double expectedY) {
        const int remotes = pointer.remotes, presses = pointer.presses, moves = pointer.moves;
        const int releases = pointer.releases, closes = pointer.closes;
        capture.Start(true, name, geometry);
        if (!until([&] { return pointer.remotes > remotes; })) return false;
        capture.TouchPointer(true, .25, .75);
        if (!until([&] { return pointer.moves == moves + 1 && pointer.presses == presses + 1; })) return false;
        if (std::abs(pointer.x - expectedX) > .01 || std::abs(pointer.y - expectedY) > .01) return false;
        capture.TouchPointer(true, .5, .5);
        if (!until([&] { return pointer.moves == moves + 2; }) || pointer.presses != presses + 1) return false;
        capture.TouchPointer(false); // Disabling touch releases the drag while the capture stays open.
        if (!until([&] { return pointer.releases == releases + 1; }) || pointer.closes != closes) return false;
        capture.TouchPointer(false);
        capture.TouchPointer(true, .5, .5);
        if (!until([&] { return pointer.presses == presses + 2; }) || pointer.releases != releases + 1) return false;
        capture.Stop(); // Release the outstanding drag before closing the session.
        if (!until([&] { return pointer.releases == releases + 2 && pointer.closes == closes + 1; })) return false;
        capture.TouchPointer(true, .1, .1); wait(20);
        return pointer.moves == moves + 3 && pointer.valid;
    };
    if (!trial("screen-right", {}, 319.75, 539.25)) return 5;
    // Legacy KDE metadata: no mapping ID; negative coordinates and a 2x-scaled
    // pixel source must still select the logical monitor and pointer space.
    pointer.mappingIds = false;
    pointer.highDpi = true;
    pointer.secondPosition = QPoint(-1280, -720);
    if (!trial("selected-output", QRect(-1280, -720, 1280, 720), 319.75, 539.25)) return 6;
    // Portrait monitor and differently sized neighbors.
    pointer.highDpi = false;
    pointer.secondSize = QSize(720, 1280);
    pointer.secondPosition = QPoint(-720, 0);
    if (!trial("selected-output", QRect(-720, 0, 720, 1280), 179.75, 959.25)) return 7;
    // A portal that authoritatively returns just the user's selected output.
    pointer.singleSource = true;
    if (!trial("selected-output", {}, 179.75, 959.25)) return 8;
    pointer.singleSource = false;
    const int remotes = pointer.remotes, presses = pointer.presses;
    int closes = pointer.closes;
    capture.Start(true, "screen-disconnected");
    if (!until([&] { return pointer.closes > closes; }) || pointer.remotes != remotes) return 9;
    closes = pointer.closes;
    pointer.grant = false;
    capture.Start(true);
    if (!until([&] { return pointer.closes > closes; })) return 10;
    capture.TouchPointer(true, .5, .5); wait(20);
    if (pointer.presses != presses || pointer.remotes != remotes) return 11;
    pointer.grant = true;
    pointer.missingSize = true;
    pointer.singleSource = true;
    closes = pointer.closes;
    capture.Start(true);
    if (!until([&] { return pointer.closes > closes; })) return 12;
    capture.TouchPointer(true, .5, .5); wait(20);
    return pointer.remotes == remotes && pointer.presses == presses && pointer.valid ? 0 : 13;
}
#include "portal_capture_test.moc"
