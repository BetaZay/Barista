#pragma once
#include <QMainWindow>
#include <QMap>
#include "api/types.h"
#include "control_client.h"
class DesktopStreamer;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSystemTrayIcon;
class QCheckBox;
class QAction;
class QCloseEvent;
class QTabWidget;
class QDialog;
class QStackedWidget;
#ifdef Q_OS_WIN
class WindowsUpdatePanel;
#endif
class Window : public QMainWindow {
    Q_OBJECT
public:
    explicit Window(bool smokeTest = false);
signals:
    void PairingStopRequested();
public slots:
    void ShowWindow();
    void OpenSupportSettings();
    void RunInBackground();
    void Quit();
    void OpenPairing();
    void RefreshAdapters();
    void ApplyAdapters(const QStringList& interfaces);
protected:
    void closeEvent(QCloseEvent* event) override;
private slots:
    void ApplyStatus(const barista::api::SessionStatus& status);
    void CancelPairing();
    void ShowConnectionProgress();
private:
    bool ConfirmWifi(bool pairing, const QString& interface);
    barista::api::SessionMode Mode() const;
    void ApplyGamePads(const std::vector<barista::api::GamePad>& gamePads);
    void RefreshSavedGamePads();
    void RefreshDiagnostics();
    void ViewSelectedLog();
    QString SupportExport(QString& error) const;
    void InitializePairingPattern();
    void UpdateHomeDevice();
    void CheckInstalledVersion();
    void RefreshDesktopSources();
    void StartDesktopSharing();
    bool m_restartRequired = false;
    QLabel* m_updateStatus = nullptr;
    ControlClient m_client;
    QTabWidget *m_tabs, *m_settingsTabs;
    QComboBox *m_interface, *m_mode, *m_logFiles;
    QLineEdit *m_code, *m_country, *m_endpoint;
    QLabel *m_status, *m_message, *m_description, *m_hint, *m_details, *m_supportId;
    QLabel *m_pairTitle, *m_pairInstructions, *m_pairStage;
    QStackedWidget* m_pairContent;
    QLabel *m_gamepadState, *m_gamepadPhase, *m_gamepadMode, *m_gamepadIface, *m_gamepadBattery;
    QLabel *m_appName, *m_appLock, *m_appLastSeen, *m_appSocket, *m_appIdleLogo, *m_appLogo;
    QLabel* m_appSummary;
    QLabel *m_homeStatus, *m_deviceTitle, *m_homeDeviceDetail, *m_waitingStatus, *m_waitingAdapter;
    QLabel* m_noGamePads;
    QDialog *m_pairDialog, *m_waitingDialog;
    std::array<QLabel*,4> m_pairSymbolLabels{};
    QWidget* m_pairSymbols;
    QPushButton *m_start, *m_stop, *m_pair, *m_copy, *m_prepare;
    QPushButton *m_screenMode, *m_controllerMode, *m_desktopMode, *m_gameMirroringMode;
    DesktopStreamer* m_desktop;
    QWidget* m_desktopPanel;
    QComboBox* m_desktopSource;
    QPushButton *m_desktopChoose, *m_desktopStop, *m_desktopKeyboard;
    QLabel *m_desktopStatus, *m_desktopControlsHint;
    bool m_desktopAttempted = false;
    QPushButton* m_waitingStop;
    QPushButton *m_renamePair, *m_removePair;
    QPushButton *m_viewLog, *m_openLogs, *m_copyDiagnostics, *m_saveDiagnostics;
    QPushButton *m_refreshAdapters, *m_errorDetails, *m_errorRetry;
    QCheckBox* m_includeLog;
    QCheckBox* m_background;
    QSystemTrayIcon* m_tray;
    QAction *m_trayStart, *m_trayStop;
    QListWidget* m_savedGamePads;
    QMap<QString,QLabel*> m_health;
    barista::api::SessionStatus m_lastStatus;
    QString m_operationError;
#ifdef Q_OS_WIN
    WindowsUpdatePanel* m_windowsUpdates = nullptr;
    QString m_radioSetupProgress;
    bool m_confirmedEmptyPads = false;
    bool NeedsInitialPairing() const;
#endif
    QString m_logDirectory, m_supportReport;
    QStringList m_availableInterfaces;
    QStringList DiscoverAdapterNames();
    QString AdapterLabel(const QString& name) const;
#ifdef Q_OS_WIN
    QMap<QString, QString> m_windowsAdapterLabels;
#endif
    QString m_appLogoSource;
    bool m_pending = false;
    bool m_pairingRequested = false;
    bool m_connectionRequested = false;
    bool m_smokeTest = false, m_backgroundNotice = false;
    bool m_quitting = false;
};
