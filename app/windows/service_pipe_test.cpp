#include "host_service.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>
#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 2 && argc != 3) return 1;
    const bool packaged = argc == 3 && app.arguments().at(2) == "--with-guest";
    const bool wrongServer = argc == 3 && app.arguments().at(2) == "--wrong-server";
    const bool initialize = argc == 3 && app.arguments().at(2) == "--initialize-guest";
    const auto id = QUuid::createUuid();
    QProcess worker;
    worker.start(QFileInfo(app.arguments().at(1)).absoluteFilePath(), {"--test-instance", id.toString()});
    if (!worker.waitForStarted()) return 1;
    QString result;
    const auto ok = barista::windows::ReadServicePipe("Barista.Test." + id.toString(QUuid::Id128),
        static_cast<unsigned long>(worker.processId()) + (wrongServer ? 1u : 0u), result,
        initialize ? "InitializeLinuxBackend" : "CheckLinuxBackend");
    std::cout << result.toStdString() << '\n';
    if (worker.state() != QProcess::NotRunning && !worker.waitForFinished(1000)) return 1;
    if (wrongServer)
        return !ok && result.contains("does not match the service manager") ? 0 : 1;
    if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0) return 1;
    if (initialize) return ok && result.startsWith("Linux service ") && result.endsWith(" is ready.") ? 0 : 1;
    if (packaged) return ok && QJsonDocument::fromJson(result.toUtf8()).object().contains("phase") ? 0 : 1;
    return !ok && result.startsWith("Guest disk unavailable.") ? 0 : 1;
}
