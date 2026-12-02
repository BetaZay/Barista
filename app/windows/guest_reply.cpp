#include "guest_reply.h"
#include <QDeadlineTimer>
#include <QJsonDocument>

namespace barista::windows
{
GuestReply ReceiveGuestReply(QProcess& process, const QString& expectedId, int timeoutMs,
                             const std::atomic_bool& stopping, QJsonObject& reply, QString& error)
{
    constexpr qint64 limit = 65536;
    QDeadlineTimer deadline(timeoutMs);
    QByteArray diagnostic;
    while (!deadline.hasExpired() && !stopping)
    {
        diagnostic = (diagnostic + process.readAllStandardError()).right(1200);
        if (process.canReadLine())
        {
            const auto line = process.readLine(limit + 1);
            if (!line.endsWith('\n')) break;
            if (expectedId.isEmpty() && !line.startsWith('{')) continue; // WHPX notices before the hello.
            const auto message = QJsonDocument::fromJson(line).object();
            if (message.value("version").toInt() != 1) break;
            if (!expectedId.isEmpty())
            {
                const auto id = message.value("id").toString();
                if (id.isEmpty() || !message.value("ok").isBool()) break;
                if (id != expectedId) continue; // A delayed reply must not satisfy a later request.
                if (!message.value("ok").toBool())
                {
                    error = message.value("error").toString("The guest rejected the request.");
                    return GuestReply::Rejected;
                }
            }
            reply = message;
            return GuestReply::Ok;
        }
        if (process.bytesAvailable() >= limit) break;
        if (process.state() == QProcess::NotRunning || process.error() == QProcess::ReadError)
        {
            error = "The Linux guest control connection closed.";
            if (!diagnostic.trimmed().isEmpty()) error += " " + QString::fromLocal8Bit(diagnostic.trimmed());
            return GuestReply::Disconnected;
        }
        process.waitForReadyRead(static_cast<int>(qMin<qint64>(250, deadline.remainingTime())));
    }
    if (stopping) { error = "The Windows service is stopping."; return GuestReply::Cancelled; }
    if (deadline.hasExpired()) { error = "Timed out waiting for the Linux guest reply."; return GuestReply::Timeout; }
    error = "The Linux guest returned an invalid control message.";
    return GuestReply::Invalid;
}
}
