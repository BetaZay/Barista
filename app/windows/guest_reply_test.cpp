#include "guest_reply.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QThread>
#include <iostream>

using namespace barista::windows;
namespace
{
void send(const QJsonObject& object)
{
    std::cout << QJsonDocument(object).toJson(QJsonDocument::Compact).constData() << '\n' << std::flush;
}
int fixture()
{
    send({{"version",1},{"ready",true}});
    for (std::string row; std::getline(std::cin,row);)
    {
        auto request = QJsonDocument::fromJson(QByteArray::fromStdString(row)).object();
        const auto mode = request["mode"].toString();
        QJsonObject reply{{"version",1},{"id",request["id"]},{"ok",true}};
        if (mode == "exit") return 0;
        if (mode == "bad") { std::cout << "not JSON\n" << std::flush; continue; }
        if (mode == "error") { reply["ok"] = false; reply["error"] = "Synthetic D-Bus error"; }
        if (mode == "slow") QThread::msleep(150);
        reply["result"] = QString(36000, 'x');
        send(reply);
    }
    return 0;
}
}
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 2) return fixture();
    QProcess guest;
    guest.start(app.applicationFilePath(), {"--mock"});
    std::atomic_bool stopping = false;
    QJsonObject response;
    QString error;
    auto read = [&](const QString& id, int timeout) {
        return ReceiveGuestReply(guest,id,timeout,stopping,response,error);
    };
    auto request = [&](const QString& id, const QString& mode) {
        const auto wire = QJsonDocument(QJsonObject{{"id",id},{"mode",mode}}).toJson(QJsonDocument::Compact) + '\n';
        return guest.write(wire) == wire.size() && (!guest.bytesToWrite() || guest.waitForBytesWritten(1000));
    };
    if (!guest.waitForStarted() || read({},3000) != GuestReply::Ok || !response["ready"].toBool()) return 1;
    if (!request("first","error") || read("first",1000) != GuestReply::Rejected || error != "Synthetic D-Bus error") return 1;
    if (!request("old","slow") || read("old",25) != GuestReply::Timeout) return 1;
    if (!request("new","ok")) return 1;
    QThread::msleep(200); // Both replies may now be available together.
    if (read("new",2000) != GuestReply::Ok || response["id"] != "new") return 1;
    if (!request("bad","bad") || read("bad",1000) != GuestReply::Invalid) return 1;
    if (!request("last","exit") || read("last",1000) != GuestReply::Disconnected) return 1;
    return 0;
}
