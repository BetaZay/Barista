#include "windows_updater.h"
#include "../gui/update_checker.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <stdexcept>
#include <windows.h>
#include <shlobj.h>

namespace
{
void Require(bool condition, const QString& message)
{
    if (!condition) throw std::runtime_error(message.toStdString());
}

void Until(const std::function<bool()>& predicate)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 10000)
    {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    Require(predicate(), "Timed out waiting for the Windows updater.");
}
}

void WindowsSignedUpdateTests(const QString& verifier, const QString& fixturePath)
{
    // All signatures in this fixture belong to a disposable test key. Only its public key is stored.
    QFile fixtureFile(fixturePath);
    Require(QFileInfo(verifier).isFile(), "Missing Windows test verifier. Run cmake -DBUILD_DIR=<absolute-build-dir> -P .github/scripts/prepare-windows-verifier.cmake.");
    Require(fixtureFile.open(QIODevice::ReadOnly), "Open signed test fixture");
    const auto fixture = QJsonDocument::fromJson(fixtureFile.readAll()).object();
    QTemporaryDir home;
    Require(home.isValid(), "Create test state directory");
    const QString insecure = home.filePath("unprotected");
    Require(QDir().mkdir(insecure) && !barista::windows::PrepareUpdateDirectory(insecure),
            "Reject a pre-existing staging root with inherited user permissions");
    if (IsUserAnAdmin())
    {
        const QString secured = home.filePath("protected");
        Require(barista::windows::PrepareUpdateDirectory(secured) && barista::windows::PrepareUpdateDirectory(secured),
                "Create and reuse the administrator-only staging root");
        Require(QDir().rmdir(secured),"Remove protected test root");
    }
    QCoreApplication::setOrganizationName("BaristaTests");
    QCoreApplication::setApplicationName("WindowsUpdater");
    QCoreApplication::setApplicationVersion("0.1.10");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,home.path());
    QFile key(home.filePath("fixture.gpg"));
    Require(key.open(QIODevice::WriteOnly), "Create fixture keyring");
    key.write(QByteArray::fromBase64(fixture.value("keyring").toString().toLatin1()));
    key.close();

    QTcpServer server;
    Require(server.listen(QHostAddress::LocalHost), "Open local update fixture server");
    QStringList requests;
    QHash<QString,QByteArray> files;
    QObject::connect(&server,&QTcpServer::newConnection,&server,[&] {
        auto* socket = server.nextPendingConnection();
        QObject::connect(socket,&QTcpSocket::readyRead,socket,[&,socket] {
            if (!socket->canReadLine()) return;
            const auto path = QString::fromLatin1(socket->readLine().split(' ').value(1));
            requests.append(path);
            socket->readAll();
            const auto body = files.value(path);
            socket->write(files.contains(path) ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n");
            socket->write("Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
        QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
    });
    auto serve = [&](const QString& path, const QString& fixtureName) {
        const auto item = fixture.value(fixtureName).toObject();
        files[path] = item.value("data").toString().toUtf8();
        files[path + ".asc"] = item.value("signature").toString().toUtf8();
    };
    const QString feed = "/feed/windows-v1.json";
    const QString stable = "/downloads/v0.1.11/";
    const QString preview = "/downloads/build-0.1.11/";
    for (const auto& tag : {stable,preview})
    {
        serve(tag + "build.json", "manifest");
        serve(tag + "BaristaSetup.exe", "online");
        serve(tag + "Barista.msi", "offline");
    }
    barista::windows::WindowsUpdateSource source;
    Require(source.feed == QUrl("https://projectbarista.github.io/Barista/updates/windows-v1.json"),
            "Windows notices use the ProjectBarista feed");
    Require(source.releases.resolved(QUrl("build-0.2.104/build.json")) ==
            QUrl("https://github.com/ProjectBarista/Barista/releases/download/build-0.2.104/build.json"),
            "Resolve signed manifests in the ProjectBarista repository");
    source.tools = QFileInfo(verifier).absolutePath();
    source.keyring = key.fileName();
    source.stageRoot = home.filePath("Barista Updates");
    source.prepareRoot = [](const QString& path) { return QDir().mkpath(path); };
    source.fingerprint = fixture.value("fingerprint").toString().toLatin1();
    const QUrl site("http://127.0.0.1:" + QString::number(server.serverPort()));
    source.feed = site.resolved(QUrl(feed));
    source.releases = site.resolved(QUrl("/downloads/"));

    UpdateChecker::Environment environment;
    environment.windows = false;
    UpdateChecker owner(environment,nullptr);
    QNetworkAccessManager network;
    QString status, offer, ready;
    bool busy = false;
    QObject::connect(&owner,&UpdateChecker::Status,&owner,[&](QString s) { status = s; });
    QObject::connect(&owner,&UpdateChecker::BusyChanged,&owner,[&](bool value) { busy = value; });
    QObject::connect(&owner,&UpdateChecker::AvailabilityCleared,&owner,[&] { offer.clear(); ready.clear(); });
    QObject::connect(&owner,&UpdateChecker::UpdateAvailable,&owner,[&](QString version) { offer = version; });
    QObject::connect(&owner,&UpdateChecker::InstallReady,&owner,[&](QString version) { ready = version; });

    for (bool online : {false,true})
    {
        serve(feed,"feed");
        source.online = online;
        const auto tag = online ? preview : stable;
        const auto filename = online ? "BaristaSetup.exe" : "Barista.msi";
        const auto asset = tag + filename;
        QSettings().setValue("updates/channel",online ? "preview" : "stable");
        barista::windows::WindowsUpdater updater(owner,network,source);
        auto check = [&] {
            updater.Check(true);
            Until([&] { return !busy; });
        };
        auto download = [&] {
            Require(offer == "0.1.11","Expected signed update offer. " + status);
            requests.clear();
            updater.Install(offer);
            Until([&] { return !busy; });
        };
        check();
        download();
        Require(ready == "0.1.11" && requests.contains(asset) && requests.contains(asset + ".asc"),
                "Download and verify correct edition/tag. " + status);
        const auto stageDirs = QDir(source.stageRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        Require(stageDirs.size() == 1 && QFileInfo::exists(source.stageRoot + "/" + stageDirs.first() + "/" + filename),
                "Keep verified installer until confirmed");
        updater.Check(false);
        Require(!busy && ready == "0.1.11", "Automatic checks preserve staged installer");
        updater.Cancel();
        Require(!QFileInfo::exists(source.stageRoot), "Clean cancelled stage and empty parent");

        serve(tag+"build.json","standard");
        files.remove(tag+"Barista.msi");
        files.remove(tag+"Barista.msi.asc");
        check();
        download();
        Require(ready == "0.1.11" && requests.contains(tag+"BaristaSetup.exe.asc") &&
                !requests.contains(tag+"Barista.msi"), "Verify standard setup on either installed edition. " + status);
        updater.Cancel();
        Require(!QFileInfo::exists(source.stageRoot), "Clean the standard setup stage");
        serve(tag+"build.json","manifest");
        serve(tag+"Barista.msi","offline");

        files[asset].append("changed");
        check();
        download();
        Require(ready.isEmpty() && status.contains("checksum") && !requests.contains(asset + ".asc"),"Reject modified installer");
        serve(asset,online ? "online" : "offline");
        files[asset+".asc"] = files[feed+".asc"];
        check();
        download();
        Require(ready.isEmpty() && status.contains("signature"),"Reject a wrong installer signature");
        serve(asset,online ? "online" : "offline");

        files[tag+"build.json"].append(" ");
        check();
        download();
        Require(ready.isEmpty() && status.contains("signature") && !requests.contains(asset), "Reject tampered build manifest");
        serve(tag+"build.json","wrongVersion");
        check();
        download();
        Require(ready.isEmpty() && status.contains("selected version") && !requests.contains(asset), "Bind signed manifest to feed version");
        serve(tag+"build.json","manifest");
        serve(feed,"empty");
        check();
        Require(offer.isEmpty() && status.contains("No Windows release"),"Unpublished channel is empty");
        files[feed].append(" ");
        check();
        Require(offer.isEmpty() && status.contains("signature"),"Reject tampered feed");
        serve(feed,"feed");
        QSettings().setValue("updates/windowsLatest/" + UpdateChecker::Channel(),"0.1.12");
        check();
        Require(offer.isEmpty() && status.contains("older than"),"Reject a signed feed older than the last one seen for this channel");
        QSettings().remove("updates/windowsLatest/" + UpdateChecker::Channel());
        updater.Check(true);
        Require(busy,"Start cancellable Windows check");
        updater.Cancel();
        Require(!busy && offer.isEmpty() && !QFileInfo::exists(source.stageRoot),"Cancel a live request and remove staging");
    }
    source.fingerprint = QByteArray(40,'F');
    serve(feed,"feed");
    barista::windows::WindowsUpdater otherSigner(owner,network,source);
    otherSigner.Check(true);
    Until([&] { return !busy; });
    Require(offer.isEmpty() && status.contains("signature"),"Reject a valid signature from a different primary key");
    files.remove(feed);
    otherSigner.Check(true);
    Until([&] { return !busy; });
    Require(offer.isEmpty() && status.contains("not been published"),"Report missing first Windows feed");
}
