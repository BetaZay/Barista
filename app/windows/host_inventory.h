#pragma once

#include <QMap>
#include <QString>
#include <optional>

namespace barista::windows
{
struct Radio
{
    QString name;
    QString bus;
    QString hardwareId;
    QString driverVersion;
    QString instanceId;

    QString Label() const;
};

struct Inventory
{
    // Windows network interface GUID -> physical radio. A GUID can be saved
    // across reboots without relying on a translated or user-editable alias.
    QMap<QString, Radio> radios;
    QString error;
};

Inventory DiscoverRadios();
struct UsbRadio
{
    QString busId, usbId, bindingGuid;
    bool attached = false, disconnected = false;
};
std::optional<UsbRadio> ResolveUsbRadio(const QString& adapterGuid, QString& error);
bool SetUsbSharing(const QString& adapterGuid, bool share, QString& result, QString* createdBinding = nullptr);
bool ReleaseUsbBinding(const QString& binding, QString& error);
QString HostReport(const Inventory& inventory);
bool PrepareHypervisor(QString& message);
enum class UsbSupport { Missing, Ready, NeedsAttention };
struct SetupRequirements
{
    bool hypervisorReady = false;
    UsbSupport usb = UsbSupport::Missing;
    QString usbDetail;
};
SetupRequirements InspectSetupRequirements();
bool IsInstalledHost(const QString& binDirectory);
}
