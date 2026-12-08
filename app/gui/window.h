#pragma once
#include <QMainWindow>
#include <QMap>
#include <array>
#include "api/types.h"
#include "control_client.h"
class DesktopStreamer;
class AmiiboCatalog;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSystemTrayIcon;
class QCheckBox;
class QAction;
class QCloseEvent;
class QTabWidget;
class QStackedWidget;
class QVBoxLayout;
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
    // One step of the Home connection path: This PC → Wi-Fi adapter → GamePad.
    struct PathNode
    {
        QLabel* dot = nullptr;
        QFrame* line = nullptr;
        QLabel* title = nullptr;
        QLabel* detail = nullptr;
        QVBoxLayout* column = nullptr;
    };
    enum class NodeState { Idle, Active, Lit, Error };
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
    void SetNode(int index, NodeState state, const QString& title, const QString& detail);
    void PlaceNotice(int index);
    void RebuildAdapterChoices();
    void ShowMessage(const QString& text);
    void HideMessage();
    void UpdateAmiiboPanel(const barista::api::SessionStatus& status);
    void SaveAmiiboDump();
    bool m_restartRequired = false;
    QLabel* m_updateStatus = nullptr;
    ControlClient m_client;
    QTabWidget *m_tabs, *m_settingsTabs;
    QComboBox *m_interface, *m_mode, *m_logFiles;
    QLineEdit *m_code, *m_country, *m_endpoint;
    QLabel *m_status, *m_message, *m_description, *m_hint, *m_details, *m_supportId;
    QFrame* m_messageFrame;
    QLabel *m_pairTitle, *m_pairInstructions, *m_pairStage;
    QStackedWidget* m_pairContent;
    QLabel *m_gamepadState, *m_gamepadPhase, *m_gamepadMode, *m_gamepadIface, *m_gamepadBattery;
    QLabel *m_appName, *m_appLock, *m_appLastSeen, *m_appSocket, *m_appIdleLogo, *m_appLogo;
    QLabel* m_appSummary;
    QLabel *m_deviceTitle, *m_homeDeviceDetail;
    QLabel* m_noGamePads;
    std::array<PathNode,3> m_nodes{};
    QFrame *m_pathCard, *m_notice, *m_sessionPanel, *m_appCard, *m_pairPanel;
    QLabel *m_noticeText, *m_sessionSummary, *m_controllerNote, *m_modeHint;
    QPushButton *m_noticeFix, *m_adapterNode, *m_cancelPair, *m_homeCopy;
    QWidget* m_adapterChoices;
    QVBoxLayout* m_adapterChoicesLayout;
    bool m_adapterPickerOpen = false;
    std::array<QLabel*,4> m_pairSymbolLabels{};
    QWidget* m_pairSymbols;
    QPushButton *m_start, *m_stop, *m_pair, *m_copy, *m_prepare;
    QPushButton *m_screenMode, *m_controllerMode, *m_desktopMode, *m_gameMirroringMode;
    DesktopStreamer* m_desktop;
    QWidget* m_desktopPanel;
    QComboBox* m_desktopSource;
    QPushButton *m_desktopChoose, *m_desktopStop, *m_desktopKeyboard;
    QLabel *m_desktopStatus, *m_desktopControlsHint;
    QCheckBox* m_touchMouse;
    QCheckBox* m_systemAudio;
    bool m_desktopAttempted = false;
    QPushButton *m_renamePair, *m_removePair;
    QPushButton *m_viewLog, *m_openLogs, *m_copyDiagnostics, *m_saveDiagnostics;
    QPushButton *m_refreshAdapters, *m_errorDetails, *m_errorRetry;
    QCheckBox* m_includeLog;
    QCheckBox* m_background;
    QSystemTrayIcon* m_tray;
    QAction *m_trayStart, *m_trayStop;
    QListWidget* m_savedGamePads;
    QFrame* m_amiiboPanel = nullptr;
    AmiiboCatalog* m_amiiboCatalog = nullptr;
    QWidget* m_amiiboResult = nullptr;
    QLabel *m_amiiboName = nullptr, *m_amiiboImage = nullptr;
    QLabel *m_amiiboStatus = nullptr, *m_amiiboDetail = nullptr;
    QPushButton *m_amiiboScan = nullptr, *m_amiiboCancel = nullptr, *m_amiiboSave = nullptr;
    uint32_t m_amiiboGeneration = 0;
    bool m_amiiboScanRequested = false;
    QString m_amiiboError;
    QString m_amiiboModelId;
    bool m_amiiboLookupFailed = false;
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
