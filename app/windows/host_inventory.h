#pragma once

#include <QMap>
#include <QString>

namespace barista::windows
{
struct Radio
{
    QString name;
    QString bus;
    QString hardwareId;
    QString driverVersion;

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
QString HostReport(const Inventory& inventory);
bool PrepareHypervisor(QString& message);
}
