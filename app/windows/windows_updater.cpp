#include "windows_updater.h"
#include "host_inventory.h"
#include "../gui/update_checker.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QUuid>
#include <windows.h>
#include <shlobj.h>
#include <aclapi.h>
#include <sddl.h>
#include <cstring>
#include <memory>

namespace barista::windows
{
namespace
{
constexpr qint64 MetadataLimit = 256 * 1024;
constexpr qint64 SignatureLimit = 32 * 1024;
constexpr qint64 InstallerLimit = 2LL * 1024 * 1024 * 1024 - 1;

bool ReleaseVersion(const QString& version)
{
    static const QRegularExpression pattern(R"(\A(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.([1-9][0-9]{0,4})\z)");
    const auto match = pattern.match(version);
    return match.hasMatch() && match.captured(1).toUInt() <= 255 && match.captured(2).toUInt() <= 255 &&
           match.captured(3).toUInt() <= 65535;
}

QString SystemDirectory()
{
    wchar_t buffer[MAX_PATH];
    const auto size = GetSystemDirectoryW(buffer, MAX_PATH);
    return size && size < MAX_PATH ? QString::fromWCharArray(buffer, size) : QString();
}

bool ValidSigner(const QByteArray& report, const QByteArray& fingerprint)
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    bool valid = false;
    for (auto line : report.split('\n'))
    {
        const auto fields = line.trimmed().split(' ');
        if (fields.size() < 2 || fields[0] != "[GNUPG:]") continue;
        if (fields[1] == "BADSIG" || fields[1] == "ERRSIG" || fields[1] == "EXPSIG" ||
            fields[1] == "EXPKEYSIG" || fields[1] == "REVKEYSIG" || fields[1] == "KEYEXPIRED" ||
            fields[1] == "SIGEXPIRED") return false;
        // VALIDSIG identifies the signing key and the primary key that owns it.
        if (fields[1] != "VALIDSIG") continue;
        if (fields.size() < 11) return false;
        bool createdOk = false, expiresOk = false;
        const auto created = fields[4].toLongLong(&createdOk);
        const auto expires = fields[5].toLongLong(&expiresOk);
        valid = (fields[2] == fingerprint || (fields.size() >= 12 && fields[11] == fingerprint)) &&
                (fields[9] == "8" || fields[9] == "9" || fields[9] == "10") &&
                createdOk && created > 0 && created <= now + 300 && expiresOk && (expires == 0 || expires > now);
        if (!valid) return false;
    }
    return valid;
}
}

bool PrepareUpdateDirectory(const QString& path)
{
    // MSI runs elevated. The staging tree must remain writable only by elevated
    // administrators and SYSTEM, including files whose creator is the desktop user.
    // The inheritable OWNER RIGHTS ACE suppresses an owner's implicit WRITE_DAC.
    constexpr auto acl = L"O:BAG:BAD:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;RC;;;OW)";
    PSECURITY_DESCRIPTOR expected = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl, SDDL_REVISION_1, &expected, nullptr)) return false;
    const std::unique_ptr<void,decltype(&LocalFree)> releaseExpected(expected,LocalFree);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES),expected,FALSE};
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    if (!CreateDirectoryW(native.c_str(), &attributes) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const auto flags = GetFileAttributesW(native.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY) || (flags & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    PSID owner = nullptr, trustedOwner = nullptr;
    PACL permissions = nullptr, trustedPermissions = nullptr;
    PSECURITY_DESCRIPTOR actual = nullptr;
    if (GetNamedSecurityInfoW(native.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &permissions, nullptr, &actual) != ERROR_SUCCESS) return false;
    const std::unique_ptr<void,decltype(&LocalFree)> releaseActual(actual,LocalFree);
    BOOL ignored, present;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;
    if (!GetSecurityDescriptorControl(actual,&control,&revision) || !(control & SE_DACL_PROTECTED) ||
        !GetSecurityDescriptorOwner(expected,&trustedOwner,&ignored) || !owner || !EqualSid(owner,trustedOwner) ||
        !GetSecurityDescriptorDacl(expected,&present,&trustedPermissions,&ignored) || !present ||
        !permissions || !trustedPermissions || permissions->AceCount != trustedPermissions->AceCount) return false;
    for (DWORD i = 0; i < permissions->AceCount; ++i)
    {
        void *ace = nullptr, *trusted = nullptr;
        if (!GetAce(permissions,i,&ace) || !GetAce(trustedPermissions,i,&trusted)) return false;
        const auto bytes = static_cast<ACE_HEADER*>(trusted)->AceSize;
        if (static_cast<ACE_HEADER*>(ace)->AceSize != bytes || std::memcmp(ace,trusted,bytes) != 0) return false;
    }
    return true;
}

WindowsUpdateSource InstalledUpdateSource()
{
    WindowsUpdateSource source;
    const auto bin = QCoreApplication::applicationDirPath();
    if (!IsInstalledHost(bin)) return source;
    QDir runtime(QDir(bin).absoluteFilePath("../runtime"));
    source.online = QFileInfo(runtime.filePath("provision/recipe.json")).isFile();
    source.tools = runtime.absoluteFilePath("update-tools");
    source.keyring = QDir(source.tools).filePath("barista.gpg");
    PWSTR location = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &location)))
    {
        source.stageRoot = QDir(QString::fromWCharArray(location)).filePath("Barista Updates");
        CoTaskMemFree(location);
    }
    return source;
}

WindowsUpdater::WindowsUpdater(UpdateChecker& owner, QNetworkAccessManager& network, WindowsUpdateSource source)
    : QObject(&owner), m_owner(owner), m_network(network), m_source(std::move(source)) {}

WindowsUpdater::~WindowsUpdater() { clean(); }

QString WindowsUpdater::name(File file) const
{
    if (file == File::Feed) return "windows-v1.json";
    if (file == File::Manifest) return "build.json";
    return m_useSetup ? "BaristaSetup.exe" : "Barista.msi";
}

bool WindowsUpdater::createStage()
{
    QDir root(m_source.stageRoot);
    if (m_source.stageRoot.isEmpty()) return false;
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    // Another check can remove an empty root between validation and mkdir.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (m_source.prepareRoot(root.absolutePath()) && root.mkdir(id))
        {
            m_stage = root.filePath(id);
            return true;
        }
        if (root.exists()) break;
    }
    return false;
}

void WindowsUpdater::clean()
{
    if (m_reply)
    {
        disconnect(m_reply, nullptr, this, nullptr);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_process)
    {
        disconnect(m_process, nullptr, this, nullptr);
        m_process->kill();
        m_process->waitForFinished(1000);
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_output.close();
    if (!m_stage.isEmpty())
    {
        QDir stage(m_stage);
        for (File file : {File::Feed, File::Manifest, File::Installer})
        {
            stage.remove(name(file));
            stage.remove(name(file) + ".asc");
        }
        stage.remove("apply-update.ps1");
        QDir().rmdir(m_stage);
        QDir().rmdir(m_source.stageRoot); // Fails harmlessly while another stage exists.
        m_stage.clear();
    }
    m_expectedHash.clear();
    m_ready = false;
}

void WindowsUpdater::Cancel(bool notify)
{
    clean();
    const bool wasBusy = m_busy;
    m_busy = false;
    m_version.clear();
    if (wasBusy) emit m_owner.BusyChanged(false);
    if (notify)
    {
        emit m_owner.AvailabilityCleared();
        emit m_owner.Status("Update cancelled. Use Check for updates to try again.");
    }
}

void WindowsUpdater::fail(const QString& reason)
{
    const bool report = m_report;
    Cancel(false);
    emit m_owner.AvailabilityCleared();
    if (report) emit m_owner.Status(reason);
}

void WindowsUpdater::Check(bool manual)
{
    if (m_busy || (!manual && m_ready)) return;
    QSettings settings;
    const auto channel = UpdateChecker::Channel();
    const QString stamp = "updates/windowsLastAttempt/" + channel;
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto last = settings.value(stamp, 0).toLongLong();
    if (!manual && (!settings.value("updates/enabled", true).toBool() || (now >= last && now-last < 86400))) return;
    Cancel(false);
    m_report = manual;
    emit m_owner.AvailabilityCleared();
    if (m_source.stageRoot.isEmpty())
    {
        if (manual) emit m_owner.Status("Open the installed copy of Barista to check for Windows updates.");
        return;
    }
    settings.setValue(stamp, now);
    if (!createStage()) { fail("Could not create the Windows update folder in Program Files."); return; }
    m_channel = channel;
    m_busy = true;
    emit m_owner.BusyChanged(true);
    if (manual) emit m_owner.Status("Checking the " + channel + " channel…");
    fetch(File::Feed);
}

void WindowsUpdater::Install(const QString& version)
{
    if (m_busy || m_ready) return;
    m_report = true;
    if (m_version.isEmpty() || m_version != version || m_channel != UpdateChecker::Channel() ||
        !UpdateChecker::Newer(version,QCoreApplication::applicationVersion()))
    {
        fail("Check for updates again to select a current release.");
        return;
    }
    if (!createStage()) { fail("Could not create the Windows update folder in Program Files."); return; }
    m_busy = true;
    emit m_owner.BusyChanged(true);
    emit m_owner.Status("Checking the signed release for Barista " + version + "…");
    fetch(File::Manifest);
}

void WindowsUpdater::fetch(File file, bool signature)
{
    const auto filename = name(file) + (signature ? ".asc" : "");
    auto url = m_source.feed;
    if (file == File::Feed)
    {
        if (signature) url.setPath(url.path() + ".asc");
    }
    else
    {
        const auto tag = (m_channel == "stable" ? "v" : "build-") + m_version;
        url = m_source.releases.resolved(QUrl(tag + "/" + filename));
    }
    m_output.setFileName(QDir(m_stage).filePath(filename));
    if (!m_output.open(QIODevice::NewOnly | QIODevice::WriteOnly)) { fail("Could not create the update download."); return; }
    const bool payload = file == File::Installer && !signature;
    const qint64 limit = signature ? SignatureLimit : payload ? InstallerLimit : MetadataLimit;
    if (payload)
    {
        m_hash.reset();
        emit m_owner.Status("Downloading " + name(file) + "…");
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    request.setMaximumRedirectsAllowed(5);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto* reply = m_network.get(request);
    m_reply = reply;
    reply->setReadBufferSize(256 * 1024);
    auto consume = [this,reply,limit,payload]() {
        while (reply->bytesAvailable() > 0)
        {
            const auto bytes = reply->read(128 * 1024);
            if (bytes.isEmpty() || m_output.pos() + bytes.size() > limit || m_output.write(bytes) != bytes.size())
                return false;
            if (payload) m_hash.addData(bytes);
        }
        return true;
    };
    connect(reply,&QNetworkReply::readyRead,this,[this,consume] {
        if (!consume()) fail("The update download exceeded its limit or could not be written to disk.");
    });
    if (payload)
        connect(reply,&QNetworkReply::downloadProgress,this,[this](qint64 received,qint64 total) {
            const auto receivedMiB = QString::number(received / (1024*1024));
            const auto size = total > 0 ? " of " + QString::number(total / (1024*1024)) : QString();
            emit m_owner.Status("Downloaded " + receivedMiB + size + " MiB…");
        });
    QTimer::singleShot(payload ? 3600000 : 45000,reply,[reply] { if (!reply->isFinished()) reply->abort(); });
    connect(reply,&QNetworkReply::finished,this,[this,reply,file,signature,payload,consume] {
        const auto httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && httpStatus == 200 &&
                        consume() && m_output.pos() > 0 && m_output.flush();
        m_output.close();
        m_reply = nullptr;
        reply->deleteLater();
        if (httpStatus == 404 && file == File::Feed && !signature)
        {
            fail("The Windows update feed has not been published yet. Try again after the first Windows release.");
            return;
        }
        if (!ok) { fail("Could not download the Windows update. Check your connection and try again."); return; }
        if (payload && m_hash.result().toHex() != m_expectedHash)
        {
            fail("The installer checksum differs from the signed release. The download was discarded.");
            return;
        }
        if (signature) verify(file);
        else fetch(file, true);
    });
}

void WindowsUpdater::verify(File file)
{
    if (file == File::Installer) emit m_owner.Status("Verifying the installer signature…");
    auto* verifier = new QProcess(this);
    m_process = verifier;
    const QDir tools(m_source.tools);
    const QString data = QDir(m_stage).filePath(name(file));
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PATH", QDir::toNativeSeparators(tools.absolutePath()) + ";" + SystemDirectory());
    verifier->setProcessEnvironment(environment);
    verifier->setWorkingDirectory(tools.absolutePath());
    connect(verifier,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) fail("Could not start the Barista signature verifier. Repair the installation.");
    });
    connect(verifier,&QProcess::finished,this,[this,verifier,file](int code,QProcess::ExitStatus status) {
        const bool valid = code == 0 && status == QProcess::NormalExit &&
                           ValidSigner(verifier->readAllStandardOutput(),m_source.fingerprint);
        m_process = nullptr;
        verifier->deleteLater();
        if (!valid) { fail("The Barista release signature could not be verified. The download was discarded."); return; }
        verified(file);
    });
    QTimer::singleShot(file == File::Installer ? 300000 : 30000,verifier,[verifier] {
        if (verifier->state() != QProcess::NotRunning) verifier->kill();
    });
    verifier->start(tools.absoluteFilePath("gpgv.exe"), {"--homedir",m_stage,"--keyring",m_source.keyring,
                    "--status-fd","1","--",data + ".asc",data});
}

void WindowsUpdater::verified(File file)
{
    if (file == File::Installer)
    {
        m_ready = true;
        m_busy = false;
        emit m_owner.BusyChanged(false);
        emit m_owner.Status("Barista " + m_version + " is verified and ready to install.");
        emit m_owner.InstallReady(m_version);
        return;
    }
    QFile input(QDir(m_stage).filePath(name(file)));
    if (!input.open(QIODevice::ReadOnly)) { fail("Could not read the signed update information."); return; }
    const auto manifest = QJsonDocument::fromJson(input.read(MetadataLimit + 1)).object();
    input.close();
    if (file == File::Feed)
    {
        const auto channels = manifest.value("channels");
        if (manifest.value("schema").toInt() != 1 || !channels.isObject()) { fail("The signed Windows update feed is invalid."); return; }
        const auto channel = channels.toObject().value(m_channel);
        const auto version = channel.toObject().value("version").toString();
        if (!channel.isUndefined() && !ReleaseVersion(version)) { fail("The signed Windows channel entry is invalid."); return; }
        const auto latest = "updates/windowsLatest/" + m_channel;
        QSettings settings;
        const auto previous = settings.value(latest).toString();
        if (!version.isEmpty() && UpdateChecker::Newer(previous,version))
        {
            fail("The Windows update feed is older than the last verified release. Try again later.");
            return;
        }
        if (!version.isEmpty()) settings.setValue(latest,version);
        clean();
        m_busy = false;
        emit m_owner.BusyChanged(false);
        if (channel.isUndefined()) { if (m_report) emit m_owner.Status("No Windows release is available on the " + m_channel + " channel yet."); return; }
        if (!UpdateChecker::Newer(version,QCoreApplication::applicationVersion()))
        {
            if (m_report) emit m_owner.Status("You’re up to date on the " + m_channel + " channel.");
            return;
        }
        m_version = version;
        emit m_owner.Status("Barista " + version + " is available.");
        emit m_owner.UpdateAvailable(version);
        return;
    }
    const auto windows = manifest.value("windows").toObject();
    // Historical dual releases can update an offline installation in place.
    // New releases use setup for every installation.
    m_useSetup = m_source.online || !windows.contains("file");
    const auto installer = m_useSetup ? windows.value("setup").toObject() : windows;
    const auto digest = installer.value("sha256").toString();
    static const QRegularExpression checksum(R"(\A[0-9a-f]{64}\z)");
    if (manifest.value("version").toString() != m_version || installer.value("file").toString() != name(File::Installer) ||
        !checksum.match(digest).hasMatch())
    {
        fail("The signed release does not match the selected version and Windows installer.");
        return;
    }
    m_expectedHash = digest.toLatin1();
    fetch(File::Installer);
}

bool WindowsUpdater::LaunchInstaller()
{
    if (!m_ready || m_channel != UpdateChecker::Channel()) return false;
    const auto helper = QDir(m_stage).filePath("apply-update.ps1");
    const auto system = SystemDirectory();
    if (system.isEmpty() || !QFile::copy(QDir(m_source.tools).filePath("apply-update.ps1"),helper))
    {
        fail("Could not prepare the installer handoff. Check for updates and try again.");
        return false;
    }
    QProcess process;
    process.setProgram(system + "/WindowsPowerShell/v1.0/powershell.exe");
    process.setArguments({"-NoProfile","-NonInteractive","-ExecutionPolicy","Bypass","-WindowStyle","Hidden",
                          "-File",helper,"-Directory",m_stage,"-Kind",m_useSetup ? "online" : "offline",
                          "-AppPid",QString::number(QCoreApplication::applicationPid())});
    process.setWorkingDirectory(system);
    if (!process.startDetached()) { fail("Windows could not start the update installer."); return false; }
    // The separate installer owns cleanup after this point, including when MSI replaces Barista.
    m_stage.clear();
    m_ready = false;
    return true;
}
}
