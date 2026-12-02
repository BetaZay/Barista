#include "host_backend.h"
#include "host_inventory.h"
#include <QCoreApplication>
#include <QStandardPaths>
#include <iostream>

namespace
{
enum class Query { Good, Error, Timeout, Broken, Incomplete };
Query next = Query::Good;
int shutdowns = 0;
}

namespace barista::windows
{
// Exercise the production dispatcher without asking the installed service for a
// real adapter. A private child gives GuestSession its normal process lifetime.
std::optional<UsbRadio> ResolveUsbRadio(const QString&, QString&)
{
    return UsbRadio{"1-1","0000:0000","fake-binding",false,true};
}
GuestSession::~GuestSession() { close(); }
bool GuestSession::start(const QString&, const QString&, QString&)
{
    m_process.start(QCoreApplication::applicationFilePath(), {"--fake-guest"});
    return m_process.waitForStarted(2000);
}
void GuestSession::close()
{
    if (running())
    {
        ++shutdowns;
        m_process.closeWriteChannel();
        m_process.waitForFinished(2000);
    }
}
QJsonObject GuestSession::appHook(quint32) { return {}; }
GuestReply GuestSession::call(QJsonObject request, QJsonValue& result, QString& error)
{
    const QString method = request["method"].toString();
    if (method == "GetStatus")
    {
        if (next == Query::Error) { error = "Synthetic guest rejection"; return GuestReply::Rejected; }
        if (next == Query::Timeout) { error = "Synthetic timeout"; return GuestReply::Timeout; }
        if (next == Query::Broken) { error = "Synthetic transport loss"; return GuestReply::Disconnected; }
        if (next == Query::Incomplete) { result = QJsonObject{}; return GuestReply::Ok; }
        result = QJsonObject{{"phase","runtime"},{"running",true}};
    }
    return GuestReply::Ok;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 2) { std::string s; std::getline(std::cin,s); return 0; }
    QStandardPaths::setTestModeEnabled(true);
    using namespace barista::windows;
    std::atomic_bool stopping = false;
    HostBackend backend(stopping);
    const QString owner = "S-1-5-21-111", other = "S-1-5-21-222";
    const auto start = backend.dispatch(owner, 0, "PairWithCountry",
        {"{05050505-0505-0505-0505-050505050505}","0123","real","US"});
    const QString session = start["result"].toObject()["windowsSessionId"].toString();
    if (!start["ok"].toBool() || session.size() != 32) return 1;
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
    if (backend.dispatch(other,0,"StopSession",{session})["ok"].toBool() || shutdowns) return 1;
    if (backend.dispatch(owner,0,"StopSession",{"old-session"})["ok"].toBool() || shutdowns) return 1;
    return backend.dispatch(owner,0,"StopSession",{session})["ok"].toBool() && shutdowns == 1 ? 0 : 1;
}
