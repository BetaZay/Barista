#include "host_backend.h"
#include "host_inventory.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>

namespace
{
enum class Query { Good, Error, Timeout, Broken, Incomplete };
Query next = Query::Good;
int shutdowns = 0;
bool offline = false;
bool needsPairing = true;
bool cleanShutdown = true;
QString lastState;
int radioRequests = 0;
QJsonObject lastSessionRequest;
QJsonObject lastWrite;
}

namespace barista::windows
{
// Exercise the production dispatcher without asking the installed service for a
// real adapter. A private child gives GuestSession its normal process lifetime.
std::optional<UsbRadio> ResolveUsbRadio(const QString&, QString&)
{
    ++radioRequests;
    return UsbRadio{"1-1","0000:0000","fake-binding",false,true};
}
GuestSession::~GuestSession() { close(); }
bool GuestSession::start(const QString& busId, const QString& stateFile, QString&)
{
    offline = busId.isEmpty();
    lastState = stateFile;
    if (offline && !QFile::exists(stateFile))
    {
        QFile disk(stateFile);
        if (!disk.open(QIODevice::WriteOnly | QIODevice::NewOnly) || disk.write("profile") != 7) return false;
    }
    m_process.start(QCoreApplication::applicationFilePath(), {"--fake-guest"});
    return m_process.waitForStarted(2000);
}
bool GuestSession::close(int, QString*)
{
    if (running())
    {
        ++shutdowns;
        m_process.closeWriteChannel();
        m_process.waitForFinished(2000);
    }
    return cleanShutdown;
}
QJsonObject GuestSession::mediaSession(quint32) { return {}; }
GuestReply GuestSession::call(QJsonObject request, QJsonValue& result, QString& error)
{
    const QString method = request["method"].toString();
    if (method == "Pair" || method == "Start") lastSessionRequest = request;
    if (method == "WriteNfc") lastWrite = request;
    if (method == "GetStatus")
    {
        if (next == Query::Error) { error = "Synthetic guest rejection"; return GuestReply::Rejected; }
        if (next == Query::Timeout) { error = "Synthetic timeout"; return GuestReply::Timeout; }
        if (next == Query::Broken) { error = "Synthetic transport loss"; return GuestReply::Disconnected; }
        if (next == Query::Incomplete) { result = QJsonObject{}; return GuestReply::Ok; }
        result = QJsonObject{{"phase",offline ? "idle" : "runtime"},{"running",!offline},
            {"engineInstalled",true},{"hostapdInstalled",true},{"serviceVersion","0.1.0"},{"needsPairing",needsPairing}};
    }
    return GuestReply::Ok;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 2) { std::string s; std::getline(std::cin,s); return 0; }
    using namespace barista::windows;
    std::atomic_bool stopping = false;
    QTemporaryDir profiles;
    if (!profiles.isValid()) return 1;
    HostBackend backend(stopping, profiles.path());
    const QString owner = "S-1-5-21-111", other = "S-1-5-21-222";
    const auto initialize = [&](const QString& sid) { return backend.dispatch(sid, 0, "InitializeLinuxBackend", {})["ok"].toBool(); };
    next = Query::Incomplete;
    if (initialize(owner) || shutdowns != 1 || !offline) return 1;
    const auto profile = profiles.path() + '/' + owner + '/';
    if (lastState != profile + "pairings.raw" || !QFile::exists(profile + "needs-pairing")) return 1;
    next = Query::Good;
    if (!initialize(owner) || shutdowns != 2 || radioRequests) return 1;
    needsPairing = false;
    cleanShutdown = false;
    if (initialize(owner) || !QFile::exists(profile + "needs-pairing")) return 1;
    cleanShutdown = true;
    if (!initialize(owner) || QFile::exists(profile + "needs-pairing") || radioRequests) return 1;
    QFile saved(lastState);
    if (!saved.open(QIODevice::ReadOnly) || saved.readAll() != "profile") return 1;
    saved.close();
    const QString adapter = "{05050505-0505-0505-0505-050505050505}";
    const auto accepted = [&](const QString& method, const QJsonArray& args) {
        return backend.dispatch(owner, 0, method, args)["ok"].toBool();
    };
    // Invalid options must fail before USB resolution or guest startup.
    for (const QJsonValue invalid : QJsonArray{0, 1, "true", "false", QJsonValue{}, QJsonArray{}, QJsonObject{}})
    {
        if (accepted("StartSessionWithOptions", {adapter, "real", "US", invalid}) ||
            accepted("PairWithOptions", {adapter, "0123", "auto", "US", invalid})) return 1;
    }
    if (accepted("StartSessionWithOptions", {adapter, "real", "US"}) ||
        accepted("PairWithOptions", {adapter, "0123", "real", "US"}) ||
        accepted("StartSessionWithOptions", {adapter, "real", false, true}) ||
        accepted("PairWithOptions", {adapter, "0123", "real", "US", true, false}) ||
        accepted("StartSessionWithCountry", {adapter, "real", "US", true}) ||
        accepted("PairWithCountry", {adapter, "0123", "real", "US", true}) ||
        radioRequests || !lastSessionRequest.isEmpty()) return 1;
    shutdowns = 0;
    const auto start = backend.dispatch(owner, 0, "PairWithCountry", {adapter, "0123", "real", "US"});
    const QString session = start["result"].toObject()["windowsSessionId"].toString();
    if (!start["ok"].toBool() || session.size() != 32) return 1;
    const QJsonObject pairRequest{{"method", "Pair"}, {"country", "US"}, {"usbId", "0000:0000"}, {"code", "0123"}};
    if (lastSessionRequest != pairRequest) return 1;
    if (!initialize(owner) || initialize(other) || radioRequests != 1 || shutdowns) return 1;
    for (auto issue : {Query::Error, Query::Timeout, Query::Broken, Query::Incomplete})
    {
        next = issue;
        if (backend.dispatch(owner,0,"GetStatus",{})["ok"].toBool() || shutdowns) return 1;
        const auto busy = backend.dispatch(other,0,"GetStatus",{})["result"].toObject();
        if (!busy["busy"].toBool() || busy.contains("windowsSessionId")) return 1;
    }
    next = Query::Good;
    const auto status = backend.dispatch(owner,0,"GetStatus",{})["result"].toObject();
    if (!status["running"].toBool() || status["windowsSessionId"].toString() != session) return 1;
    for (const auto* method : {"GetMediaSession", "GetAppHook"})
    {
        if (!backend.dispatch(owner, 0, method, {})["ok"].toBool() ||
            backend.dispatch(other, 0, method, {})["ok"].toBool()) return 1;
    }
    const QString before(1080, 'a'), after(1080, 'b');
    const auto write = [&](const QString& sid, const QString& id, QJsonValue generation, const QString& pages) {
        return backend.dispatch(sid, 0, "WriteNfc", {id, generation, before, pages})["ok"].toBool();
    };
    if (write(other, session, 5, after) || write(owner, "old-session", 5, after) ||
        write(owner, session, 1.5, after) || write(owner, session, -1, after) ||
        write(owner, session, 5, after + "aa") || write(owner, session, 5, QString(1080, 'q')) ||
        !lastWrite.isEmpty()) return 1;
    if (!write(owner, session, 5, after) || lastWrite["expectedGeneration"].toInt() != 5 ||
        lastWrite["expectedPages"].toString() != before || lastWrite["desiredPages"].toString() != after) return 1;
    if (backend.dispatch(other,0,"StopSession",{session})["ok"].toBool() || shutdowns) return 1;
    if (backend.dispatch(owner,0,"StopSession",{"old-session"})["ok"].toBool() || shutdowns) return 1;
    if (!accepted("StopSession", {session}) || shutdowns != 1) return 1;
    const QJsonObject startRequest{{"method", "Start"}, {"country", "JP"}, {"usbId", "0000:0000"}};
    if (!accepted("StartSessionWithCountry", {adapter, "auto", "JP"}) ||
        lastSessionRequest != startRequest || !accepted("StopSession", {})) return 1;
    for (bool enabled : {true, false})
    {
        auto expected = startRequest;
        expected["periodicKeyframes"] = enabled;
        if (!accepted("StartSessionWithOptions", {adapter, "auto", "JP", enabled}) ||
            lastSessionRequest != expected || !accepted("StopSession", {})) return 1;
        expected = pairRequest;
        expected["periodicKeyframes"] = enabled;
        if (!accepted("PairWithOptions", {adapter, "0123", "real", "US", enabled}) ||
            lastSessionRequest != expected || !accepted("StopSession", {})) return 1;
    }
    return 0;
}
