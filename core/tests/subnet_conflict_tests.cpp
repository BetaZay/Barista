#include "drh/server/subnet_conflict.h"

#include <arpa/inet.h>
#include <cstdlib>
#include <ifaddrs.h>
#include <iostream>
#include <net/if.h>
#include <net/route.h>
#include <sstream>
#include <string>

namespace
{
constexpr unsigned int Active = IFF_UP | IFF_RUNNING;
constexpr auto GamePadAdapter = "wlan0";

std::string Route(const char* device, const char* subnet, const char* mask, unsigned flags = RTF_UP)
{
    std::ostringstream row;
    row << device << '\t' << std::hex << inet_addr(subnet) << "\t00000000\t" << flags
        << "\t0\t0\t100\t" << inet_addr(mask) << "\t0\t0\t0\n";
    return row.str();
}

void Check(const char* description, std::optional<std::string_view> expected, std::string device, const char* address,
           const char* mask, const std::string& table = {}, unsigned int flags = Active)
{
    sockaddr_in ip{}, netmask{};
    ip.sin_family = netmask.sin_family = AF_INET;
    netmask.sin_addr.s_addr = inet_addr(mask);
    ifaddrs entry{};
    entry.ifa_name = device.data();
    entry.ifa_flags = flags;
    if (address)
    {
        ip.sin_addr.s_addr = inet_addr(address);
        entry.ifa_addr = reinterpret_cast<sockaddr*>(&ip);
        entry.ifa_netmask = reinterpret_cast<sockaddr*>(&netmask);
    }
    std::istringstream routes(table);
    if (barista::drh::FindGamePadSubnetConflict(GamePadAdapter, &entry, routes) != expected)
    {
        std::cerr << description << '\n';
        std::exit(1);
    }
}
}

int main()
{
    const char* lanMask = "255.255.255.0";
    const auto vpnRoute = Route("tun0", "192.168.1.0", lanMask);
    Check("another interface on the GamePad LAN", "eth0", "eth0", "192.168.1.52", lanMask);
    Check("the device rather than its IPv4 label", "enp4s0", "enp4s0:1", "192.168.1.52", lanMask);
    Check("a wider connected LAN", "eth0", "eth0", "192.168.0.52", "255.255.254.0");
    Check("a narrower connected LAN", "eth0", "eth0", "192.168.1.200", "255.255.255.128");
    Check("locally bound GamePad address on loopback", "lo", "lo", "192.168.1.11", "255.255.255.255");
    Check("an adjacent LAN", std::nullopt, "eth0", "192.168.2.52", lanMask);
    Check("the selected interface", std::nullopt, GamePadAdapter, "192.168.1.10", lanMask,
          Route(GamePadAdapter, "192.168.1.0", lanMask));
    Check("a label on the selected interface", std::nullopt, "wlan0:1", "192.168.1.10", lanMask);
    Check("an inactive interface and its routes", std::nullopt, "tun0", "192.168.1.20", lanMask, vpnRoute, IFF_UP);
    Check("an unnumbered interface routing the subnet", "tun0", "tun0", nullptr, lanMask, vpnRoute);
    Check("a host route to the pad", "tun0", "tun0", "10.0.0.1", lanMask,
          Route("tun0", "192.168.1.11", "255.255.255.255"));
    Check("a route to the larger private block", "tun0", "tun0", nullptr, lanMask,
          Route("tun0", "192.168.0.0", "255.255.0.0"));
    Check("default, split-default and adjacent routes", std::nullopt, "tun0", nullptr, lanMask,
          Route("tun0", "0.0.0.0", "0.0.0.0") + Route("tun0", "128.0.0.0", "128.0.0.0") +
          Route("tun0", "192.168.2.0", lanMask));
    Check("rejected and inactive routes", std::nullopt, "tun0", nullptr, lanMask,
          Route("tun0", "192.168.1.0", lanMask, RTF_UP | RTF_REJECT) + Route("tun0", "192.168.1.0", lanMask, 0));
    Check("a malformed row followed by a valid route", "tun0", "tun0", nullptr, lanMask, "incomplete\n" + vpnRoute);
}
