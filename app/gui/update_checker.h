#pragma once
#include <QObject>
#include <QNetworkAccessManager>
#include <QString>
#include <QSysInfo>
#include <QUrl>
#ifdef Q_OS_WIN
namespace barista::windows { class WindowsUpdater; }
#endif

class UpdateChecker : public QObject
{
    Q_OBJECT
public:
    // Explicit dependencies make network/timing behavior testable without
    // changing real system configuration or contacting the production feed.
    struct Environment
    {
        QString channelPath = "/etc/barista/update-channel";
        QString osReleasePath = "/etc/os-release";
        QString architecture = QSysInfo::currentCpuArchitecture();
        QUrl endpoint = QUrl("https://projectbarista.github.io/Barista/updates/v1.json");
        int timeoutMs = 10000;
#ifdef Q_OS_WIN
        bool windows = true;
#endif
    };
    explicit UpdateChecker(QObject* parent = nullptr);
    ~UpdateChecker() override;
    UpdateChecker(const Environment& environment, QObject* parent);
    void Check(bool manual = false);
    static QString Target(const QByteArray& osRelease, const QString& architecture);
    static bool Newer(const QString& candidate, const QString& installed);
    static QString Available(const QByteArray& json, const QString& channel,
                             const QString& target, const QString& installed);
    static bool IsAppImage();
    static QString Channel();
    static QUrl ReleaseNotes(const QString& channel, const QString& version);
#ifdef Q_OS_WIN
    void SetChannel(const QString& channel);
    void Install(const QString& version);
    bool LaunchInstaller();
    void Cancel();
#endif
signals:
    void Status(const QString& message);
    void UpdateAvailable(const QString& version);
#ifdef Q_OS_WIN
    void AvailabilityCleared();
    void InstallReady(const QString& version);
    void BusyChanged(bool busy);
#endif
private:
    QNetworkAccessManager m_network;
    Environment m_environment;
    bool m_checking = false;
#ifdef Q_OS_WIN
    barista::windows::WindowsUpdater* m_windows = nullptr;
#endif
};
