#include "../cli/cli.h"
#include "guest_status.h"
#include "host_inventory.h"
#include "host_service.h"
#include <csignal>
#include <iostream>

namespace
{
constexpr auto adapter = "{05050505-0505-0505-0505-050505050505}";
const QString original(32,'1'), replacement(32,'2');
bool replaceSession = false, invalidStart = false;
bool periodic = false;
int polls = 0, stops = 0;
bool wrongStop = false;
}

namespace barista::windows
{
// The CLI uses these private fixtures instead of touching the service or radio.
Inventory DiscoverRadios() { return {{{QString::fromLatin1(adapter),Radio{}}}, {}}; }
QString Radio::Label() const { return {}; }
bool SetUsbSharing(const QString&, bool, QString&, QString*) { return false; }
bool ReleaseUsbBinding(const QString&, QString&) { return false; }
QString HostReport(const Inventory&) { return {}; }
bool PrepareHypervisor(QString&) { return false; }
std::optional<bool> InstalledGuestStatus(QString&) { return false; }
bool ReadGuestStatus(const QString&, const QString&, QString&, const std::atomic_bool*) { return false; }
bool CallHost(const QString& method, const QVariantList& args, QVariant& value, QString& error)
{
    if (method == (periodic ? "StartSessionWithOptions" : "StartSessionWithCountry"))
    {
        if (args.size() != (periodic ? 4 : 3) ||
            (periodic && (args.last().typeId() != QMetaType::Bool || !args.last().toBool()))) return false;
        value = QVariantMap{{"windowsSessionId",invalidStart ? QString{} : original}};
    }
    else if (method == "GetStatus")
    {
        ++polls;
        if (polls == 1) { error = "Synthetic service pipe is busy"; return false; }
        if (polls == 2) { value = QVariantMap{}; return true; }
        value = QVariantMap{{"phase","runtime"},{"running",true},
                            {"windowsSessionId",replaceSession ? replacement : original}};
        if (!replaceSession) std::raise(SIGINT); // Explicit interruption is safe after the retry.
    }
    else if (method == "StopSession") { ++stops; wrongStop |= args != QVariantList{original}; }
    else return false;
    return true;
}
}

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    replaceSession = QString::fromLocal8Bit(argv[1]) == "replacement";
    invalidStart = QString::fromLocal8Bit(argv[1]) == "invalid";
    periodic = QString::fromLocal8Bit(argv[1]) == "periodic";
    char name[] = "barista-cli", start[] = "--start", option[] = "--interface";
    char radio[] = "{05050505-0505-0505-0505-050505050505}";
    char keyframes[] = "--periodic-keyframes";
    char* cli[] = {name,start,option,radio,periodic ? keyframes : nullptr,nullptr};
    const int code = barista::cli::Run(periodic ? 5 : 4,cli);
    if (invalidStart) return code == 1 && !polls && !stops ? 0 : 1;
    if (code || polls != 3 || wrongStop || stops != (replaceSession ? 0 : 1))
    {
        std::cerr << "result=" << code << " polls=" << polls << " stops=" << stops << '\n';
        return 1;
    }
    return 0;
}
