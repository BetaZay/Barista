#include "guest_status.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>

namespace barista::windows
{
bool ReadGuestStatus(const QString& imagePath, const QString& qemuPath, QString& result)
{
    const QFileInfo image(imagePath);
    if (!image.isFile())
    {
        result = QStringLiteral("Guest disk unavailable. Use the offline bundle or supply --guest-image PATH.");
        return false;
    }
    QString executable = qemuPath;
    if (executable.isEmpty())
    {
        executable = QCoreApplication::applicationDirPath() + "/../runtime/qemu/qemu-system-x86_64.exe";
        if (!QFileInfo::exists(executable))
            executable = qEnvironmentVariable("ProgramFiles") + "/qemu/qemu-system-x86_64.exe";
    }
    if (!QFileInfo(executable).isAbsolute() || !QFileInfo(executable).isFile())
    {
        result = QStringLiteral("Supply the absolute path to qemu-system-x86_64.exe with --qemu.");
        return false;
    }
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    QProcess guest;
    guest.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    guest.start(executable, {"-accel", "whpx", "-m", "3072", "-smp", "2", "-display", "none",
        "-no-reboot", "-monitor", "none", "-nic", "none", "-serial", "null", "-serial", "null",
        "-drive", "if=virtio,format=qcow2,snapshot=on,file=" + image.absoluteFilePath().replace(",", ",,"),
        "-chardev", "stdio,id=status,signal=off", "-device", "virtio-serial-pci",
        "-device", "virtserialport,chardev=status,name=org.barista.status.1"});
    if (!guest.waitForStarted())
    {
        result = guest.errorString();
        return false;
    }

    QDeadlineTimer deadline(120000);
    bool requested = false;
    bool received = false;
    result = QStringLiteral("The guest stopped before returning a valid status.");
    while (!deadline.hasExpired())
    {
        if (guest.bytesAvailable() > 8192)
        {
            result = QStringLiteral("Guest status message exceeds the protocol limit.");
            break;
        }
        if (guest.canReadLine())
        {
            const auto line = guest.readLine(8193).trimmed();
            // Some QEMU builds write accelerator notices to stdout before boot.
            if (!requested && !line.startsWith('{')) continue;
            const auto message = QJsonDocument::fromJson(line).object();
            if (message.value("version").toInt() != 1) break;
            if (!requested && message.value("ready").toBool())
            {
                const QJsonObject request{{"version", 1}, {"method", "GetStatus"}, {"id", nonce}};
                const auto wire = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
                if (guest.write(wire) != wire.size() || !guest.waitForBytesWritten(5000)) break;
                requested = true;
                continue;
            }
            if (requested && message.value("id").toString() == nonce &&
                message.value("apiVersion").isDouble() && message.value("serviceVersion").isString() &&
                message.value("phase").isString() && message.value("running").isBool() &&
                message.value("connected").isBool())
            {
                auto status = message;
                status.remove("id");
                status.remove("version");
                result = QString::fromUtf8(QJsonDocument(status).toJson(QJsonDocument::Compact));
                received = true;
            }
            break;
        }
        if (guest.state() == QProcess::NotRunning) break;
        guest.waitForReadyRead(1000);
    }
    if (deadline.hasExpired()) result = QStringLiteral("Timed out waiting for the offline guest status.");
    if (received && guest.waitForFinished(30000) && guest.exitStatus() == QProcess::NormalExit &&
        guest.exitCode() == 0) return true;
    if (received) result = QStringLiteral("Received guest status, but the guest did not shut down cleanly.");
    if (guest.state() != QProcess::NotRunning)
    {
        guest.kill();
        guest.waitForFinished();
    }
    return false;
}
}
