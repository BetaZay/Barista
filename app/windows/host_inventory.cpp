#include "host_inventory.h"

#include <QSysInfo>
#include <QUuid>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>
#include <QDir>
#include <QSettings>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devguid.h>
#include <netcfgx.h>
#include <ipifcons.h>
#include <shellapi.h>
#include <WinHvPlatform.h>
#include <array>
#include <vector>

namespace barista::windows
{
namespace
{
QString DriverString(HKEY key, const wchar_t* name)
{
    DWORD size = 0;
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS)
        return {};
    std::vector<wchar_t> value(size / sizeof(wchar_t) + 1);
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(value.data());
}

QString HypervisorStatus()
{
    auto library = LoadLibraryExW(L"WinHvPlatform.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return QStringLiteral("API unavailable");
    const auto query = reinterpret_cast<decltype(&WHvGetCapability)>(
        GetProcAddress(library, "WHvGetCapability"));
    BOOL present = FALSE;
    UINT32 size = 0;
    const auto result = query ? query(WHvCapabilityCodeHypervisorPresent, &present,
        sizeof(present), &size) : E_NOTIMPL;
    FreeLibrary(library);
    if (FAILED(result) || size != sizeof(present)) return QStringLiteral("unknown");
    return present ? QStringLiteral("present") : QStringLiteral("inactive");
}

QString UsbServiceStatus()
{
    const auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return QStringLiteral("unknown");
    const auto service = OpenServiceW(manager, L"usbipd", SERVICE_QUERY_STATUS);
    const DWORD error = service ? ERROR_SUCCESS : GetLastError();
    SERVICE_STATUS status{};
    const bool queried = service && QueryServiceStatus(service, &status);
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    if (error == ERROR_SERVICE_DOES_NOT_EXIST) return QStringLiteral("absent");
    if (!queried) return QStringLiteral("unknown");
    return status.dwCurrentState == SERVICE_RUNNING ? QStringLiteral("running") : QStringLiteral("installed");
}
}

QString Radio::Label() const
{
    return bus.isEmpty() ? name : bus + QStringLiteral(" · ") + name;
}

Inventory DiscoverRadios()
{
    Inventory result;
    auto devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, nullptr, nullptr, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE)
    {
        result.error = QStringLiteral("Network device enumeration failed (%1).").arg(GetLastError());
        return result;
    }
    SP_DEVINFO_DATA device{sizeof(SP_DEVINFO_DATA)};
    for (DWORD index = 0; ; ++index)
    {
        if (!SetupDiEnumDeviceInfo(devices, index, &device))
        {
            const auto error = GetLastError();
            if (error != ERROR_NO_MORE_ITEMS)
                result.error = QStringLiteral("Network device enumeration interrupted (%1).").arg(error);
            break;
        }
        auto key = SetupDiOpenDevRegKey(devices, &device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
        if (key == INVALID_HANDLE_VALUE) continue;
        // Exclude virtual interfaces such as Wi-Fi Direct and WAN miniports.
        DWORD flags = 0, size = sizeof(flags);
        RegGetValueW(key, nullptr, L"Characteristics", RRF_RT_REG_DWORD, nullptr, &flags, &size);
        DWORD ifType = 0;
        size = sizeof(ifType);
        if (RegGetValueW(key, nullptr, L"*IfType", RRF_RT_REG_DWORD, nullptr, &ifType, &size) != ERROR_SUCCESS)
            ifType = DriverString(key, L"*IfType").toUInt();
        if ((flags & NCF_PHYSICAL) && ifType == IF_TYPE_IEEE80211)
        {
            const QUuid id(DriverString(key, L"NetCfgInstanceId"));
            std::array<wchar_t, 128> bus{};
            SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_ENUMERATOR_NAME, nullptr,
                reinterpret_cast<PBYTE>(bus.data()), sizeof(bus), nullptr);
            Radio radio{DriverString(key, L"DriverDesc"), QString::fromWCharArray(bus.data()),
                DriverString(key, L"MatchingDeviceId"), DriverString(key, L"DriverVersion")};
            std::array<wchar_t, MAX_DEVICE_ID_LEN> instance{};
            if (SetupDiGetDeviceInstanceIdW(devices, &device, instance.data(),
                static_cast<DWORD>(instance.size()), nullptr))
                radio.instanceId = QString::fromWCharArray(instance.data());
            if (!id.isNull()) result.radios.insert(id.toString(), radio);
        }
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(devices);
    return result;
}

static QString UsbipdExecutable()
{
    PWSTR location = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &location))) return {};
    const auto path = QString::fromWCharArray(location) + "/usbipd-win/usbipd.exe";
    CoTaskMemFree(location);
    return QFileInfo(path).isFile() ? path : QString();
}

bool IsInstalledHost(const QString& binDirectory)
{
    // Host-only builds and unpacked diagnostic copies share the same filenames.
    // Only the full MSI registers this exact host binary with Windows.
    QSettings service(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\Barista"),
                      QSettings::NativeFormat);
    QString image = service.value("ImagePath").toString().trimmed();
    if (image.startsWith('"') && image.endsWith('"')) image = image.mid(1, image.size() - 2);
    const auto installed = QFileInfo(image).canonicalFilePath();
    const auto local = QFileInfo(QDir(binDirectory).filePath("barista-host.exe")).canonicalFilePath();
    return !local.isEmpty() && installed.compare(local, Qt::CaseInsensitive) == 0;
}

SetupRequirements InspectSetupRequirements()
{
    SetupRequirements result;
    result.hypervisorReady = HypervisorStatus() == "present";
    const auto exe = UsbipdExecutable();
    const auto service = UsbServiceStatus();
    if (exe.isEmpty() && service == "absent") return result;
    result.usb = UsbSupport::NeedsAttention;
    if (exe.isEmpty() || service == "absent")
    {
        result.usbDetail = "Repair the existing usbipd-win installation in Windows Settings, then check again.";
        return result;
    }
    const auto native = QDir::toNativeSeparators(exe).toStdWString();
    const DWORD size = GetFileVersionInfoSizeW(native.c_str(), nullptr);
    std::vector<unsigned char> data(size);
    VS_FIXEDFILEINFO* version = nullptr;
    UINT length = 0;
    if (!size || !GetFileVersionInfoW(native.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&version), &length) ||
        length < sizeof(*version) || version->dwSignature != VS_FFI_SIGNATURE ||
        HIWORD(version->dwFileVersionMS) != 5 || LOWORD(version->dwFileVersionMS) < 3)
    {
        result.usbDetail = "Barista supports usbipd-win 5.3 or newer within version 5. Check the installed version before using a USB adapter.";
        return result;
    }
    if (service != "running")
    {
        result.usbDetail = "The usbipd service is unavailable. Start it in Windows Services, then check again.";
        return result;
    }
    result.usb = UsbSupport::Ready;
    return result;
}

std::optional<UsbRadio> ResolveUsbRadio(const QString& adapterGuid, QString& error)
{
    const QUuid guid(adapterGuid);
    const auto inventory = DiscoverRadios();
    const auto it = inventory.radios.constFind(guid.toString());
    if (guid.isNull() || it == inventory.radios.cend() || it->bus.compare("USB", Qt::CaseInsensitive) != 0 ||
        it->instanceId.isEmpty())
    {
        error = "Select a dedicated physical USB Wi-Fi adapter in Settings.";
        return {};
    }
    const auto exe = UsbipdExecutable();
    if (exe.isEmpty()) { error = "Install usbipd-win using Settings → Support."; return {}; }
    QProcess process;
    process.start(exe, {"state"});
    if (!process.waitForFinished(10000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
    {
        error = "Could not query usbipd-win. Check that its Windows service is running.";
        return {};
    }
    const auto devices = QJsonDocument::fromJson(process.readAllStandardOutput()).object().value("Devices").toArray();
    for (const auto& entry : devices)
    {
        const auto obj = entry.toObject();
        const auto id = obj.value("InstanceId").toString();
        if (id.compare(it->instanceId, Qt::CaseInsensitive) != 0) continue;
        static const QRegularExpression vidPid(R"(^USB\\VID_([0-9a-f]{4})&PID_([0-9a-f]{4})(?:&|\\))",
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression validBus(R"(^[1-9][0-9]*-[0-9]+(?:\.[0-9]+)*$)");
        const auto match = vidPid.match(id);
        const auto bus = obj.value("BusId").toString();
        const auto binding = obj.value("PersistedGuid").toString();
        if (!match.hasMatch() || !validBus.match(bus).hasMatch() || (!binding.isEmpty() && QUuid(binding).isNull())) break;
        MIB_IF_ROW2 row{};
        const GUID nativeGuid = guid;
        bool disconnected = ConvertInterfaceGuidToLuid(&nativeGuid, &row.InterfaceLuid) == NO_ERROR &&
            GetIfEntry2(&row) == NO_ERROR && row.Type == IF_TYPE_IEEE80211 &&
            row.MediaConnectState == MediaConnectStateDisconnected && row.OperStatus == IfOperStatusDown;
        return UsbRadio{bus, (match.captured(1) + ":" + match.captured(2)).toLower(), binding,
            !obj.value("ClientIPAddress").toString().isEmpty(), disconnected};
    }
    error = "usbipd-win could not identify the selected USB radio. Refresh the adapter list.";
    return {};
}

bool SetUsbSharing(const QString& adapterGuid, bool share, QString& result, QString* createdBinding)
{
    if (createdBinding) createdBinding->clear();
    const auto radio = ResolveUsbRadio(adapterGuid, result);
    if (!radio) return false;
    if (radio->attached || (share && !radio->disconnected))
    {
        result = "Disconnect this adapter from Wi-Fi and stop any active USB session first.";
        return false;
    }
    if (share == !radio->bindingGuid.isEmpty()) { result = share ? "Adapter already shared." : "Adapter already unshared."; return true; }
    const QString command = share ? "bind --busid " + radio->busId :
        "unbind --guid " + QUuid(radio->bindingGuid).toString(QUuid::WithoutBraces);
    const auto exe = UsbipdExecutable();
    if (exe.isEmpty()) { result = "usbipd-win is unavailable."; return false; }
    if (createdBinding && !IsUserAnAdmin()) {
        result = "Run Barista as administrator to temporarily share this USB adapter.";
        return false;
    }
    SHELLEXECUTEINFOW setup{sizeof(setup)};
    setup.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    setup.lpVerb = IsUserAnAdmin() ? L"open" : L"runas";
    setup.lpFile = reinterpret_cast<const wchar_t*>(exe.utf16());
    setup.lpParameters = reinterpret_cast<const wchar_t*>(command.utf16());
    setup.nShow = SW_HIDE;
    if (!ShellExecuteExW(&setup)) { result = "Windows did not authorize changing USB sharing."; return false; }
    WaitForSingleObject(setup.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(setup.hProcess, &code);
    CloseHandle(setup.hProcess);
    if (code != 0) { result = QString("usbipd-win returned error %1.").arg(code); return false; }
    const auto updated = ResolveUsbRadio(adapterGuid, result);
    if (!updated || (share != !updated->bindingGuid.isEmpty()))
    {
        result = "Could not confirm the updated sharing state. Refresh and check usbipd list.";
        return false;
    }
    if (share && createdBinding) *createdBinding = updated->bindingGuid;
    result = share ? "USB adapter shared. Choose Unshare USB to release it." : "USB adapter unshared.";
    return true;
}

bool ReleaseUsbBinding(const QString& binding, QString& error)
{
    if (binding.isEmpty()) return true;
    const QUuid id(binding);
    const auto exe = UsbipdExecutable();
    if (id.isNull() || exe.isEmpty()) { error = "Could not locate the temporary USB binding."; return false; }
    for (int attempt = 0; attempt < 15; ++attempt)
    {
        QProcess state;
        state.start(exe, {"state"});
        if (!state.waitForFinished(10000) || state.exitCode() != 0) break;
        const auto devices = QJsonDocument::fromJson(state.readAllStandardOutput()).object().value("Devices");
        if (!devices.isArray()) break;
        bool busy = false;
        for (const auto& device : devices.toArray()) {
            const auto entry = device.toObject();
            if (QUuid(entry.value("PersistedGuid").toString()) != id) continue;
            busy = !entry.value("ClientIPAddress").toString().isEmpty();
            break;
        }
        // An unplugged device can still have a persisted binding. Unbind by its
        // exact GUID, never by a bus ID that Windows may have reassigned.
        if (!busy && QProcess::execute(exe, {"unbind", "--guid", id.toString(QUuid::WithoutBraces)}) == 0)
            return true;
        QThread::msleep(200);
    }
    error = "Could not release the temporary USB share. Check usbipd list after stopping the session.";
    return false;
}

bool PrepareHypervisor(QString& message)
{
    if (HypervisorStatus() == QStringLiteral("present"))
    {
        message = QStringLiteral("Windows Hypervisor Platform is already available.");
        return true;
    }
    std::array<wchar_t, MAX_PATH> directory{};
    const auto length = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (!length || length >= directory.size())
    {
        message = QStringLiteral("Could not locate the Windows system directory.");
        return false;
    }
    const auto executable = QString::fromWCharArray(directory.data()) + QStringLiteral("\\Dism.exe");
    SHELLEXECUTEINFOW setup{sizeof(SHELLEXECUTEINFOW)};
    setup.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    setup.lpVerb = L"runas";
    setup.lpFile = reinterpret_cast<const wchar_t*>(executable.utf16());
    setup.lpDirectory = directory.data();
    setup.lpParameters = L"/Online /Enable-Feature /FeatureName:HypervisorPlatform /All /NoRestart";
    setup.nShow = SW_HIDE;
    if (!ShellExecuteExW(&setup))
    {
        const auto error = GetLastError();
        message = error == ERROR_CANCELLED ? QStringLiteral("Setup cancelled.") :
            QStringLiteral("Could not start Windows feature setup (%1).").arg(error);
        return false;
    }
    DWORD code = ERROR_GEN_FAILURE;
    if (WaitForSingleObject(setup.hProcess, INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(setup.hProcess, &code);
    CloseHandle(setup.hProcess);
    if (code == ERROR_SUCCESS_REBOOT_REQUIRED)
        message = QStringLiteral("Windows enabled the hypervisor feature. Restart Windows before checking the backend.");
    else if (code == ERROR_SUCCESS)
        message = QStringLiteral("Windows feature setup completed. If the hypervisor remains inactive, check firmware virtualization and restart.");
    else
        message = QStringLiteral("Windows feature setup failed (%1). See the Windows DISM log.").arg(code);
    return code == ERROR_SUCCESS || code == ERROR_SUCCESS_REBOOT_REQUIRED;
}

QString HostReport(const Inventory& inventory)
{
    QString report = QStringLiteral("Barista Windows host report\nWindows kernel: %1\n"
        "Windows Hypervisor Platform: %2\nUSB/IP host service: %3\n"
        "GamePad backend: Ubuntu guest with a shared USB Wi-Fi adapter\n").arg(
            QSysInfo::kernelVersion(), HypervisorStatus(), UsbServiceStatus());
    if (!inventory.error.isEmpty()) report += inventory.error + '\n';
    report += QStringLiteral("Physical wireless adapters: %1\n").arg(inventory.radios.size());
    for (const auto& radio : inventory.radios)
        report += QStringLiteral("  %1 | %2 | driver %3\n").arg(radio.Label(), radio.hardwareId, radio.driverVersion);
    return report;
}
}
