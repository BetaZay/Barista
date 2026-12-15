#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace barista::drh
{
// Owned by the hostapd process, not by an individual reader. Startup hands
// unread output to the monitor, including lines split across pipe reads.
class HostapdOutput
{
public:
    void Append(std::string_view bytes) { m_buffer.append(bytes); }
    void Clear() { m_buffer.clear(); }

    std::optional<std::string> NextLine()
    {
        const auto end = m_buffer.find('\n');
        if (end == std::string::npos)
            return std::nullopt;
        auto line = m_buffer.substr(0, end);
        m_buffer.erase(0, end + 1);
        return line;
    }

private:
    std::string m_buffer;
};

// After AP-ENABLED, hostapd can describe the same stop in three lines.
// Each new AP (including a channel switch) gets its own monitor.
class HostapdStopMonitor
{
public:
    explicit HostapdStopMonitor(const std::string& interfaceName)
        : m_driverStop("(NL80211_CMD_STOP_AP) received for " + interfaceName),
          m_unavailable(interfaceName + ": Event INTERFACE_UNAVAILABLE"),
          m_stopped("Interface " + interfaceName + " is unavailable -- stopped")
    {
    }

    bool Observe(std::string_view line)
    {
        if (m_reported)
            return false;
        m_reported = line.ends_with(m_driverStop) || line.starts_with(m_unavailable) || line == m_stopped;
        return m_reported;
    }

private:
    const std::string m_driverStop;
    const std::string m_unavailable;
    const std::string m_stopped;
    bool m_reported = false;
};
}
