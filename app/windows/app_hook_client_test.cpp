#include "app_hook_clients.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <windows.h>
#include <winternl.h>
#include <iostream>

using barista::windows::AppHookClients;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 2)
    {
        // Reproduce a desktop client whose process information the service
        // cannot query. The parent already holds its QProcess launch handle.
        ACL acl{};
        SECURITY_DESCRIPTOR descriptor{};
        if (!InitializeAcl(&acl, sizeof(acl), ACL_REVISION) ||
            !InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorDacl(&descriptor, TRUE, &acl, FALSE) ||
            !SetKernelObjectSecurity(GetCurrentProcess(), DACL_SECURITY_INFORMATION, &descriptor)) return 1;
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, app.arguments().at(1).toUShort());
        if (!socket.waitForConnected(2000)) return 1;
        std::string line;
        std::getline(std::cin, line);
        return 0;
    }

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost)) return 1;
    QProcess child;
    child.start(app.applicationFilePath(), {QString::number(server.serverPort())});
    if (!child.waitForStarted() || !server.waitForNewConnection(3000)) return 1;
    const auto pid = static_cast<quint32>(child.processId());
    // Elevated CI runners can have SeDebugPrivilege enabled, bypassing the
    // child's empty DACL. Exercise the service lookup with ordinary privileges.
    HANDLE token = nullptr;
    if (!ImpersonateSelf(SecurityImpersonation) ||
        !OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES, TRUE, &token)) return 1;
    const BOOL restricted = AdjustTokenPrivileges(token, TRUE, nullptr, 0, nullptr, nullptr);
    CloseHandle(token);
    if (!restricted) return 1;
    if (const auto access = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
    {
        CloseHandle(access);
        std::cerr << "Test client process query unexpectedly allowed\n";
        return 1;
    }
    if (GetLastError() != ERROR_ACCESS_DENIED) return 1;
    AppHookClients clients;
    QJsonObject status{{"appConnected", true}};
    const auto matches = [&](quint32 expectedPid) {
        clients.identify(server.serverPort(), status);
        const auto expectedName = expectedPid ? QFileInfo(app.applicationFilePath()).fileName() : QString("Windows AppHook");
        if (status.value("appName").toString() == expectedName && status.value("appPid").toInteger() == expectedPid) return true;
        std::cerr << "Expected " << expectedPid << " but resolved " << status.value("appPid").toInteger() << '\n';
        return false;
    };
    clients.remember(GetCurrentProcessId());
    if (!matches(0)) return 1;
    clients.remember(pid);
    // On older systems there is no process-sequence query. An inaccessible
    // desktop process should then keep its generic label.
    const auto query = reinterpret_cast<decltype(&NtQuerySystemInformation)>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    ULONG bytes = 0;
    if (query) query(static_cast<SYSTEM_INFORMATION_CLASS>(252), nullptr, 0, &bytes);
    const auto restrictedPid = bytes ? pid : 0;
    if (!matches(restrictedPid)) return 1;
    QTcpSocket second;
    second.connectToHost(QHostAddress::LocalHost, server.serverPort());
    if (!second.waitForConnected(2000) || !matches(0)) return 1;
    second.abort();
    if (!matches(restrictedPid)) return 1;
    child.closeWriteChannel();
    if (!child.waitForFinished(2000) || child.exitCode() != 0) return 1;
    second.connectToHost(QHostAddress::LocalHost, server.serverPort());
    return second.waitForConnected(2000) && matches(GetCurrentProcessId()) ? 0 : 1;
}
