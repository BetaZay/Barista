#include "guest_session.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTcpServer>
#include <QUuid>
#include <QtEndian>
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <vector>

namespace barista::windows
{
GuestSession::~GuestSession() { close(); }

QJsonObject GuestSession::appHook() const
{
    return {{"port", m_mediaPort}, {"token", QString::fromLatin1(m_mediaToken)}};
}

void GuestSession::resolveAppHookClient(QJsonObject& status, const QString& ownerSid) const
{
    if (!status.value("appConnected").toBool()) return;
    // The Linux engine sees the relay's process. The peer of the loopback
    // media connection identifies the desktop client for display only.
    status["appName"] = QStringLiteral("Windows AppHook");
    status["appPid"] = 0;
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != ERROR_INSUFFICIENT_BUFFER)
        return;
    std::vector<DWORD> storage((size + sizeof(DWORD) - 1) / sizeof(DWORD));
    auto* table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(storage.data());
    if (GetExtendedTcpTable(table, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != NO_ERROR) return;
    const auto loopback = qToBigEndian<quint32>(INADDR_LOOPBACK);
    const auto port = qToBigEndian(m_mediaPort);
    DWORD pid = 0;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        if (row.dwState != MIB_TCP_STATE_ESTAB || row.dwLocalAddr != loopback ||
            row.dwRemoteAddr != loopback || row.dwRemotePort != port) continue;
        if (pid) return; // A queued second connection makes attribution ambiguous.
        pid = row.dwOwningPid;
    }
    if (!pid) return;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return;
    const auto closeProcess = qScopeGuard([&] { CloseHandle(process); });
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return;
    const auto closeToken = qScopeGuard([&] { CloseHandle(token); });
    alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD bytes = 0;
    if (!GetTokenInformation(token, TokenUser, user, sizeof(user), &bytes)) return;
    PSID owner = nullptr;
    if (!ConvertStringSidToSidW(reinterpret_cast<LPCWSTR>(ownerSid.utf16()), &owner)) return;
    const auto freeOwner = qScopeGuard([&] { LocalFree(owner); });
    if (!EqualSid(owner, reinterpret_cast<const TOKEN_USER*>(user)->User.Sid)) return;
    std::wstring path(32768, L'\0');
    DWORD chars = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &chars)) return;
    status["appName"] = QFileInfo(QString::fromWCharArray(path.data(), chars)).fileName();
    status["appPid"] = static_cast<qint64>(pid);
}

bool GuestSession::receive(QJsonObject& reply, int timeoutMs, QString& error)
{
    QDeadlineTimer deadline(timeoutMs);
    QByteArray diagnostic;
    while (!deadline.hasExpired() && !m_stopping.load())
    {
        diagnostic = (diagnostic + m_process.readAllStandardError()).right(1200);
        if (m_process.bytesAvailable() > 65536) break;
        if (m_process.canReadLine())
        {
            const auto line = m_process.readLine(65537).trimmed();
            if (!line.startsWith('{')) continue; // WHPX startup notices
            reply = QJsonDocument::fromJson(line).object();
            if (reply.value("version").toInt() == 1) return true;
            break;
        }
        if (!running()) break;
        m_process.waitForReadyRead(250);
    }
    error = QStringLiteral("The Linux guest did not return a valid reply.");
    if (!diagnostic.trimmed().isEmpty()) error += " " + QString::fromLocal8Bit(diagnostic.trimmed());
    return false;
}

bool GuestSession::start(const QString& busId, const QString& stateFile, QString& error)
{
    const QDir runtime(QCoreApplication::applicationDirPath() + "/../runtime");
    const QString exe = runtime.absoluteFilePath("qemu/qemu-system-x86_64.exe");
    const QString base = runtime.absoluteFilePath("guest.qcow2");
    if (!QFileInfo(base).isFile() || !QFileInfo(exe).isFile())
    {
        error = "Guest disk unavailable. Install the offline Barista package.";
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
            error = "Could not reserve the local AppHook endpoint.";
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
    m_process.start(exe, args);
    if (!m_process.waitForStarted(10000)) { error = m_process.errorString(); close(); return false; }
    HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(m_process.processId()));
    const bool assigned = child && AssignProcessToJobObject(m_job, child);
    if (child) CloseHandle(child);
    if (!assigned) { error = "Could not supervise the Linux guest."; close(); return false; }
    QJsonObject hello;
    if (receive(hello, 120000, error) && hello.value("ready").toBool()) return true;
    if (error.isEmpty()) error = hello.value("error").toString("Linux guest control failed to initialize.");
    close();
    return false;
}

bool GuestSession::call(QJsonObject request, QJsonValue& result, QString& error)
{
    const auto id = QUuid::createUuid().toString(QUuid::Id128);
    request.insert("version", 1);
    request.insert("id", id);
    const auto line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    QJsonObject reply;
    if (!running() || m_process.write(line) != line.size() ||
        (m_process.bytesToWrite() && !m_process.waitForBytesWritten(5000)) ||
        !receive(reply, 150000, error) || reply.value("id").toString() != id)
    {
        if (error.isEmpty()) error = "Lost the Linux guest control connection.";
        return false;
    }
    if (!reply.value("ok").toBool()) { error = reply.value("error").toString("Guest request failed."); return false; }
    result = reply.value("result");
    return true;
}

void GuestSession::close()
{
    if (running())
    {
        // On service shutdown the cancellation flag is set. Send the request
        // without depending on a reply, then allow guest filesystems to flush.
        QJsonObject req{{"version",1},{"method","Shutdown"},{"id",QUuid::createUuid().toString(QUuid::Id128)}};
        m_process.write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
        if (m_process.bytesToWrite()) m_process.waitForBytesWritten(1000);
        if (!m_process.waitForFinished(20000)) { m_process.kill(); m_process.waitForFinished(5000); }
    }
    if (m_job) CloseHandle(m_job);
    m_job = nullptr;
    m_mediaPort = 0;
    m_mediaToken.clear();
}
}
