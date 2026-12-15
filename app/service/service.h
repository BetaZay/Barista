#pragma once
#include <QObject>
#include <QDBusContext>
#include <QDBusMessage>
#include <QProcess>
#include <QLocalSocket>
#include <QTimer>
#include <QVariantMap>
#include <QFile>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include "api/types.h"
#include <barista/barista.hpp>
#include "iwd_handoff.h"
#include "uinput_output.h"

class Service : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.barista.Service1")
public:
    explicit Service(QObject* parent = nullptr);
    ~Service() override;
    void StopWorker();
public slots:
    QVariantMap GetStatus();
    QVariantMap GetDiagnostics();
    QVariantList SavedGamePads();
    void RemoveGamePad(const QString& mac);
    void RenameGamePad(const QString& mac, const QString& name);
    void StartSession(const QString& interface, const QString& mode);
    void StartSessionWithCountry(const QString& interface, const QString& mode, const QString& regulatoryCountry);
    void StartSessionWithOptions(const QString& interface, const QString& mode, const QString& regulatoryCountry,
        bool periodicKeyframes);
    void Pair(const QString& interface, const QString& code, const QString& mode);
    void PairWithCountry(const QString& interface, const QString& code, const QString& mode, const QString& regulatoryCountry);
    void PairWithOptions(const QString& interface, const QString& code, const QString& mode,
        const QString& regulatoryCountry, bool periodicKeyframes);
    void StopSession();
    void PrepareSystem();
    void SubmitDesktopInput(const QByteArray& report);
    void SubmitDesktopText(const QString& text);
    void ScanNfc(uint timeoutMs);
    void WriteNfc(uint expectedGeneration, const QString& expectedPages, const QString& desiredPages);
    void CancelNfc();
private:
    using Completion = std::function<void(QString)>;
    std::vector<barista::api::GamePad> GamePads() const;
    void RenameGamePadRecord(const barista::api::RenameGamePadRequest& request);
    void RemoveGamePadRecord(const barista::api::RemoveGamePadRequest& request);
    void AuthorizeAsync(std::function<void(uint, const QString&, Completion)> operation);
    void Authorize(std::function<QString(uint, const QString&)> operation);
    void Prepare(bool controller, const QString& caller, Completion done);
    void RunSetup(const QString& program, const QStringList& args, Completion done);
    QString Start(const QString& interface, barista::api::SessionMode mode, const QString& code,
        const QString& regulatoryCountry, bool periodicKeyframes, uint uid, const QString& caller);
    barista::api::SessionStatus Status(bool ownedByCaller) const;
    void Poll();
    void ParseStatus();
    bool NfcCallAllowed();
    void SendWorkerCommand(const QByteArray& command, const QDBusMessage& request);
    void ResetNfc();
    void ProcessWorkerOutput();
    void StartSupportRun(const QString& operation, const QString& mode = {});
    void RecordDiagnostic(const QString& code, const QString& component = "service", const QString& detail = {});
    void RecordEngineDetail(const QByteArray& raw);
    void ReleaseWifi();
    void CloseSupportRun();
    QString BuildSupportReport() const;
    QStringList SupportLogFiles() const;
    void PruneSupportLogs();
    barista::IwdHandoff m_iwd{QDBusConnection::systemBus()};
    QProcess m_worker;
    QLocalSocket m_statusSocket;
    QTimer m_poll, m_inputTimer, m_statusTimeout;
    QByteArray m_response;
    QString m_owner, m_interface, m_endpoint, m_error, m_phase = "idle";
    barista::api::PairingStep m_pairingStep = barista::api::PairingStep::None;
    QString m_errorCode, m_sessionId, m_runLogName;
    QString m_latestMediaTiming, m_latestTransportStats;
    QStringList m_diagnosticEvents;
    QByteArray m_workerOutput;
    QFile m_runLog, m_pairingLog;
    int m_pairingCycle = 0;
    qint64 m_lastMediaTimingLog = 0, m_lastTransportStatsLog = 0;
    std::optional<barista::api::SessionMode> m_mode;
    uint m_uid = 0;
    bool m_authorizing = false, m_connected = false, m_stopping = false, m_batteryAvailable = false;
    int m_battery = 0;
    barista::api::NfcScanStatus m_nfc;
    bool m_nfcWriteSupported = false;
    std::unique_ptr<barista::GamePad> m_input;
    barista::UinputOutput m_controller;
    barista::ControllerState m_desktopState{};
    std::chrono::steady_clock::time_point m_desktopReceived{};
};
