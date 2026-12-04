#include "drh/server/subnet_conflict.h"

#include <arpa/inet.h>
#include <cstdint>
#include <fstream>
#include <ifaddrs.h>
#include <memory>
#include <net/if.h>
#include <net/route.h>
#include <sstream>
#include <string>
#include <unordered_set>

namespace barista::drh
{
namespace
{
constexpr uint32_t GamePadMask = 0xffffff00u;

bool OverlapsGamePadSubnet(uint32_t address, uint32_t mask)
{
    // Both inputs are network-order IPv4 values.
    const uint32_t commonMask = ntohl(mask) & GamePadMask;
    return commonMask && ((ntohl(address) ^ ntohl(inet_addr(kConsoleIp.data()))) & commonMask) == 0;
}
}

std::optional<std::string> FindGamePadSubnetConflict(std::string_view selectedInterface,
                                                     const ifaddrs* interfaces, std::istream& routes)
{
    std::unordered_set<std::string_view> activeInterfaces;
    for (auto* entry = interfaces; entry; entry = entry->ifa_next)
    {
        if (!entry->ifa_name || !(entry->ifa_flags & IFF_UP) || !(entry->ifa_flags & IFF_RUNNING))
            continue;
        // IPv4 address labels can have a suffix (e.g. eth0:1); routes use the device name.
        const std::string_view label(entry->ifa_name);
        const auto device = label.substr(0, label.find(':'));
        if (device == selectedInterface)
            continue;
        activeInterfaces.insert(device);
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET || !entry->ifa_netmask)
            continue;
        const auto address = reinterpret_cast<const sockaddr_in*>(entry->ifa_addr)->sin_addr.s_addr;
        const auto mask = reinterpret_cast<const sockaddr_in*>(entry->ifa_netmask)->sin_addr.s_addr;
        if (OverlapsGamePadSubnet(address, mask))
            return std::string(device);
    }

    // /proc/net/route lists the namespace's main IPv4 routes. Read one row at a
    // time so a malformed row cannot hide later entries. Addresses and masks
    // are printed in hexadecimal in the native representation of an in_addr.
    std::string line;
    while (std::getline(routes, line))
    {
        std::istringstream row(line);
        std::string device, unused;
        uint32_t destination, flags, mask;
        if (!(row >> device >> std::hex >> destination >> unused >> flags >> unused >> unused >> unused >> mask))
            continue;
        // Only explicit routes within the 192.168.0.0/16 private block signal
        // a competing network. Default and broad VPN routes also cover the
        // GamePad subnet on otherwise healthy systems.
        if (activeInterfaces.contains(device) && (flags & RTF_UP) && !(flags & RTF_REJECT) &&
            ntohl(mask) >= 0xffff0000u && OverlapsGamePadSubnet(destination, mask))
            return device;
    }
    return std::nullopt;
}

std::optional<std::string> FindGamePadSubnetConflict(std::string_view selectedInterface)
{
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0)
        return std::nullopt;
    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> addresses(list, freeifaddrs);
    std::ifstream routes("/proc/net/route");
    return FindGamePadSubnetConflict(selectedInterface, addresses.get(), routes);
}
}
