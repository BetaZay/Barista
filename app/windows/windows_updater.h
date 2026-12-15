#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QUrl>
#include <functional>

class UpdateChecker;
class QNetworkReply;

namespace barista::windows
{
bool PrepareUpdateDirectory(const QString& path);
struct WindowsUpdateSource
{
    QUrl feed{"https://projectbarista.github.io/Barista/updates/windows-v1.json"};
    QUrl releases{"https://github.com/ProjectBarista/Barista/releases/download/"};
    QString tools, keyring, stageRoot;
    QByteArray fingerprint{"F8006F0E1A05DF681278EE055E51F16759FC98B9"};
    bool online = false;
    std::function<bool(const QString&)> prepareRoot = PrepareUpdateDirectory;
};

WindowsUpdateSource InstalledUpdateSource();

class WindowsUpdater final : public QObject
{
public:
    WindowsUpdater(UpdateChecker& owner, QNetworkAccessManager& network, WindowsUpdateSource source);
    ~WindowsUpdater() override;
    void Check(bool manual);
    void Install(const QString& version);
    bool LaunchInstaller();
    void Cancel(bool notify = true);
private:
    enum class File { Feed, Manifest, Installer };
    bool createStage();
    void clean();
    void fail(const QString& reason);
    void fetch(File file, bool signature = false);
    void verify(File file);
    void verified(File file);
    QString name(File file) const;
    UpdateChecker& m_owner;
    QNetworkAccessManager& m_network;
    WindowsUpdateSource m_source;
    QString m_stage, m_channel, m_version;
    QByteArray m_expectedHash;
    QPointer<QNetworkReply> m_reply;
    QPointer<QProcess> m_process;
    QFile m_output;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    bool m_useSetup = false;
    bool m_busy = false, m_report = false, m_ready = false;
};
}
