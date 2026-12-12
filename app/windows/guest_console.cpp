#include "guest_console.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUuid>
#include <windows.h>
#include <sddl.h>

namespace barista::windows
{
namespace
{
// Build events from known kernel fields. Never persist raw console text,
// command lines, userspace logs, register contents, or network identities.
QByteArray KernelEvent(const QByteArray& line)
{
    static const QRegularExpression heartbeat(R"(^BARISTA_HEARTBEAT (0|[1-9][0-9]{0,14})$)");
    const auto pulse = heartbeat.match(QString::fromLatin1(line));
    if (pulse.hasMatch())
        return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toLatin1() +
            " heartbeat guest_uptime_ms=" + pulse.captured(1).toLatin1() + '\n';
    static const QRegularExpression port(
        R"(^BARISTA_PORT (control|usb|media) ([01]) ([01]) ([01]) ([0-9]{1,20}) ([0-9]{1,20}) ([0-9]{1,20})$)");
    const auto sample = port.match(QString::fromLatin1(line));
    if (sample.hasMatch())
        return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toLatin1() +
            " port=" + sample.captured(1).toLatin1() + " guest=" + sample.captured(2).toLatin1() +
            " host=" + sample.captured(3).toLatin1() + " full=" + sample.captured(4).toLatin1() +
            " tx=" + sample.captured(5).toLatin1() + " rx=" + sample.captured(6).toLatin1() +
            " discarded=" + sample.captured(7).toLatin1() + '\n';
    static const QRegularExpression stamped(R"(^\[\s*([0-9]{1,12}\.[0-9]{3,9})\]\s+(.*)$)");
    const auto match = stamped.match(QString::fromLatin1(line));
    if (!match.hasMatch()) return {};
    const auto message = match.captured(2);
    QByteArray event;
    if (message.startsWith("Linux version ")) event = "kernel boot";
    else if (message.startsWith("printk: console [ttyS0] enabled")) event = "ttyS0 enabled";
    else if (message.startsWith("Kernel panic")) event = "kernel panic";
    else if (message.contains("soft lockup - CPU#")) event = "watchdog soft lockup";
    else if (message.contains("hard LOCKUP") || message.contains("hard lockup - CPU#")) event = "watchdog hard lockup";
    else if (message.contains("blocked for more than ") && message.startsWith("INFO: task ")) event = "hung task";
    else if (message.startsWith("rcu:") && message.contains("stall")) event = "RCU stall";
    else if (message.startsWith("BUG:") || message.startsWith("Oops:")) event = "kernel fault";
    else if (message.startsWith("WARNING: CPU:")) event = "kernel warning";
    else if (message == "Call Trace:" || message == "Call trace:") event = "call trace";
    else if ((message.startsWith("rtw_") || message.startsWith("rtw88") || message.startsWith("vhci_hcd") ||
              message.startsWith("usbip")) && (message.contains("fail", Qt::CaseInsensitive) ||
              message.contains("error", Qt::CaseInsensitive) || message.contains("timeout", Qt::CaseInsensitive) ||
              message.contains("disconnect", Qt::CaseInsensitive))) event = "wireless or USB driver error";
    else
    {
        static const QRegularExpression symbol(
            R"(^(?:RIP: [0-9a-fA-F]{4}:|\??\s*)([A-Za-z_][A-Za-z0-9_.]{0,100}\+0x[0-9a-f]{1,8}/0x[0-9a-f]{1,8})(?:\s+\[([A-Za-z_][A-Za-z0-9_]{0,48})\])?$)");
        const auto frame = symbol.match(message.trimmed());
        if (!frame.hasMatch()) return {};
        event = "stack " + frame.captured(1).toLatin1();
        if (!frame.captured(2).isEmpty()) event += " [" + frame.captured(2).toLatin1() + ']';
    }
    return '[' + match.captured(1).toLatin1() + "] " + event + '\n';
}

bool ReparsePoint(const QString& path)
{
    const DWORD attr = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

void Drain(HANDLE pipe, const QString& path, const std::atomic_bool& stop)
{
    const QString previous = path + ".1";
    QFile file(path);
    bool writable = file.open(QIODevice::WriteOnly | QIODevice::Append);
    auto record = [&](const QByteArray& event) {
        if (!writable) return;
        if (file.size() + event.size() > GuestConsole::FileLimit)
        {
            file.close();
            // If rotation fails, drain and discard instead of growing the file.
            writable = (!QFile::exists(previous) || QFile::remove(previous)) &&
                file.rename(previous);
            file.setFileName(path);
            writable = writable && file.open(QIODevice::WriteOnly | QIODevice::Truncate);
        }
        if (writable) writable = file.write(event) == event.size() && file.flush();
    };
    record("Host UTC " + QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toLatin1() + " serial capture started\n");
    QByteArray line;
    bool oversized = false;
    char bytes[8192];
    unsigned finalReads = 0;
    while (!stop.load() || finalReads++ < 8)
    {
        DWORD count = 0;
        if (!ReadFile(pipe, bytes, sizeof(bytes), &count, nullptr) || !count)
        {
            if (stop.load() || GetLastError() == ERROR_BROKEN_PIPE) break;
            Sleep(25);
            continue;
        }
        for (DWORD i = 0; i < count; ++i)
        {
            if (bytes[i] == '\n')
            {
                if (!oversized) {
                    const auto event = KernelEvent(line);
                    if (!event.isEmpty()) record(event);
                }
                line.clear();
                oversized = false;
            }
            else if (bytes[i] != '\r' && !oversized)
            {
                if (line.size() == 2048) oversized = true;
                else line += bytes[i];
            }
        }
    }
}
}

GuestConsole::~GuestConsole() { stop(); }

QString GuestConsole::start(const QString& profile)
{
    stop();
    const QString marker = QDir(profile).filePath("capture-kernel");
    if (!QFileInfo(marker).isFile() || ReparsePoint(marker)) return "null";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GA;;;LS)(A;OICI;GA;;;OW)",
        SDDL_REVISION_1, &descriptor, nullptr)) return "null";
    SECURITY_ATTRIBUTES access{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const QString dir = QDir(profile).filePath("kernel-diagnostics");
    const bool directoryReady = CreateDirectoryW(reinterpret_cast<LPCWSTR>(dir.utf16()), &access) ||
        GetLastError() == ERROR_ALREADY_EXISTS;
    const QString path = QDir(dir).filePath("kernel.log");
    const QString pipePath = "\\\\.\\pipe\\Barista.Kernel." + QUuid::createUuid().toString(QUuid::Id128);
    HANDLE pipe = INVALID_HANDLE_VALUE;
    QFile file(path);
    if (directoryReady && !ReparsePoint(dir) && !ReparsePoint(path) && !ReparsePoint(path + ".1") &&
        file.open(QIODevice::WriteOnly | QIODevice::Append) && file.size() <= FileLimit)
        pipe = CreateNamedPipeW(reinterpret_cast<LPCWSTR>(pipePath.utf16()),
            PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, 0, 65536, 0, &access);
    LocalFree(descriptor);
    if (pipe == INVALID_HANDLE_VALUE) return "null";
    file.close();
    try
    {
        m_stop = std::make_shared<std::atomic_bool>(false);
        m_reader = std::thread([pipe, path, stop = m_stop] { Drain(pipe, path, *stop); CloseHandle(pipe); });
    }
    catch (const std::exception&) { CloseHandle(pipe); return "null"; }
    return "file:" + pipePath;
}

void GuestConsole::stop()
{
    if (!m_reader.joinable()) return;
    m_stop->store(true);
    // Disk errors or an unresponsive volume must not hold up service shutdown.
    if (WaitForSingleObject(m_reader.native_handle(), 1000) == WAIT_OBJECT_0) m_reader.join();
    else m_reader.detach();
    m_stop.reset();
}
}
