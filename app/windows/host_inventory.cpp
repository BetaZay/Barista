#include "host_inventory.h"

#include <QSysInfo>
#include <QUuid>
#include <windows.h>
#include <setupapi.h>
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
            if (!id.isNull()) result.radios.insert(id.toString(), radio);
        }
        RegCloseKey(key);
    }
    SetupDiDestroyDeviceInfoList(devices);
    return result;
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
        "GamePad backend: experimental, unavailable\n").arg(
            QSysInfo::kernelVersion(), HypervisorStatus(), UsbServiceStatus());
    if (!inventory.error.isEmpty()) report += inventory.error + '\n';
    report += QStringLiteral("Physical wireless adapters: %1\n").arg(inventory.radios.size());
    for (const auto& radio : inventory.radios)
        report += QStringLiteral("  %1 | %2 | driver %3\n").arg(radio.Label(), radio.hardwareId, radio.driverVersion);
    return report;
}
}
