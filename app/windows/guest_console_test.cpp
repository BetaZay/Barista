#include "guest_console.h"
#include "guest_session.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <windows.h>
#include <aclapi.h>
#include <iostream>
#include <stdexcept>

using barista::windows::GuestConsole;
namespace
{
void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
void Write(HANDLE pipe, const QByteArray& data)
{
    DWORD written = 0;
    Check(WriteFile(pipe, data.constData(), static_cast<DWORD>(data.size()), &written, nullptr) &&
          written == static_cast<DWORD>(data.size()), "write fake console");
}
void WaitFor(const QString& log, const QByteArray& event)
{
    QElapsedTimer timeout;
    timeout.start();
    while (!Read(log).contains(event) && timeout.elapsed() < 3000) QThread::msleep(10);
    Check(Read(log).contains(event), "missing serial event");
}

int FakeQemu(const QStringList& args)
{
    const auto serial = args.value(args.indexOf("-serial") + 1);
    const bool heartbeat = args.contains("name=opt/barista/kernel-trace,string=1");
    const auto first = QDir(qEnvironmentVariable("BARISTA_SERIAL_FIXTURE")).filePath("first-attempt");
    if (serial.startsWith("file:") && heartbeat)
    {
        QFile marker(first);
        if (!marker.open(QIODevice::WriteOnly)) return 1;
        std::cerr << "open " << serial.mid(5).toStdString() << " failed\n";
        return 1;
    }
    if (serial != "null" || heartbeat || !QFileInfo::exists(first)) return 2;
    std::cout << "{\"version\":1,\"ready\":true}" << std::endl;
    std::string line;
    return std::getline(std::cin, line) && line.find("Shutdown") != std::string::npos ? 0 : 3;
}

void CheckLaunchFallback()
{
    QTemporaryDir temp;
    Check(temp.isValid() && QDir().mkpath(temp.filePath("bin")) && QDir().mkpath(temp.filePath("runtime/qemu")),
          "fixture runtime");
    const auto app = temp.filePath("bin/host-fixture.exe");
    const auto self = QCoreApplication::applicationFilePath();
    Check(QFile::copy(self, app) && QFile::copy(self, temp.filePath("runtime/qemu/qemu-system-x86_64.exe")),
          "copy isolated fixtures");
    for (const auto& name : {"runtime/guest.qcow2", "capture-kernel"})
    {
        QFile marker(temp.filePath(name));
        Check(marker.open(QIODevice::WriteOnly), "create fixture file");
    }
    QProcess child;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("BARISTA_SERIAL_FIXTURE", temp.path());
    child.setProcessEnvironment(env);
    child.start(app, {"--exercise-fallback"});
    Check(child.waitForFinished(10000) && child.exitCode() == 0, "chardev failure blocked normal boot");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().contains("-drive")) return FakeQemu(app.arguments());
    if (app.arguments().contains("--exercise-fallback"))
    {
        std::atomic_bool stopping = false;
        barista::windows::GuestSession session(stopping);
        QString error;
        return session.start({}, QDir(qEnvironmentVariable("BARISTA_SERIAL_FIXTURE")).filePath("state.raw"), error) ? 0 : 1;
    }
    try
    {
        QTemporaryDir profile;
        Check(profile.isValid(), "temporary profile");
        GuestConsole console;
        Check(console.start(profile.path()) == "null", "diagnostics must be opt-in");
        const auto dir = profile.filePath("kernel-diagnostics");
        const auto log = dir + "/kernel.log";
        Check(!QFileInfo::exists(dir), "disabled capture created files");
        QFile marker(profile.filePath("capture-kernel"));
        Check(marker.open(QIODevice::WriteOnly), "marker");
        marker.close();
        const auto serial = console.start(profile.path());
        Check(serial.startsWith("file:"), "private serial backend");
        const auto pipeName = serial.mid(5).toStdWString();
        Check(CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                          OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE, "console allowed guest input");
        // Match the Windows QEMU file chardev's exact CreateFile flags.
        HANDLE pipe = CreateFileW(pipeName.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(pipe != INVALID_HANDLE_VALUE, "connect QEMU-style writer");
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        PACL acl = nullptr;
        const auto filename = QDir::toNativeSeparators(dir).toStdWString();
        Check(GetNamedSecurityInfoW(filename.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            nullptr, nullptr, &acl, nullptr, &descriptor) == ERROR_SUCCESS, "read diagnostic ACL");
        SECURITY_DESCRIPTOR_CONTROL control{};
        DWORD revision = 0;
        const bool protectedAcl = acl && GetSecurityDescriptorControl(descriptor, &control, &revision) &&
            (control & SE_DACL_PROTECTED);
        LocalFree(descriptor);
        Check(protectedAcl, "diagnostic directory must have a protected ACL");
        Write(pipe, "Password: fixture-secret\n[  1.000000] Command line: token=fixture-secret\n"
              "[  1.001000] printk: console [ttyS0] enabled\n[  1.002000] rtw88_usb error token=fixture-secret\n"
              "[  1.003000] BUG: fixture-secret\n[  1.004000] Call Trace:\n[  1.005000]  rtw_usb_tx+0x2/0x10 [rtw_usb]\n");
        Write(pipe, "[  2.000000] " + QByteArray(4000, 'x') + "BUG: fixture-secret\n[  3.000000] Kernel ");
        Write(pipe, "panic - fixture-secret\n");
        Write(pipe, "BARISTA_HEARTBEAT 1234 fixture-secret\nBARISTA_HEARTBEAT -2\n"
              "BARISTA_HEARTBEAT 12345678901234567890\nBARISTA_HEARTBEAT 45678\r\n");
        Write(pipe, "BARISTA_PORT usb 1 1 0 1 2 3 fixture-secret\nBARISTA_PORT fixture-secret 0 1 0 1 2 3\n"
              "BARISTA_PORT media 1 2 0 1 2 3\nBARISTA_PORT usb 1 1 0 0 111111111111111111111 3\n"
              "BARISTA_PORT usb 1 1 1 13 0 1\r\nBARISTA_PORT media 1 1 0 2 4321000000 0\n"
              "BARISTA_PORT control 1 0 0 42 18 0\n");
        WaitFor(log, "Z port=control guest=1 host=0 full=0 tx=42 rx=18 discarded=0");
        WaitFor(log, "Z heartbeat guest_uptime_ms=45678");
        WaitFor(log, "[3.000000] kernel panic");
        const auto first = Read(log);
        Check(first.contains("ttyS0 enabled") && first.contains("wireless or USB driver error") &&
              first.contains("kernel fault") && first.contains("call trace") &&
              first.contains("stack rtw_usb_tx+0x2/0x10 [rtw_usb]") &&
              first.count("heartbeat guest_uptime_ms=") == 1 &&
              first.count("Z port=") == 3 &&
              first.contains("port=usb guest=1 host=1 full=1 tx=13 rx=0 discarded=1") &&
              first.contains("port=media guest=1 host=1 full=0 tx=2 rx=4321000000 discarded=0") &&
              !first.contains("fixture-secret"), "kernel field allowlist");

        Write(pipe, QByteArray("[  4.000000] BUG: fixture-secret\n").repeated(3500));
        Write(pipe, "[  5.000000] RIP: 0010:rtw_usb_tx+0x2/0x10\n");
        WaitFor(log, "[5.000000] stack rtw_usb_tx");
        Check(QFileInfo(log + ".1").size() > 0 && QFileInfo(log + ".1").size() <= GuestConsole::FileLimit &&
              QFileInfo(log).size() <= GuestConsole::FileLimit && !Read(log).contains("fixture-secret"),
              "capture must rotate within the two-file cap");
        // A locked archive prevents rotation. The reader must still drain
        // the pipe, even as the guest writes several pipe buffers.
        const auto archiveName = QDir::toNativeSeparators(log + ".1").toStdWString();
        HANDLE archive = CreateFileW(archiveName.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(archive != INVALID_HANDLE_VALUE, "lock archive");
        Write(pipe, QByteArray("[  6.000000] BUG: overflow\n").repeated(12000));
        CloseHandle(pipe);
        console.stop();
        CloseHandle(archive);
        Check(QFileInfo(log).size() <= GuestConsole::FileLimit, "failed rotation exceeded limit");
        Check(QFile::remove(log) && QDir().mkdir(log) && console.start(profile.path()) == "null",
              "unavailable sink must leave serial disabled");
        CheckLaunchFallback();
        std::cout << "Protected guest serial diagnostics passed\n";
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
