#pragma once

#include <QWidget>

class QLabel;
class QComboBox;
class QProgressBar;
class QPushButton;
class UpdateChecker;

class WindowsUpdatePanel final : public QWidget
{
    Q_OBJECT
public:
    WindowsUpdatePanel(UpdateChecker* checker, bool smokeTest, QWidget* parent);
    QLabel* Status() const { return m_status; }
    void SetSessionBusy(bool busy);
    void ServiceIdleChecked(quint64 request, const QString& reason);
signals:
    void CheckServiceIdle(quint64 request);
    void InstallerLaunched();
private:
    void RefreshActions();
    QLabel *m_status, *m_sessionHint;
    QComboBox* m_channel;
    QPushButton *m_check, *m_download, *m_install, *m_cancel, *m_notes;
    QProgressBar* m_progress;
    UpdateChecker* m_checker;
    QString m_available, m_ready;
    bool m_working = false, m_sessionBusy = false;
    bool m_checkingSession = false;
    quint64 m_request = 0;
};
