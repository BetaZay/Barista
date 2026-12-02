#pragma once

#include "../windows/host_inventory.h"
#include <QDialog>
#include <functional>

class QLabel;
class QPushButton;
class QProgressBar;
class QSettings;

namespace barista::windows
{
enum class SetupAction { EnableHypervisor, InstallUsb, InitializeGuest };
struct SetupOperations
{
    using Completion = std::function<void(int, QString)>;
    std::function<SetupRequirements()> inspect;
    std::function<void(SetupAction, QObject*, Completion)> run;
};
SetupOperations InstalledSetupOperations();
bool NeedsFirstRun(QSettings& settings);

class WindowsSetup final : public QDialog
{
public:
    enum { OpenSupport = 2 };
    WindowsSetup(QSettings& settings, SetupOperations operations);
    void reject() override;

private:
    void inspect();
    void begin(SetupAction action);
    void page(const QString& heading, const QString& body, const QString& primary,
              std::function<void()> onPrimary, const QString& alternate = {},
              std::function<void()> onAlternate = {});
    void usbRestart(bool reopened);
    QSettings& m_settings;
    SetupOperations m_operations;
    QLabel *m_heading, *m_body;
    QPushButton *m_primary, *m_alternate, *m_support;
    QProgressBar* m_progress;
    std::function<void()> m_primaryAction, m_alternateAction;
    bool m_busy = false;
};
}
