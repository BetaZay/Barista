#include "control_client.h"
#include "../service_integration.h"
#include "../session_call.h"
#include "api/diagnostics.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QSysInfo>
#include <QTimer>
#include <QVariantMap>
#ifdef Q_OS_WIN
#include "../windows/host_inventory.h"
#include "../windows/host_service.h"
#include <QFutureWatcher>
#include <QPromise>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThreadPool>
#include <memory>
#endif
#ifdef BARISTA_LINUX_CONTROL
#include <QDBusConnection>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#endif

namespace
{
#ifdef Q_OS_WIN
struct HostReply { bool ok; QVariant result; QString error; };

template<class Callback>
void HostCall(QObject* owner, const QString& method, const QVariantList& args, Callback completed)
{
    auto promise = std::make_shared<QPromise<HostReply>>();
    auto* watcher = new QFutureWatcher<HostReply>(owner);
    QObject::connect(watcher, &QFutureWatcher<HostReply>::finished, owner, [watcher, completed] {
        completed(watcher->result());
        watcher->deleteLater();
    });
    promise->start();
    watcher->setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise, method, args] {
        HostReply reply{};
        reply.ok = barista::windows::CallHost(method, args, reply.result, reply.error);
        promise->addResult(std::move(reply));
        promise->finish();
    });
}
#endif
#ifdef BARISTA_LINUX_CONTROL
constexpr auto SupportLogDirectory = "/var/log/barista/support";

QStringList LocalSupportLogFiles()
{
    return QDir(SupportLogDirectory).entryList({"*.log"}, QDir::Files, QDir::Time);
}

QString UnavailableSupportReport()
{
    const auto advice = barista::api::AdviceForDiagnostic("SERVICE_UNAVAILABLE");
    return QString("Barista support report\nschema_version=1\ngenerated_utc=%1\nbarista_version=%2\nplatform=%3\nkernel=%4 %5\ndiagnostic_code=SERVICE_UNAVAILABLE\ndiagnosis=%6\nsuggested_action=%7\n\nPrivacy\nThis report excludes network addresses, pairing codes, credentials, usernames, and raw service logs.\n")
        .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), QCoreApplication::applicationVersion(),
            QSysInfo::prettyProductName(), QSysInfo::kernelType(), QSysInfo::kernelVersion(),
            QString::fromUtf8(advice.summary.data(),static_cast<qsizetype>(advice.summary.size())),
            QString::fromUtf8(advice.action.data(),static_cast<qsizetype>(advice.action.size()))) +
        "\nservice_integration=" + barista::ServiceIntegrationName() +
        "\nservice_recovery_command=" + barista::ServiceRecoveryCommand() + "\n";
}
#endif

barista::api::SessionStatus UnavailableStatus(const QString& message)
{
    barista::api::SessionStatus status;
    status.error = barista::api::Error{
        .code = barista::api::ErrorCode::Unavailable,
        .message = message.toStdString(),
#ifdef Q_OS_WIN
        .diagnosticCode = "WINDOWS_RADIO_SESSION_UNAVAILABLE",
        .action = "Check the Barista Windows service and retry in Settings → Support.",
#else
        .diagnosticCode = "SERVICE_UNAVAILABLE",
        .action = barista::ServiceRecoveryCommand().isEmpty() ? "Real GamePad connections require Linux."
            : ("Check system D-Bus and the installation. Start the installed service with: " +
                barista::ServiceRecoveryCommand()).toStdString(),
#endif
    };
    return status;
}

barista::api::SessionStatus DecodeStatus(const QVariantMap& value)
{
    barista::api::SessionStatus status;
    status.apiVersion = value.value("apiVersion", barista::api::ApiVersion).toUInt();
    status.serviceVersion = value.value("serviceVersion").toString().toStdString();
    status.available = value.value("available").toBool();
    status.activating = value.value("activating").toBool();
    status.platform = value.value("platform").toString().toStdString();
    status.phase = barista::api::ParseSessionPhase(value.value("phase").toString().toStdString())
        .value_or(barista::api::SessionPhase::Failed);
    status.mode = barista::api::ParseSessionMode(value.value("mode").toString().toStdString());
    status.pairingStep = barista::api::ParsePairingStep(value.value("pairingStep").toString().toStdString())
        .value_or(barista::api::PairingStep::None);
    status.running = value.value("running").toBool();
    status.gamePadConnected = value.value("connected").toBool();
    if (value.value("batteryAvailable").toBool())
        status.batteryPercent = static_cast<uint8_t>(value.value("battery").toUInt());
    status.interfaceName = value.value("interface").toString().toStdString();
    status.ownedByCaller = value.value("ownedByCaller").toBool();
    status.busy = value.value("busy").toBool();
    status.needsPairing = value.value("needsPairing").toBool();
    status.mediaEndpoint = value.value("mediaEndpoint").toString().toStdString();
    status.application.connected = value.value("appConnected").toBool();
    status.application.name = value.value("appName").toString().toStdString();
    status.application.pid = value.value("appPid").toUInt();
    status.application.lastSeen = value.value("appLastSeen").toULongLong();
    status.application.connectedAt = value.value("appConnectedAt").toULongLong();
    status.application.idleLogo = value.value("appIdleLogo").toString().toStdString();
    status.capabilities.controller = value.value("controllerSupported").toBool();
    status.capabilities.pairing = value.value("pairingSupported").toBool();
    status.capabilities.systemPreparation = value.value("setupSupported").toBool();
    status.capabilities.mediaStreaming = true;
    status.capabilities.controllerSetup = value.value("controllerSetupAvailable").toBool();
    status.health.networkManagerRunning = value.value("networkManagerRunning").toBool();
    status.health.authorizationRunning = value.value("polkitRunning").toBool();
    status.health.engineInstalled = value.value("engineInstalled").toBool();
    status.health.hostapdInstalled = value.value("hostapdInstalled").toBool();
    status.health.authorizationInstalled = value.value("authorizationInstalled").toBool();
    status.health.legacySessionPresent = value.value("legacySessionPresent").toBool();
    for (const auto& tool : value.value("missingTools").toStringList())
        status.health.missingTools.push_back(tool.toStdString());
    status.capabilities.nfc = value.value("nfcSupported").toBool();
    status.nfc.state = barista::api::ParseNfcScanState(value.value("nfcState").toString().toStdString());
    status.nfc.generation = value.value("nfcGeneration").toUInt();
    status.nfc.result = static_cast<uint8_t>(value.value("nfcResult").toUInt());
    status.nfc.message = value.value("nfcMessage").toString().toStdString();
    if (status.nfc.state == barista::api::NfcScanState::Found ||
        status.nfc.state == barista::api::NfcScanState::Written)
    {
        const auto uid = barista::api::HexDecode(value.value("nfcUid").toString().toStdString());
        const auto version = barista::api::HexDecode(value.value("nfcVersion").toString().toStdString());
        const auto signature = barista::api::HexDecode(value.value("nfcSignature").toString().toStdString());
        const auto pages = barista::api::HexDecode(value.value("nfcPages").toString().toStdString());
        if (uid && !uid->empty() && version && version->size() == 8 && signature && signature->size() == 32 && pages)
        {
            barista::api::NfcTag tag;
            tag.uid = *uid;
            std::copy(version->begin(), version->end(), tag.version.begin());
            std::copy(signature->begin(), signature->end(), tag.signature.begin());
            tag.pages = *pages;
            status.nfc.tag = std::move(tag);
        }
    }
    const auto error = value.value("error").toString();
    if (!error.isEmpty())
        status.error = barista::api::Error{.code = barista::api::ErrorCode::Failed, .message = error.toStdString(),
            .diagnosticCode = value.value("errorCode").toString().toStdString(),
            .action = value.value("errorAction").toString().toStdString()};
    return status;
}
}

ControlClient::~ControlClient()
{
#ifdef Q_OS_WIN
    if (m_radioLease) {
        // QProcess normally terminates its child on destruction. The helper
        // must survive until the guest is stopped and its USB share released.
        m_radioLease->disconnect(this);
        m_radioLease->setParent(nullptr);
        m_radioLease->closeWriteChannel();
        connect(m_radioLease,&QProcess::finished,m_radioLease,&QObject::deleteLater);
    }
#endif
}

void ControlClient::Refresh() { if (!m_pollPending && QDateTime::currentMSecsSinceEpoch() >= m_nextRetry) Call("GetStatus"); }
void ControlClient::Retry() { m_nextRetry = 0; Refresh(); }
void ControlClient::Prepare() { Call("PrepareSystem"); }
void ControlClient::Start(const barista::api::StartSessionRequest& request)
{
    const auto call = barista::MakeSessionCall(QString::fromStdString(request.interfaceName),
        QString::fromLatin1(barista::api::SessionModeName(request.mode)),
        QString::fromStdString(request.regulatoryCountry), request.periodicKeyframes);
    Call(call.method, call.arguments);
}
void ControlClient::Pair(const barista::api::PairRequest& request)
{
    const auto call = barista::MakeSessionCall(QString::fromStdString(request.interfaceName),
        QString::fromLatin1(barista::api::SessionModeName(request.mode)),
        QString::fromStdString(request.regulatoryCountry), request.periodicKeyframes,
        QString::fromStdString(barista::api::PairCodeName(request.code)));
    Call(call.method, call.arguments);
}
void ControlClient::RenameGamePad(const barista::api::RenameGamePadRequest& request)
{
    Call("RenameGamePad", {QString::fromStdString(request.mac), QString::fromStdString(request.name)});
}
void ControlClient::RemoveGamePad(const barista::api::RemoveGamePadRequest& request)
{
    Call("RemoveGamePad", {QString::fromStdString(request.mac)});
}
void ControlClient::ScanNfc(uint timeoutMs) { Call("ScanNfc", {timeoutMs}); }
void ControlClient::CancelNfc() { Call("CancelNfc"); }
void ControlClient::RefreshGamePads()
{
#ifdef BARISTA_LINUX_CONTROL
    auto message = QDBusMessage::createMethodCall(
        "org.barista.Service1", "/org/barista/Service1", "org.barista.Service1", "SavedGamePads");
    message.setAutoStartService(true);
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(message, 25000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](auto* completed) {
        std::vector<barista::api::GamePad> gamePads;
        const QDBusPendingReply<QVariantList> reply = *completed;
        if (!reply.isError())
        {
            for (const auto& value : reply.value())
            {
                QVariantMap record = value.toMap();
                if (record.isEmpty() && value.canConvert<QDBusArgument>())
                {
                    auto argument = qvariant_cast<QDBusArgument>(value);
                    argument >> record;
                }
                const auto mac = record.value("mac").toString();
                if (!mac.isEmpty())
                    gamePads.push_back({mac.toStdString(), record.value("name").toString().toStdString()});
            }
            emit GamePads(gamePads);
        }
        completed->deleteLater();
    });
#elif defined(Q_OS_WIN)
    if (m_gamePadsPending || m_operationPending) return;
    m_gamePadsPending = true;
    HostCall(this, "SavedGamePads", {}, [this](const HostReply& reply) {
        m_gamePadsPending = false;
        if (!reply.ok) return;
        std::vector<barista::api::GamePad> pads;
        for (const auto& item : reply.result.toList())
        {
            const auto record = item.toMap();
            if (!record.value("mac").toString().isEmpty())
                pads.push_back({record.value("mac").toString().toStdString(), record.value("name").toString().toStdString()});
        }
        emit GamePads(pads);
    });
#else
    emit GamePads({});
#endif
}
void ControlClient::RefreshDiagnostics()
{
#ifdef BARISTA_LINUX_CONTROL
    auto message = QDBusMessage::createMethodCall(
        "org.barista.Service1", "/org/barista/Service1", "org.barista.Service1", "GetDiagnostics");
    message.setAutoStartService(true);
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(message, 25000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](auto* completed) {
        const QDBusPendingReply<QVariantMap> reply = *completed;
        if (!reply.isError())
            emit Diagnostics(reply.value().value("report").toString(),
                reply.value().value("logDirectory").toString(), reply.value().value("logFiles").toStringList(),
                reply.value().value("sessionId").toString());
        else
        {
            const QString directory = QDir(SupportLogDirectory).exists() ? QString::fromLatin1(SupportLogDirectory) : QString();
            emit Diagnostics(UnavailableSupportReport(), directory, LocalSupportLogFiles(), {});
        }
        completed->deleteLater();
    });
#else
#ifdef Q_OS_WIN
    const QString host = barista::windows::HostReport(barista::windows::DiscoverRadios());
    HostCall(this, "GetMediaTiming", {}, [this, host](const HostReply& reply) {
        const auto timing = reply.ok ? reply.result.toString() : "Guest media timing unavailable: " + reply.error;
        emit Diagnostics(host + timing, {}, {}, {});
    });
#else
    emit Diagnostics({}, {}, {}, {});
#endif
#endif
}
void ControlClient::Stop()
{
    if (m_operationPending) { m_stopAfterOperation = true; return; }
    Call("StopSession");
}
#ifdef Q_OS_WIN
void ControlClient::CheckUpdateIdle(quint64 request)
{
    HostCall(this, "GetStatus", {}, [this, request](const HostReply& reply) {
        const auto status = reply.result.toMap();
        QString reason;
        if (!reply.ok || status.value("running").typeId() != QMetaType::Bool ||
            status.value("busy").typeId() != QMetaType::Bool)
            reason = "Barista could not confirm the service is idle. Check Settings → Support and try again.";
        else if (m_radioLease || m_operationPending || status.value("running").toBool() ||
                 status.value("busy").toBool() || !status.value("windowsSessionId").toString().isEmpty() ||
                 status.value("phase").toString() != "idle")
            reason = "End the active Barista session before installing the update.";
        emit UpdateIdleChecked(request, reason);
    });
}
#endif
void ControlClient::Call(const QString& method, const QVariantList& arguments)
{
#if defined(BARISTA_LINUX_CONTROL) || defined(Q_OS_WIN)
    const bool poll = method == "GetStatus";
#ifdef Q_OS_WIN
    if (poll && m_operationPending) return;
#endif
    if (!poll && m_operationPending) return;
    if (poll) m_pollPending = true;
    else { m_operationPending = true; emit Pending(true); }
    auto finish = [this,poll,method](bool success, const QVariantMap& status, const QString& error) {
        if (poll) {
            m_pollPending = false;
            if (!success) {
                m_nextRetry = QDateTime::currentMSecsSinceEpoch() + 5000;
                emit Status(UnavailableStatus(error));
            } else {
                m_nextRetry = 0;
                auto value = status;
#ifdef BARISTA_LINUX_CONTROL
                value.insert("available", true);
#endif
                emit Status(DecodeStatus(value));
            }
            return;
        }
        m_operationPending = false; emit Pending(false);
        const bool nfc = method == "ScanNfc" || method == "CancelNfc";
        if (!success) { if (nfc) emit NfcError(error); else emit Error(error); }
        if (method == "StopSession") emit Stopped(success);
        if (success && (method == "RenameGamePad" || method == "RemoveGamePad"))
            RefreshGamePads();
        if (m_stopAfterOperation) {
            m_stopAfterOperation = false;
#ifdef Q_OS_WIN
            if (!success && barista::IsSessionStart(method))
                emit Stopped(true);
            else
#endif
            QTimer::singleShot(0, this, &ControlClient::Stop);
        }
        Refresh();
    };
#ifdef Q_OS_WIN
    if (method == "StopSession" && m_radioLease) {
        m_radioLease->closeWriteChannel();
        return;
    }
    if (barista::IsSessionStart(method)) {
        if (m_radioLease) { finish(false, {}, "Stop the current USB session first."); return; }
        auto* lease = new QProcess(this);
        m_radioLease = lease;
        connect(lease, &QProcess::started, this, [lease, method, arguments] {
            const auto request = QJsonDocument::fromVariant(QVariantMap{{"method", method}, {"arguments", arguments}});
            lease->write(request.toJson(QJsonDocument::Compact) + '\n');
        });
        connect(lease, &QProcess::readyReadStandardOutput, this, [this,lease,finish] {
            while (lease->canReadLine()) {
                const auto line = lease->readLine().trimmed();
                if (line == "STAGE USB") emit RadioSetupProgress("Preparing the USB Wi-Fi adapter…");
                else if (line == "STAGE GUEST") emit RadioSetupProgress("Starting the Linux guest and GamePad network…");
                else if (line.startsWith("READY ") && line.size() == 38 && !lease->property("ready").toBool()) {
                    lease->setProperty("ready", true);
                    lease->setProperty("sessionId", QString::fromLatin1(line.mid(6)));
                    finish(true, {}, {});
                }
            }
        });
        connect(lease, &QProcess::errorOccurred, this, [this,lease,finish](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            m_radioLease = nullptr;
            finish(false, {}, lease->errorString());
            lease->deleteLater();
        });
        connect(lease, &QProcess::finished, this, [this,lease,finish](int code, QProcess::ExitStatus exit) {
            m_radioLease = nullptr;
            const bool success = code == 0 && exit == QProcess::NormalExit;
            auto error = QString::fromUtf8(lease->readAllStandardError()).trimmed();
            if (!success && error.isEmpty()) error = "The USB session helper exited unexpectedly.";
            if (!lease->property("ready").toBool()) {
                finish(false, {}, error);
            } else {
                m_operationPending = false;
                emit Pending(false);
                if (!success) emit Error(error);
                emit Stopped(success);
                Refresh();
            }
            lease->deleteLater();
        });
        lease->start(QCoreApplication::applicationDirPath() + "/barista-cli.exe", {"--gui-session-lease"});
        return;
    }
    const auto session = poll && m_radioLease ? m_radioLease->property("sessionId").toString() : QString{};
    HostCall(this, method, arguments, [this, finish, session](const HostReply& reply) {
        finish(reply.ok, reply.result.toMap(), reply.error);
        // A failed read gives no evidence that the session ended. Keep the USB
        // lease while the normal status timer retries the service.
        if (reply.ok && !m_operationPending && m_radioLease && !session.isEmpty() &&
            session == m_radioLease->property("sessionId").toString()) {
            const auto status = reply.result.toMap();
            if (status.value("windowsSessionId").toString() != session ||
                status.value("phase").toString() == "failed")
                Stop();
        }
    });
#else
    auto message = QDBusMessage::createMethodCall("org.barista.Service1","/org/barista/Service1","org.barista.Service1",method);
    message.setArguments(arguments);
    // The installed activation file starts the idle system service on demand.
    // Only hardware/setup mutations prompt for polkit authorization.
    message.setAutoStartService(true);
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(message,poll ? 25000 : 150000),this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[poll,finish](auto* completed) {
        if (poll) {
            QDBusPendingReply<QVariantMap> reply = *completed;
            finish(!reply.isError(),reply.isError() ? QVariantMap{} : reply.value(),
                "Automatic service startup failed. Check the Barista installation and system D-Bus. " + reply.error().message());
        } else {
            QDBusPendingReply<> reply = *completed;
            finish(!reply.isError(),{},reply.error().message());
        }
        completed->deleteLater();
    });
#endif
#else
    Q_UNUSED(method); Q_UNUSED(arguments);
    emit Status(UnavailableStatus("No radio/service backend is implemented on this platform yet."));
#endif
}

void ControlClient::SubmitDesktopText(const QString& text)
{
    Call("SubmitDesktopText", {text});
}

void ControlClient::SubmitDesktopInput(const QByteArray& report)
{
#ifdef BARISTA_LINUX_CONTROL
    if (m_desktopInputPending) return;
    auto message = QDBusMessage::createMethodCall("org.barista.Service1", "/org/barista/Service1",
                                                 "org.barista.Service1", "SubmitDesktopInput");
    message.setArguments({report}); message.setAutoStartService(false);
    m_desktopInputPending = true;
    auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(message, 1000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](auto* finished) {
        m_desktopInputPending = false; finished->deleteLater();
    });
#else
    Q_UNUSED(report);
#endif
}
