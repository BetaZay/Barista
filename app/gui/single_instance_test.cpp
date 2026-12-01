#include "single_instance.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication app(argc,argv);
    if (argc == 3 && app.arguments().at(1) == "--secondary")
    {
        SingleInstance secondary(app.arguments().at(2));
        return secondary.Start() == SingleInstance::Result::Forwarded ? 0 : 1;
    }
    QTemporaryDir directory;
    if (!directory.isValid()) return 1;
    const auto path = directory.filePath("ui.sock");
    auto wait = [](auto condition) {
        QElapsedTimer clock; clock.start();
        while (!condition() && clock.elapsed() < 1500) { QCoreApplication::processEvents(); QThread::msleep(1); }
        return condition();
    };
    {
        SingleInstance primary(path);
        const auto primaryResult = primary.Start();
        if (primaryResult != SingleInstance::Result::Primary) { std::cerr << "primary " << int(primaryResult) << '\n'; return 1; }
        int shows = 0;
        QObject::connect(&primary,&SingleInstance::ShowRequested,[&] { ++shows; });
        auto forward = [&](int expected) {
            QProcess client;
            client.start(app.applicationFilePath(), {"--secondary", path});
            return wait([&] { return client.state() == QProcess::NotRunning && shows == expected; }) &&
                client.exitStatus() == QProcess::NormalExit && client.exitCode() == 0;
        };
        if (!forward(1)) { std::cerr << "secondary " << shows << '\n'; return 1; }
        QLocalSocket bad;
        bad.connectToServer(primary.ServerName());
        if (!bad.waitForConnected(1000)) { std::cerr << "bad-connect\n"; return 1; }
        bad.write("not-a-command\n"); bad.flush();
        if (!wait([&] { return bad.state() == QLocalSocket::UnconnectedState; }) || shows != 1) { std::cerr << "bad-close " << shows << '\n'; return 1; }
        if (!forward(2)) { std::cerr << "third " << shows << '\n'; return 1; }
    }
    SingleInstance reopened(path);
    if (reopened.Start() != SingleInstance::Result::Primary) { std::cerr << "reopened\n"; return 1; }
    std::cout << "single-instance activation passed\n";
    return 0;
}
