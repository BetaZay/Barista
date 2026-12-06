#pragma once

#include "../windows/host_inventory.h"
#include "../windows/guest_image.h"
#include <QDialog>
#include <QTemporaryDir>
#include <array>
#include <functional>

class QFrame;
class QLabel;
class QPushButton;
class QProgressBar;
class QSettings;

namespace barista::windows
{
enum class SetupAction { EnableHypervisor, ProvisionGuest, InstallUsb, InitializeGuest };
struct SetupProgress
{
    QString message;
    qint64 value = 0;
    qint64 maximum = 0;
    int stage = 0;
};
struct SetupOperations
{
    using Completion = std::function<void(int, QString)>;
    using Progress = std::function<void(const SetupProgress&)>;
    std::function<SetupRequirements()> inspect;
    std::function<GuestImage()> image;
    std::function<void(SetupAction, QObject*, const QString&, Progress, Completion)> run;
};
SetupOperations InstalledSetupOperations();
bool NeedsFirstRun(QSettings& settings, const GuestImage& image);

class WindowsSetup final : public QDialog
{
public:
    enum { OpenSupport = 2 };
    WindowsSetup(QSettings& settings, SetupOperations operations);
    void reject() override;

private:
    void inspect();
    void begin(SetupAction action);
    void showProgress(const SetupProgress& step);
    void page(const QString& heading, const QString& body, const QString& primary,
              std::function<void()> onPrimary, const QString& alternate = {},
              std::function<void()> onAlternate = {});
    void usbRestart(bool reopened);
    QSettings& m_settings;
    SetupOperations m_operations;
    QLabel *m_stage, *m_heading, *m_body, *m_percent;
    QPushButton *m_primary, *m_alternate, *m_support;
    QProgressBar* m_progress;
    QWidget* m_track;
    std::array<QLabel*, 3> m_trackDots{};
    std::array<QFrame*, 2> m_trackLines{};
    std::function<void()> m_primaryAction, m_alternateAction;
    QTemporaryDir m_temp;
    QString m_cancelFile;
    bool m_busy = false;
    bool m_updatingBackend = false;
};
}
