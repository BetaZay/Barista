#include "guest_status.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>
#include <windows.h>
#include <memory>

namespace barista::windows
{
bool ReadGuestStatus(const QString& imagePath, const QString& qemuPath, QString& result,
    const std::atomic_bool* stopping)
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
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle job(nullptr, CloseHandle);
    if (stopping)
    {
        job.reset(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        {
            result = QStringLiteral("Cannot create a Windows job to supervise the guest.");
            return false;
        }
    }
    guest.start(executable, {"-L", QFileInfo(executable).absolutePath() + "/share",
        "-accel", "whpx", "-m", "3072", "-smp", "2", "-display", "none",
        "-no-reboot", "-monitor", "none", "-nic", "none", "-serial", "null", "-serial", "null",
        "-drive", "if=virtio,format=qcow2,snapshot=on,file=" + image.absoluteFilePath().replace(",", ",,"),
        "-chardev", "stdio,id=status,signal=off", "-device", "virtio-serial-pci",
        "-device", "virtserialport,chardev=status,name=org.barista.status.1"});
    if (!guest.waitForStarted())
    {
        result = guest.errorString();
        return false;
    }
    if (job)
    {
        Handle child(OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
            static_cast<DWORD>(guest.processId())), CloseHandle);
        if (!child || !AssignProcessToJobObject(job.get(), child.get()))
        {
            guest.kill();
            guest.waitForFinished();
            result = QStringLiteral("Cannot supervise the guest process from the Windows service.");
            return false;
        }
    }

    QDeadlineTimer deadline(120000);
    bool requested = false;
    bool received = false;
    QByteArray lastError;
    result = QStringLiteral("The guest stopped before returning a valid status.");
    while (!deadline.hasExpired())
    {
        lastError = (lastError + guest.readAllStandardError()).right(1024);
        if (stopping && stopping->load()) { result = QStringLiteral("Guest check stopped."); break; }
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
                if (guest.write(wire) != wire.size() ||
                    (guest.bytesToWrite() && !guest.waitForBytesWritten(5000))) break;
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
    QDeadlineTimer shutdown(90000);
    while (received && guest.state() != QProcess::NotRunning && !shutdown.hasExpired() &&
        !(stopping && stopping->load()))
        guest.waitForFinished(500);
    if (received && guest.state() == QProcess::NotRunning && guest.exitStatus() == QProcess::NormalExit &&
        guest.exitCode() == 0) return true;
    if (received) result = QStringLiteral("Received guest status, but the guest did not shut down cleanly.");
    if (guest.state() != QProcess::NotRunning)
    {
        guest.kill();
        guest.waitForFinished();
    }
    lastError = (lastError + guest.readAllStandardError()).right(1024).trimmed();
    if (!lastError.isEmpty()) result += '\n' + QString::fromLocal8Bit(lastError);
    return false;
}
}
