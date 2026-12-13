#include "host_backend.h"
#include "api/nfc.h"
#include "guest_image.h"
#include "host_inventory.h"
#include "guest_status.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <cmath>

namespace barista::windows
{
namespace
{
QJsonObject Fail(const QString& message) { return {{"ok",false},{"error",message}}; }
QJsonObject Ok(QJsonValue value) { return {{"ok",true},{"result",value}}; }
bool NeedsPairing(const QString& profile)
{
    return !QFileInfo::exists(profile + "pairings.raw") || QFileInfo::exists(profile + "needs-pairing");
}
bool RecordPairingState(const QString& profile, bool needsPairing)
{
    const auto marker = profile + "needs-pairing";
    if (needsPairing)
    {
        QSaveFile file(marker);
        return file.open(QIODevice::WriteOnly) && file.commit();
    }
    return !QFileInfo::exists(marker) || QFile::remove(marker);
}
}
HostBackend::HostBackend(const std::atomic_bool& stopping, const QString& profilesDirectory)
    : m_guest(stopping), m_stopping(stopping), m_profilesDirectory(profilesDirectory.isEmpty()
          ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/users" : profilesDirectory)
{
}

QString HostBackend::profileFor(const QString& sid) const
{
    return m_profilesDirectory + '/' + sid + '/';
}

QJsonObject HostBackend::initializeGuest(const QString& sid)
{
    // dispatch has already checked ownership. Leave an active session alone.
    if (m_guest.running()) return Ok("This account already has an active Linux backend.");
    const QString profile = profileFor(sid);
    const QString disk = profile + "pairings.raw";
    if (!QFileInfo::exists(disk) && (!QDir().mkpath(profile) || !RecordPairingState(profile, true)))
        return Fail("Could not prepare the private GamePad profile.");
    QString error;
    if (!m_guest.start({}, disk, error)) return Fail(error);
    QJsonValue reply;
    const bool received = guestCall("GetStatus", reply, error);
    QString shutdownError;
    const bool cleanShutdown = m_guest.close(120000, &shutdownError);
    if (!received) return Fail(error);
    if (!cleanShutdown) return Fail("The Linux backend did not shut down cleanly. " + shutdownError);
    const auto status = reply.toObject();
    const auto needsPairing = status.value("needsPairing");
    if (status.value("phase").toString() != "idle" || !needsPairing.isBool() ||
        !status.value("engineInstalled").toBool() || !status.value("hostapdInstalled").toBool() ||
        status.value("serviceVersion").toString().isEmpty())
        return Fail("The Linux backend did not report a ready GamePad service.");
    if (!RecordPairingState(profile, needsPairing.toBool())) return Fail("Could not save the GamePad setup status.");
    return Ok(QStringLiteral("Linux service %1 is ready.").arg(status.value("serviceVersion").toString()));
}

void HostBackend::close()
{
    m_guest.close();
    m_owner.clear();
    m_adapter.clear();
    m_sessionId.clear();
}

bool HostBackend::guestCall(const QString& method, QJsonValue& value, QString& error)
{
    return m_guest.call({{"method",method}}, value, error) == GuestReply::Ok;
}

void HostBackend::cachePads()
{
    QJsonValue pads;
    QString error;
    if (m_owner.isEmpty() || !guestCall("SavedGamePads", pads, error) || !pads.isArray()) return;
    QJsonValue status;
    if (guestCall("GetStatus", status, error))
    {
        const auto needs = status.toObject().value("needsPairing");
        if (needs.isBool()) RecordPairingState(profileFor(m_owner), needs.toBool());
    }
    QSaveFile file(profileFor(m_owner) + "gamepads.json");
    if (!file.open(QIODevice::WriteOnly)) return;
    const auto data = QJsonDocument(pads.toArray()).toJson(QJsonDocument::Compact);
    if (file.write(data) == data.size()) file.commit();
}

QJsonObject HostBackend::dispatch(const QString& sid, quint32 pipeClientPid, const QString& method, const QJsonArray& args)
{
    static const QRegularExpression sidFormat("^S-1-[0-9]+(?:-[0-9]+)+$");
    if (!sidFormat.match(sid).hasMatch()) return Fail("Could not verify the Windows account.");
    const QDir runtime(QCoreApplication::applicationDirPath() + "/../runtime");
    const bool pair = method == "PairWithCountry" || method == "PairWithOptions";
    const bool start = method == "StartSessionWithCountry" || method == "StartSessionWithOptions";
    const bool scanNfc = method == "ScanNfc" && args.size() == 1 && args.first().isDouble();
    const bool writeNfc = method == "WriteNfc" && args.size() == 4 && args[0].isString() &&
        args[1].isDouble() && args[2].isString() && args[3].isString();
    if (!pair && !start && !args.isEmpty() && !scanNfc && !writeNfc &&
        !(method == "StopSession" && args.size() == 1 && args.first().isString()))
        return Fail("Unexpected Windows backend arguments.");
    if (!m_guest.running() && !m_owner.isEmpty())
    {
        const bool ownerPolling = method == "GetStatus" && m_owner == sid;
        close();
        if (ownerPolling) return Fail("The Linux guest process exited during the GamePad session.");
    }
    const bool mine = m_owner == sid;
    QJsonValue value;
    QString error;

    if (method == "GetStatus")
    {
        if (m_guest.running() && mine)
        {
            const auto outcome = m_guest.call({{"method",method}}, value, error);
            if (outcome != GuestReply::Ok)
            {
                if (!m_guest.running()) { close(); return Fail(error); }
                // A status read never shuts a live guest down. Keep its owner,
                // USB session and media connection available, including when control is lost.
                return Fail("Could not read the active Windows GamePad session status. " + error);
            }
            auto status = value.toObject();
            if (!status.value("running").isBool() || !status.value("phase").isString())
                return Fail("The active Windows GamePad session returned incomplete status.");
            m_guest.resolveMediaClient(status);
            status["available"] = true;
            status["interface"] = m_adapter;
            status["windowsSessionId"] = m_sessionId;
            return Ok(status);
        }
        const auto image = FindGuestImage(runtime);
        const bool installed = image.present() && QFileInfo(runtime.absoluteFilePath("qemu/qemu-system-x86_64.exe")).isFile();
        return Ok(QJsonObject{{"available",installed},{"apiVersion",3},{"platform","windows"},
            {"needsPairing", !m_guest.running() && NeedsPairing(profileFor(sid))},
            {"phase",m_guest.running() ? "busy" : "idle"},{"running",m_guest.running()},
            {"connected",false},{"ownedByCaller",false},{"busy",m_guest.running()},
            {"interface",""},{"error",installed ? QString() : image.present() ? QString("Repair the Barista QEMU runtime.") : image.unavailableMessage()}});
    }
    if (method == "SavedGamePads")
    {
        if (mine && m_guest.running())
        {
            if (!guestCall(method, value, error)) return Fail(error);
            return Ok(value);
        }
        QFile file(profileFor(sid) + "gamepads.json");
        if (!file.open(QIODevice::ReadOnly)) return Ok(QJsonArray{});
        return Ok(QJsonDocument::fromJson(file.read(65536)).array());
    }
    if (m_guest.running() && !mine) return Fail("Another Windows account is using the GamePad backend.");
    if (method == "InitializeLinuxBackend") return initializeGuest(sid);
    if (method == "GetMediaTiming")
    {
        if (!m_guest.running()) return Ok(QString{});
        return guestCall(method, value, error) ? Ok(value) : Fail(error);
    }
    // SDK 0.2 clients use the old discovery name with the same ownership checks.
    if (method == "GetMediaSession" || method == "GetAppHook")
        return mine && m_guest.running() ? Ok(m_guest.mediaSession(pipeClientPid)) : Fail("Start a Barista session to connect an app.");
    if (method == "CheckLinuxBackend")
    {
        if (m_guest.running())
        {
            if (!guestCall("GetStatus",value,error)) return Fail(error);
            return Ok(QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)));
        }
        QString result;
        const auto image = FindGuestImage(runtime);
        if (!image.present()) return Fail("Guest disk unavailable. " + image.unavailableMessage());
        if (!ReadGuestStatus(image.path,
                runtime.absoluteFilePath("qemu/qemu-system-x86_64.exe"), result, &m_stopping)) return Fail(result);
        return Ok(result);
    }
    if (method == "ScanNfc" || method == "CancelNfc" || method == "WriteNfc")
    {
        // The guest's control connection owns the Linux session, so only the
        // Windows account that started it can reach the GamePad NFC reader.
        if (!mine || !m_guest.running()) return Fail("No owned GamePad session");
        QJsonObject request{{"method",method}};
        if (method == "ScanNfc")
        {
            if (!scanNfc) return Fail("Invalid NFC scan timeout.");
            const double timeout = args.first().toDouble();
            if (timeout < 1000 || timeout > 60000 || timeout != std::floor(timeout))
                return Fail("Scan timeout must be 1000-60000 ms");
            request["timeoutMs"] = static_cast<int>(timeout);
        }
        else if (method == "WriteNfc")
        {
            if (!writeNfc || args[0].toString() != m_sessionId)
                return Fail("The requested GamePad session has ended or changed.");
            const qint64 generation = args[1].toInteger(-1);
            if (generation < 0 || generation > UINT32_MAX ||
                !barista::api::IsNtag215Hex(args[2].toString().toStdString()) ||
                !barista::api::IsNtag215Hex(args[3].toString().toStdString()))
                return Fail("Expected a scan generation and two 540-byte hexadecimal NTAG215 images.");
            request["expectedGeneration"] = generation;
            request["expectedPages"] = args[2];
            request["desiredPages"] = args[3];
        }
        if (m_guest.call(request, value, error) != GuestReply::Ok) return Fail(error);
        return Ok(true);
    }
    if (method == "StopSession")
    {
        if (!m_guest.running()) return Ok(true);
        if (!args.isEmpty() && args.first().toString() != m_sessionId)
            return Fail("The requested GamePad session has already ended.");
        const bool ok = guestCall("Stop", value, error);
        if (ok) cachePads();
        close();
        return ok ? Ok(true) : Fail(error);
    }
    if (!pair && !start) return Fail("Unknown Windows backend method.");
    if (m_guest.running()) return Fail("Stop the current GamePad session before starting another.");
    const bool withOptions = method.endsWith("WithOptions");
    const int countryIndex = pair ? 3 : 2;
    if (args.size() != countryIndex + (withOptions ? 2 : 1) || !args.at(countryIndex).isString() ||
        (withOptions && !args.last().isBool()))
        return Fail("Invalid session arguments.");
    const QUuid id(args.at(0).toString());
    const auto mode = args.at(countryIndex - 1).toString();
    const auto country = args.at(countryIndex).toString();
    if (id.isNull() || (mode != "real" && mode != "auto") ||
        !QRegularExpression("^(?:[A-Z]{2})?$").match(country).hasMatch() ||
        (pair && !QRegularExpression("^[0-3]{4}$").match(args.at(1).toString()).hasMatch()))
        return Fail("Invalid wireless adapter, mode, country, or pairing code.");
    const QString pairFirst = QStringLiteral("Open GamePads and choose Add GamePad to pair this installation first.");
    const auto profile = profileFor(sid);
    if (start && NeedsPairing(profile)) return Fail(pairFirst);
    auto radio = ResolveUsbRadio(id.toString(), error);
    if (!radio) return Fail(error);
    if (radio->bindingGuid.isEmpty()) return Fail("Share this USB adapter in Settings > Support before starting.");
    if (radio->attached || !radio->disconnected) return Fail("The selected USB adapter must be disconnected and available.");
    if (!QRegularExpression("^[1-9][0-9]*-[0-9]+(?:\\.[0-9]+)*$").match(radio->busId).hasMatch())
        return Fail("Invalid USB bus ID from usbipd.");
    if (!m_guest.start(radio->busId, profile + "pairings.raw", error)) return Fail(error);
    m_owner = sid;
    m_adapter = id.toString();
    if (start)
    {
        QJsonValue status;
        if (!guestCall("GetStatus", status, error)) { close(); return Fail(error); }
        if (status.toObject().value("needsPairing").toBool())
        {
            RecordPairingState(profile, true);
            close();
            return Fail(pairFirst);
        }
    }
    // Once a pair operation begins, the guest can enroll a pad even if the
    // frontend disconnects before the next clean shutdown.
    if (pair) RecordPairingState(profile, false);
    QJsonObject request{{"method",pair ? "Pair" : "Start"},{"country",country},{"usbId",radio->usbId}};
    if (pair) request["code"] = args.at(1);
    if (withOptions) request["periodicKeyframes"] = args.last();
    if (m_guest.call(request, value, error) != GuestReply::Ok) { close(); return Fail(error); }
    m_sessionId = QUuid::createUuid().toString(QUuid::Id128);
    return Ok(QJsonObject{{"windowsSessionId", m_sessionId}});
}
}
