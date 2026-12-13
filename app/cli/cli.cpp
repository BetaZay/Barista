#include "cli.h"
#include "api/types.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSettings>
#include <QTextStream>
#include <QTimer>
#include <QSaveFile>
#include <csignal>
#include <string_view>
#ifdef Q_OS_WIN
#include "../windows/host_inventory.h"
#include "../windows/guest_image.h"
#include "../windows/guest_status.h"
#include "../windows/host_service.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QLockFile>
#include <QStandardPaths>
#include <QUuid>
#endif
#ifdef BARISTA_LINUX_CONTROL
#include "../gamepad_subnet_warning.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#endif

namespace barista::cli
{
namespace
{
volatile std::sig_atomic_t interrupted = 0;
void Interrupt(int) { interrupted = 1; }

#ifdef Q_OS_WIN
int GuiSessionLease()
{
    QTextStream input(stdin), out(stdout), errors(stderr);
    const auto command = QJsonDocument::fromJson(input.readLine(2048).toUtf8()).object();
    const auto method = command.value("method").toString();
    const auto args = command.value("arguments").toVariant().toList();
    const QUuid adapter(args.value(0).toString());
    if ((method != "PairWithCountry" && method != "StartSessionWithCountry") || adapter.isNull())
        return 2;
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!QDir().mkpath(directory)) { errors << "Could not create the adapter lock directory."; return 1; }
    QLockFile lock(directory + "/radio-" + adapter.toString(QUuid::WithoutBraces) + ".lock");
    if (!lock.tryLock()) { errors << "Another Barista session is preparing this USB adapter."; return 1; }
    QString binding, error;
    out << "STAGE USB\n" << Qt::flush;
    if (!windows::SetUsbSharing(adapter.toString(), true, error, &binding)) {
        errors << error << '\n'; return 1;
    }
    QVariant result;
    out << "STAGE GUEST\n" << Qt::flush;
    bool success = windows::CallHost(method, args, result, error);
    if (success) {
        const auto session = result.toMap().value("windowsSessionId").toString();
        if (!QRegularExpression("^[0-9a-fA-F]{32}$").match(session).hasMatch()) {
            success = false;
            error = "Windows service returned an incompatible session identifier.";
        } else {
            out << "READY " << session << '\n' << Qt::flush;
            // Both normal Stop and an unexpected GUI exit close this pipe.
            input.readLine();
            success = windows::CallHost("StopSession", {session}, result, error);
        }
    }
    if (!success) errors << error << '\n';
    if (!windows::ReleaseUsbBinding(binding, error)) { errors << error << '\n'; return 1; }
    return success ? 0 : 1;
}
#endif

QStringList Interfaces()
{
    QStringList result;
    for (const auto& name : QDir("/sys/class/net").entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (QFileInfo::exists("/sys/class/net/" + name + "/phy80211")) result.append(name);
    return result;
}

#ifdef BARISTA_LINUX_CONTROL
constexpr auto CliService = "org.barista.Cli1";
constexpr auto CliPath = "/org/barista/Cli1";

// A second invocation asks the existing owner to stop. The privileged service's
// caller ownership rules remain unchanged, including cleanup on disconnection.
class SessionControl : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.barista.Cli1")
public:
    bool stopping = false;
public slots:
    void Stop() { stopping = true; }
};

QDBusMessage Call(const QDBusConnection& bus, const QString& method,
    const QVariantList& arguments = {}, bool cli = false)
{
    auto message = QDBusMessage::createMethodCall(cli ? CliService : "org.barista.Service1",
        cli ? CliPath : "/org/barista/Service1", cli ? CliService : "org.barista.Service1", method);
    message.setArguments(arguments);
    message.setAutoStartService(!cli);
    QDBusPendingCallWatcher watcher(bus.asyncCall(message, 150000));
    QEventLoop loop;
    QObject::connect(&watcher, &QDBusPendingCallWatcher::finished, &loop, &QEventLoop::quit);
    if (!watcher.isFinished()) loop.exec();
    return watcher.reply();
}

#endif
#if defined(BARISTA_LINUX_CONTROL) || defined(Q_OS_WIN)
void Wait(int milliseconds = 250)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

void PrintStatus(const QVariantMap& status, QTextStream& out)
{
    out << "Phase: " << status.value("phase").toString()
        << "\nInterface: " << status.value("interface").toString()
        << "\nMode: " << status.value("mode").toString()
        << "\nGamePad connected: " << (status.value("connected").toBool() ? "yes" : "no") << '\n';
    if (status.value("batteryAvailable").toBool())
        out << "Battery: " << status.value("battery").toUInt() << "%\n";
    if (status.value("appConnected").toBool())
        out << "Application: " << status.value("appName").toString() << '\n';
    if (!status.value("error").toString().isEmpty())
        out << "Error: " << status.value("error").toString() << '\n'
            << status.value("errorAction").toString() << '\n';
    out.flush();
}

enum class MonitorRead { Ready, Retry, Ended, Error };

template<class ReadStatus>
int MonitorSession(const QString& action, const QString& code, const bool& stopping,
    QTextStream& out, QTextStream& error, ReadStatus readStatus)
{
    int result = 0;
    QString lastProgress;
    bool pairingShown = false;
    while (!interrupted && !stopping)
    {
        QVariantMap status;
        switch (readStatus(status))
        {
        case MonitorRead::Retry: Wait(1000); continue;
        case MonitorRead::Ended: return 0;
        case MonitorRead::Error: return 1;
        case MonitorRead::Ready: break;
        }
        const auto phase = status.value("phase").toString();
        const auto progress = phase + '/' + status.value("pairingStep").toString() + '/' +
            (status.value("connected").toBool() ? "connected" : "disconnected");
        if (!status.value("error").toString().isEmpty() || phase == "failed")
        {
            PrintStatus(status, error);
            result = 1;
            break;
        }
        if (progress != lastProgress) { PrintStatus(status, out); lastProgress = progress; }
        if (action == "pair" && phase == "pairing" && !pairingShown && !status.value("busy").toBool())
        {
            const QStringList symbols{"Spade", "Heart", "Diamond", "Club"};
            out << "Pair now: press SYNC on the GamePad and enter: ";
            for (const auto digit : code) out << symbols[digit.digitValue()] << "  ";
            out << '\n' << Qt::flush;
            pairingShown = true;
        }
        if (!status.value("running").toBool() && !status.value("busy").toBool()) break;
        Wait();
    }
    return result;
}

#endif
}

bool Requested(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--smoke-screenshot") { ++i; continue; }
        if (arg == "--background" || arg.starts_with("--smoke-")) continue;
        return true;
    }
    return false;
}

int Run(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName("Barista");
    app.setOrganizationName("Barista");
    app.setApplicationVersion(BARISTA_VERSION_STRING);
#ifdef Q_OS_WIN
    if (app.arguments().size() == 2 && app.arguments().at(1) == "--gui-session-lease")
        return GuiSessionLease();
#endif
    QCommandLineParser parser;
    parser.setApplicationDescription("Control Barista from the terminal. Run barista without options to open the GUI.\n"
        "Start and pair stay in the foreground; Ctrl+C or barista --stop ends the session.");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"list", "List saved GamePads and wireless adapters."});
    parser.addOption({"interfaces", "List local wireless adapters without contacting the service."});
    parser.addOption({"status", "Show the current session."});
#ifdef Q_OS_WIN
    parser.addOption({"share", "Share the selected disconnected USB adapter until --unshare."});
    parser.addOption({"unshare", "End sharing of the selected USB adapter."});
    parser.addOption({"check-guest", "Boot the offline guest health check."});
    parser.addOption({"initialize-guest", "Prepare this account's GamePad state and verify the installed Linux backend without a radio."});
    parser.addOption({"guest-image", "Boot a trusted Barista guest disk for offline --status.", "qcow2"});
    parser.addOption({"qemu", "QEMU executable to use with --guest-image.", "absolute-path"});
#endif
    parser.addOption({"pair", "Pair a GamePad, then keep its session running."});
    parser.addOption({"start", "Connect an already paired GamePad."});
    parser.addOption({"stop", "Stop this user's CLI session in the same desktop login."});
#ifdef Q_OS_WIN
    parser.addOption({"prepare", "Enable Windows Hypervisor Platform if needed (requests elevation, never reboots)."});
#else
    parser.addOption({"prepare", "Prepare required host facilities through Polkit."});
#endif
    parser.addOption({"diagnostics", "Print the service support report."});
    parser.addOption({{"i", "interface"}, "Wireless adapter (saved GUI adapter or sole adapter by default).", "name"});
    parser.addOption({{"m", "mode"}, "Session mode: real (screen + controller) or controller.", "mode", "real"});
    parser.addOption({"code", "Four pairing digits, each 0..3 (random by default).", "digits"});
    parser.addOption({"country", "Two-letter country code for your physical location.", "country"});
#ifdef BARISTA_LINUX_CONTROL
    parser.addOption({"amiibo", "With --start or --pair: once the GamePad connects, scan one amiibo on its NFC reader and save the 540-byte dump.", "file"});
#endif
    QTextStream out(stdout), error(stderr);
    auto fail = [&error](const QString& message, int code = 1) {
        error << "barista: " << message << '\n';
        error.flush();
        return code;
    };
    if (!parser.parse(app.arguments())) return fail(parser.errorText(), 2);
    if (parser.isSet("help") || parser.isSet("help-all")) { out << parser.helpText(); return 0; }
    if (parser.isSet("version")) { out << "Barista " << app.applicationVersion() << '\n'; return 0; }
    QString action;
    const QStringList actions{"list", "interfaces", "status", "pair", "start", "stop", "prepare", "diagnostics"
#ifdef Q_OS_WIN
        , "share", "unshare", "check-guest", "initialize-guest"
#endif
    };
    for (const auto& name : actions)
    {
        if (!parser.isSet(name)) continue;
        if (!action.isEmpty()) return fail("Choose exactly one action. See --help.", 2);
        action = name;
    }
    if (action.isEmpty() || !parser.positionalArguments().isEmpty())
        return fail("Choose one action such as --list, --pair, or --start. See --help.", 2);
    const bool session = action == "start" || action == "pair";
#ifdef BARISTA_LINUX_CONTROL
    if (parser.isSet("amiibo") && !session) return fail("--amiibo is only valid with --start or --pair.", 2);
#endif
    for (const auto* option : {"interface", "mode", "country", "code"})
        if (parser.isSet(option) && !((action == "share" || action == "unshare") && QString(option) == "interface") && (!session || (QString(option) == "code" && action != "pair")))
            return fail(QString("--%1 is only valid with %2.").arg(option,
                QString(option) == "code" ? "--pair" : "--start or --pair"), 2);
    const auto mode = api::ParseSessionMode(parser.value("mode").toStdString());
    if (!mode || (*mode != api::SessionMode::Real && *mode != api::SessionMode::Controller))
        return fail("Choose --mode real or controller. Desktop and game mirroring use the GUI's capture controls.", 2);
#ifdef Q_OS_WIN
    if (session && *mode != api::SessionMode::Real)
        return fail("The Windows backend supports --mode real for GamePad sessions.", 2);
#endif
    const auto country = parser.value("country").toUpper();
    if (!country.isEmpty() && !api::ValidRegulatoryCountry(country.toStdString()))
        return fail("--country must be a two-letter country code, such as US.", 2);
    QString code = parser.value("code");
    if (parser.isSet("code") && !api::ParsePairCode(code.toStdString()))
        return fail("--code must contain exactly four digits, each 0..3.", 2);
#ifdef Q_OS_WIN
    if (parser.isSet("qemu") && !parser.isSet("guest-image"))
        return fail("--qemu requires --guest-image.", 2);
    if (parser.isSet("guest-image") || action == "check-guest")
    {
        if (action != "status" && action != "check-guest") return fail("--guest-image is only valid with --status or --check-guest.", 2);
        QString result;
        if (!parser.isSet("guest-image"))
        {
            if (const auto installed = windows::InstalledGuestStatus(result); installed.has_value())
            {
                if (!*installed) return fail(result);
                out << result << '\n';
                return 0;
            }
        }
        QString disk = parser.value("guest-image");
        if (!parser.isSet("guest-image"))
        {
            const auto image = windows::FindGuestImage(windows::InstalledRuntime());
            if (!image.present()) return fail(image.unavailableMessage());
            disk = image.path;
        }
        if (!windows::ReadGuestStatus(disk, parser.value("qemu"), result))
            return fail(result);
        out << result << '\n';
        return 0;
    }
    if (action == "prepare")
    {
        QString result;
        if (!windows::PrepareHypervisor(result)) return fail(result);
        out << result << '\n';
        return 0;
    }
    if (action == "interfaces" || action == "list" || action == "diagnostics")
    {
        const auto inventory = windows::DiscoverRadios();
        if (action == "diagnostics") {
            out << windows::HostReport(inventory);
            QVariant timing;
            QString message;
            if (windows::CallHost("GetMediaTiming", {}, timing, message)) {
                if (!timing.toString().isEmpty()) out << timing.toString() << '\n';
            } else out << "Guest media timing unavailable: " << message << '\n';
        }
        else
        {
            out << "Wireless adapters:\n";
            for (auto it = inventory.radios.cbegin(); it != inventory.radios.cend(); ++it)
                out << "  " << it.key() << "  " << it.value().Label() << '\n';
            if (inventory.radios.isEmpty() && inventory.error.isEmpty()) out << "  None found.\n";
            if (action == "list") {
                QVariant value;
                QString message;
                if (!windows::CallHost("SavedGamePads", {}, value, message)) return fail(message);
                out << "Saved GamePads:\n";
                for (const auto& entry : value.toList()) {
                    const auto pad = entry.toMap();
                    out << "  " << pad.value("mac").toString() << "  " << pad.value("name").toString() << '\n';
                }
                if (value.toList().isEmpty()) out << "  None reported.\n";
            }
        }
        if (!inventory.error.isEmpty()) return fail(inventory.error);
        return 0;
    }
    QVariant value;
    QString message;
    auto hostCall = [&](const QString& method, const QVariantList& args = {}) {
        if (windows::CallHost(method, args, value, message)) return true;
        fail(message);
        return false;
    };
    if (action == "initialize-guest") {
        if (!hostCall("InitializeLinuxBackend")) return 1;
        out << value.toString() << '\n';
        return 0;
    }
    if (action == "status") {
        if (!hostCall("GetStatus")) return 1;
        out << QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact) << '\n';
        return 0;
    }
    if (action == "stop") return hostCall("StopSession") ? 0 : 1;
    const auto inventory = windows::DiscoverRadios();
    QString adapter = parser.value("interface");
    if (adapter.isEmpty() && session) {
        const auto saved = QSettings().value("interface").toString();
        if (inventory.radios.contains(saved)) adapter = saved;
        else if (inventory.radios.size() == 1) adapter = inventory.radios.firstKey();
    }
    adapter = QUuid(adapter).toString();
    if (!inventory.radios.contains(adapter)) return fail("Choose a USB adapter GUID from --interfaces with --interface.", 2);
    if (action == "share" || action == "unshare") {
        if (!windows::SetUsbSharing(adapter, action == "share", message)) return fail(message);
        out << message << '\n';
        return 0;
    }
    QVariantList args{adapter};
    if (action == "pair") {
        if (code.isEmpty())
            for (int i = 0; i < 4; ++i) code += QString::number(QRandomGenerator::global()->bounded(4u));
        args << code;
    }
    args << parser.value("mode") << country;
    interrupted = 0;
    std::signal(SIGINT, Interrupt);
    std::signal(SIGTERM, Interrupt);
    if (!hostCall(action == "pair" ? "PairWithCountry" : "StartSessionWithCountry", args)) return 1;
    const auto sessionId = value.toMap().value("windowsSessionId").toString();
    const QRegularExpression sessionIdFormat("^[0-9a-fA-F]{32}$");
    if (!sessionIdFormat.match(sessionId).hasMatch())
        return fail("The Windows service did not return a valid session identifier.");
    QString lastReadError;
    bool sessionEnded = false;
    const int result = MonitorSession(action, code, false, out, error, [&](QVariantMap& status) {
        if (!windows::CallHost("GetStatus", {}, value, message))
        {
            if (message != lastReadError)
                error << "Status read failed. Monitoring will retry. " << message << '\n' << Qt::flush;
            lastReadError = message;
            return MonitorRead::Retry;
        }
        status = value.toMap();
        const auto observedId = status.value("windowsSessionId").toString();
        if (observedId != sessionId)
        {
            const auto phase = status.value("phase").toString();
            const bool noSession = phase == "idle" && status.value("running").isValid() && !status.value("running").toBool();
            const bool otherOwner = phase == "busy" && status.value("busy").toBool();
            if (!sessionIdFormat.match(observedId).hasMatch() && !noSession && !otherOwner)
            {
                const QString incomplete = "Incomplete Windows session status. Monitoring will retry.";
                if (lastReadError != incomplete) error << incomplete << '\n' << Qt::flush;
                lastReadError = incomplete;
                return MonitorRead::Retry;
            }
            sessionEnded = true;
            out << "The original Windows GamePad session has ended.\n" << Qt::flush;
            return MonitorRead::Ended;
        }
        lastReadError.clear();
        return MonitorRead::Ready;
    });
    if (sessionEnded) return result;
    return hostCall("StopSession", {sessionId}) ? result : 1;
#else
    const auto interfaces = Interfaces();
    if (action == "interfaces" || action == "list")
    {
        out << "Wireless adapters:\n";
        for (const auto& name : interfaces) out << "  " << name << '\n';
        if (interfaces.isEmpty()) out << "  None found.\n";
        out.flush();
        if (action == "interfaces") return 0;
    }
    QString interface = parser.value("interface");
    if (session)
    {
        if (interface.isEmpty())
        {
            const auto saved = QSettings().value("interface").toString();
            if (interfaces.contains(saved)) interface = saved;
            else if (interfaces.size() == 1) interface = interfaces.front();
        }
        if (!api::ValidInterfaceName(interface.toStdString()))
            return fail("Choose an adapter with --interface NAME. Use --interfaces to list adapters.", 2);
        if (action == "pair" && code.isEmpty())
            for (int i = 0; i < 4; ++i) code += QString::number(QRandomGenerator::global()->bounded(4u));
    }
#ifndef BARISTA_LINUX_CONTROL
    return fail("GamePad session control requires the Linux Barista service.");
#else
    auto systemBus = QDBusConnection::systemBus();
    if (action == "stop")
    {
        const auto reply = Call(QDBusConnection::sessionBus(), "Stop", {}, true);
        if (reply.type() == QDBusMessage::ErrorMessage)
            return fail("Cannot stop a CLI session in this login: " + reply.errorMessage() +
                ". Use Ctrl+C in its terminal, or the owning GUI's Disconnect button for GUI sessions.");
        out << "Stop requested.\n";
        return 0;
    }
    auto checked = [&fail](const QDBusMessage& reply) {
        if (reply.type() != QDBusMessage::ErrorMessage) return true;
        fail(reply.errorName() + ": " + reply.errorMessage());
        return false;
    };
    if (action == "list")
    {
        const QDBusReply<QVariantList> reply = Call(systemBus, "SavedGamePads");
        if (!reply.isValid()) return fail(reply.error().message());
        out << "Saved GamePads:\n";
        for (const auto& item : reply.value())
        {
            const auto pad = qdbus_cast<QVariantMap>(item);
            out << "  " << pad.value("mac").toString() << "  " << pad.value("name").toString() << '\n';
        }
        if (reply.value().isEmpty()) out << "  None paired. Use --pair.\n";
        return 0;
    }
    if (action == "status" || action == "diagnostics")
    {
        const QDBusReply<QVariantMap> reply = Call(systemBus, action == "status" ? "GetStatus" : "GetDiagnostics");
        if (!reply.isValid()) return fail(reply.error().message());
        if (action == "status") PrintStatus(reply.value(), out);
        else out << reply.value().value("report").toString();
        return 0;
    }
    if (action == "prepare") return checked(Call(systemBus, "PrepareSystem")) ? 0 : 1;

    SessionControl control;
    auto sessionBus = QDBusConnection::sessionBus();
    if (!sessionBus.registerService(CliService))
        return fail("Another CLI session is running, or the desktop session bus is unavailable. Use --stop first.");
    if (!sessionBus.registerObject(CliPath, &control, QDBusConnection::ExportAllSlots))
        return fail("Cannot register CLI session controls.");
    interrupted = 0;
    std::signal(SIGINT, Interrupt);
    std::signal(SIGTERM, Interrupt);
    const QString subnetWarning = GamePadSubnetWarning(interface.toStdString());
    if (!subnetWarning.isEmpty())
        error << "Warning [NETWORK_SUBNET_CONFLICT] " << subnetWarning << '\n' << Qt::flush;
    out << "Taking over " << interface << " for the GamePad. Polkit may request authorization.\n"
        << "Keep this terminal open. Ctrl+C or barista --stop ends the session.\n" << Qt::flush;
    QVariantList arguments{interface};
    if (action == "pair") arguments << code;
    arguments << parser.value("mode") << country;
    if (!checked(Call(systemBus, action == "pair" ? "PairWithCountry" : "StartSessionWithCountry", arguments)))
        return 1;
    const QString amiiboPath = parser.value("amiibo");
    enum class AmiiboScan { Off, Waiting, Requested, Done } amiibo = amiiboPath.isEmpty() ? AmiiboScan::Off : AmiiboScan::Waiting;
    uint amiiboGeneration = 0;
    int result = MonitorSession(action, code, control.stopping, out, error, [&](QVariantMap& status) {
        const QDBusReply<QVariantMap> reply = Call(systemBus, "GetStatus");
        if (!reply.isValid()) { fail(reply.error().message()); return MonitorRead::Error; }
        status = reply.value();
        if (amiibo == AmiiboScan::Waiting && status.value("connected").toBool())
        {
            if (!status.value("nfcSupported").toBool()) {
                error << "This Barista service does not support NFC.\n" << Qt::flush;
                amiibo = AmiiboScan::Done;
                return MonitorRead::Ready;
            }
            amiiboGeneration = status.value("nfcGeneration").toUInt();
            const auto scan = Call(systemBus, "ScanNfc", {QVariant::fromValue(uint(30000))});
            if (scan.type() == QDBusMessage::ErrorMessage) {
                error << "NFC scan refused: " << scan.errorMessage() << '\n' << Qt::flush;
                amiibo = AmiiboScan::Done;
            } else {
                out << "Hold the amiibo over the NFC mark at the bottom left of the GamePad's screen...\n" << Qt::flush;
                amiibo = AmiiboScan::Requested;
            }
        }
        else if (amiibo == AmiiboScan::Requested && status.value("nfcGeneration").toUInt() != amiiboGeneration)
        {
            const auto state = status.value("nfcState").toString();
            if (state == "scanning") return MonitorRead::Ready;
            amiibo = AmiiboScan::Done;
            if (state != "found") {
                const auto message = status.value("nfcMessage").toString();
                error << "NFC scan ended: " << state << (message.isEmpty() ? QString() : " (" + message + ")") << '\n' << Qt::flush;
                return MonitorRead::Ready;
            }
            api::NfcTag tag;
            const auto uid = api::HexDecode(status.value("nfcUid").toString().toStdString());
            const auto pages = api::HexDecode(status.value("nfcPages").toString().toStdString());
            if (!uid || !pages) { error << "The service returned an unreadable tag.\n" << Qt::flush; return MonitorRead::Ready; }
            tag.uid = *uid; tag.pages = *pages;
            const auto dump = api::AmiiboDump(tag);
            QSaveFile file(amiiboPath);
            if (!file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(dump.data()), qint64(dump.size())) != qint64(dump.size()) ||
                !file.commit()) {
                error << "Cannot write " << amiiboPath << ": " << file.errorString() << '\n' << Qt::flush;
                return MonitorRead::Ready;
            }
            out << "Tag UID: " << status.value("nfcUid").toString().toUpper() << '\n';
            if (const auto id = api::AmiiboId(tag)) out << "amiibo ID: " << QString::fromStdString(api::HexEncode(*id)).toUpper() << '\n';
            else out << "This tag does not look like an amiibo.\n";
            out << "Saved " << pages->size() << " bytes of tag memory to " << amiiboPath << " (540-byte dump).\n" << Qt::flush;
        }
        return MonitorRead::Ready;
    });
    out << "Stopping session...\n" << Qt::flush;
    if (!checked(Call(systemBus, "StopSession"))) result = 1;
    // The service also tears down the worker if this D-Bus owner disappears.
    return result;
#endif
#endif
}
}

#ifdef BARISTA_LINUX_CONTROL
#include "cli.moc"
#endif
