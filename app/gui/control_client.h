#pragma once
#include "api/types.h"
#include <QObject>
#include <QStringList>
#include <QVariantList>
class QProcess;

// Transport seam: the widget layer has no D-Bus, polkit, uinput or Unix headers.
class ControlClient : public QObject {
    Q_OBJECT
public:
    explicit ControlClient(QObject* parent = nullptr) : QObject(parent) {}
    ~ControlClient() override;
    void Refresh();
    void Start(const barista::api::StartSessionRequest& request);
    void Pair(const barista::api::PairRequest& request);
    void Stop();
    void SubmitDesktopInput(const QByteArray& report);
    void SubmitDesktopText(const QString& text);
    void Prepare();
    void Retry();
    void RefreshGamePads();
    void RefreshDiagnostics();
    void RenameGamePad(const barista::api::RenameGamePadRequest& request);
    void RemoveGamePad(const barista::api::RemoveGamePadRequest& request);
    void ScanNfc(uint timeoutMs = 15000);
    void CancelNfc();
#ifdef Q_OS_WIN
    void CheckUpdateIdle(quint64 request);
#endif
signals:
    void Status(const barista::api::SessionStatus& status);
    void GamePads(const std::vector<barista::api::GamePad>& gamePads);
    void Error(const QString& message);
    void NfcError(const QString& message); // a scan request was refused; the session is unaffected
    void Pending(bool pending);
#ifdef Q_OS_WIN
    void UpdateIdleChecked(quint64 request, const QString& error);
    void RadioSetupProgress(const QString& stage);
#endif
    void Stopped(bool success);
    void Diagnostics(const QString& report, const QString& directory, const QStringList& files, const QString& sessionId);
private:
    void Call(const QString& method, const QVariantList& arguments = {});
    bool m_pollPending = false, m_operationPending = false, m_desktopInputPending = false;
#ifdef Q_OS_WIN
    bool m_gamePadsPending = false;
    QProcess* m_radioLease = nullptr;
#endif
    bool m_stopAfterOperation = false;
    qint64 m_nextRetry = 0;
};
