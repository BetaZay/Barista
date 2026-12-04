#pragma once

#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

struct ifaddrs;

namespace barista::drh
{
inline constexpr std::string_view kConsoleIp = "192.168.1.10";

// Inspect this process's Linux network namespace, ignoring the GamePad adapter.
std::optional<std::string> FindGamePadSubnetConflict(std::string_view selectedInterface);
std::optional<std::string> FindGamePadSubnetConflict(std::string_view selectedInterface,
                                                     const ifaddrs* interfaces, std::istream& routes);
}
