#include "guest_status.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <iostream>

namespace
{
int SimulateGuest(const QString& scenario)
{
    std::cout << "{\"ready\":true,\"version\":1}" << std::endl;
    std::string line;
    if (!std::getline(std::cin, line)) return 1;
    const auto request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
    if (request.value("method").toString() != "GetStatus" || request.value("version").toInt() != 1 ||
        request.value("id").toString().size() != 32) return 1;
    QJsonObject reply{{"version", 1}, {"id", request.value("id")}, {"apiVersion", 3},
        {"serviceVersion", "fixture"}, {"phase", "idle"}, {"running", false}, {"connected", false}};
    if (scenario == "wrong-id") reply.insert("id", "previous-request");
    if (scenario == "wrong-version") reply.insert("version", 2);
    if (scenario == "missing-field") reply.remove("connected");
    std::cout << QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString() << std::endl;
    return scenario == "failed-shutdown" ? 1 : 0;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().contains("-accel"))
        return SimulateGuest(qEnvironmentVariable("BARISTA_GUEST_TEST_CASE"));
    QTemporaryDir temp;
    QFile disk(temp.filePath("fixture.qcow2"));
    if (!temp.isValid() || !disk.open(QIODevice::WriteOnly)) return 1;
    disk.close();
    for (const auto scenario : {"valid", "wrong-id", "wrong-version", "missing-field", "failed-shutdown"})
    {
        qputenv("BARISTA_GUEST_TEST_CASE", scenario);
        QString result;
        const bool ok = barista::windows::ReadGuestStatus(disk.fileName(), app.applicationFilePath(), result);
        if (ok != (QString::fromLatin1(scenario) == "valid") ||
            (ok && QJsonDocument::fromJson(result.toUtf8()).object().value("phase").toString() != "idle"))
        {
            std::cerr << scenario << ": " << result.toStdString() << '\n';
            return 1;
        }
    }
    return 0;
}
