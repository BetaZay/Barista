#include "guest_session.h"
#include "guest_image.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QUuid>
#include <windows.h>

namespace barista::windows
{
GuestSession::~GuestSession() { close(); }

QJsonObject GuestSession::mediaSession(quint32 pipeClientPid)
{
    m_mediaClients.remember(pipeClientPid);
    return {{"port", m_mediaPort}, {"token", QString::fromLatin1(m_mediaToken)}};
}

bool GuestSession::start(const QString& busId, const QString& stateFile, QString& error)
{
    const QDir runtime(QCoreApplication::applicationDirPath() + "/../runtime");
    const QString exe = runtime.absoluteFilePath("qemu/qemu-system-x86_64.exe");
    const auto image = FindGuestImage(runtime);
    const QString base = image.path;
    if (!image.present() || !QFileInfo(exe).isFile())
    {
        error = "Guest disk unavailable. " + (image.present() ? QString("Repair the Barista QEMU runtime.") : image.unavailableMessage());
        return false;
    }
    constexpr qint64 stateBytes = 64 * 1024 * 1024;
    if (!QFileInfo::exists(stateFile))
    {
        QSaveFile disk(stateFile);
        if (!QDir().mkpath(QFileInfo(stateFile).absolutePath()) ||
            !disk.open(QIODevice::WriteOnly) || !disk.resize(stateBytes) || !disk.commit())
        {
            error = "Cannot create the persistent GamePad pairing disk.";
            return false;
        }
    }
    if (QFileInfo(stateFile).size() != stateBytes)
    {
        error = "The persistent GamePad pairing disk has an unexpected size.";
        return false;
    }
    QStringList args{"-L", runtime.absoluteFilePath("qemu/share"), "-accel","whpx","-m","3072","-smp","2",
        "-display","none","-no-reboot","-monitor","none","-nic","none","-serial","null","-serial","null",
        "-drive","if=none,id=os,format=qcow2,snapshot=on,file=" + QString(base).replace(",",",,"),
        "-device","virtio-blk-pci,drive=os,bootindex=1",
        "-drive","if=none,id=state,format=raw,file=" + QString(stateFile).replace(",",",,"),
        "-device","virtio-blk-pci,drive=state,serial=barista-state",
        "-fw_cfg","name=opt/barista/control,string=1",
        "-chardev","stdio,id=control,signal=off","-device","virtio-serial-pci",
        "-device","virtserialport,chardev=control,name=org.barista.control.1"};
    if (!busId.isEmpty())
    {
        QTcpServer reservation;
        if (!reservation.listen(QHostAddress::LocalHost, 0))
        {
            error = "Could not reserve the local media connection endpoint.";
            return false;
        }
        m_mediaPort = reservation.serverPort();
        QByteArray secret(32, Qt::Uninitialized);
        for (int i = 0; i < secret.size(); i += 4)
        {
            const quint32 word = QRandomGenerator::system()->generate();
            memcpy(secret.data() + i, &word, sizeof(word));
        }
        m_mediaToken = secret.toHex();
        args << "-fw_cfg" << "name=opt/barista/busid,string=" + busId
             << "-chardev" << "socket,id=usb,host=127.0.0.1,port=3240,nodelay=on"
             << "-device" << "virtserialport,chardev=usb,name=org.barista.usb.1"
             << "-fw_cfg" << "name=opt/barista/media-token,string=" + QString::fromLatin1(m_mediaToken)
             << "-chardev" << QString("socket,id=media,host=127.0.0.1,port=%1,server=on,wait=off,nodelay=on").arg(m_mediaPort)
             << "-device" << "virtserialport,chardev=media,name=org.barista.media.1";
    }
    m_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!m_job || !SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    {
        error = "Cannot supervise the Windows hypervisor process.";
        close();
        return false;
    }
    const auto serialIndex = args.indexOf("-serial") + 1;
    args[serialIndex] = m_console.start(QFileInfo(stateFile).absolutePath());
    if (args[serialIndex] != "null")
        args << "-fw_cfg" << "name=opt/barista/kernel-trace,string=1";
    for (;;)
    {
        m_process.start(exe, args);
        if (!m_process.waitForStarted(10000)) { error = m_process.errorString(); close(); return false; }
        HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(m_process.processId()));
        const bool assigned = child && AssignProcessToJobObject(m_job, child);
        if (child) CloseHandle(child);
        if (!assigned && (args[serialIndex] == "null" || (running() && !m_process.waitForFinished(100))))
        { error = "Could not supervise the Linux guest."; close(); return false; }
        QJsonObject hello;
        const auto reply = ReceiveGuestReply(m_process, {}, 120000, m_stopping, hello, error);
        if (assigned && reply == GuestReply::Ok && hello.value("ready").toBool()) return true;
        // A QEMU chardev-open error happens before the VM starts. Boot normally
        // if this QEMU build cannot attach its optional serial sink.
        if (args[serialIndex] != "null" && reply == GuestReply::Disconnected && !running() &&
            error.contains(args[serialIndex].mid(5), Qt::CaseInsensitive))
        {
            m_console.stop();
            args[serialIndex] = "null";
            args.removeLast(); // kernel-trace fw_cfg value and switch
            args.removeLast();
            error.clear();
            continue;
        }
        if (error.isEmpty()) error = hello.value("error").toString("Linux guest control failed to initialize.");
        close();
        return false;
    }
}

GuestReply GuestSession::call(QJsonObject request, QJsonValue& result, QString& error)
{
    if (!m_controlError.isEmpty()) { error = m_controlError; return GuestReply::Disconnected; }
    if (!running()) { error = "The Linux guest process has exited."; return GuestReply::Disconnected; }
    const auto id = QUuid::createUuid().toString(QUuid::Id128);
    request.insert("version", 1);
    request.insert("id", id);
    const auto line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    if (m_process.write(line) != line.size() ||
        (m_process.bytesToWrite() && !m_process.waitForBytesWritten(5000)))
    {
        m_controlError = error = "Cannot write to the Linux guest control connection.";
        return GuestReply::Disconnected;
    }
    // Native GetStatus can issue two consecutive 15-second D-Bus queries.
    const auto method = request.value("method").toString();
    const int timeout = method == "GetStatus" ? 35000 :
        (method == "GetMediaTiming" || method == "SavedGamePads" ||
         method == "ScanNfc" || method == "CancelNfc" || method == "WriteNfc") ? 20000 : 150000;
    QJsonObject reply;
    const auto outcome = ReceiveGuestReply(m_process, id, timeout, m_stopping, reply, error);
    if (outcome == GuestReply::Disconnected || outcome == GuestReply::Invalid) m_controlError = error;
    if (outcome == GuestReply::Ok) result = reply.value("result");
    return outcome;
}

bool GuestSession::close(int timeoutMs, QString* error)
{
    bool cleanShutdown = false;
    if (error && !running()) *error = "The guest exited before receiving shutdown.";
    if (running())
    {
        // On service shutdown the cancellation flag is set. Send the request
        // without depending on a reply, then allow guest filesystems to flush.
        QJsonObject req{{"version",1},{"method","Shutdown"},{"id",QUuid::createUuid().toString(QUuid::Id128)}};
        m_process.write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
        if (m_process.bytesToWrite()) m_process.waitForBytesWritten(1000);
        QDeadlineTimer deadline(timeoutMs);
        while (running() && !deadline.hasExpired())
        {
            // Keep service stop within its SCM wait hint even during setup.
            if (m_stopping && deadline.remainingTime() > 20000) deadline.setRemainingTime(20000);
            m_process.waitForFinished(500);
        }
        if (running())
        {
            if (error) *error = "Timed out while waiting for Linux to power off.";
            m_process.kill();
            m_process.waitForFinished(5000);
        }
        else
        {
            cleanShutdown = m_process.exitStatus() == QProcess::NormalExit && m_process.exitCode() == 0;
            if (error && !cleanShutdown)
                *error = QStringLiteral("QEMU exited with code %1. %2").arg(m_process.exitCode()).arg(
                    QString::fromLocal8Bit(m_process.readAllStandardError().right(512)).trimmed());
        }
    }
    if (m_job) CloseHandle(m_job);
    m_console.stop();
    m_job = nullptr;
    m_mediaPort = 0;
    m_controlError.clear();
    m_mediaToken.clear();
    m_mediaClients = {};
    return cleanShutdown;
}
}
