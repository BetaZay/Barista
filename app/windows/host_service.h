#pragma once

#include <QString>
#include <optional>

namespace barista::windows
{
inline constexpr wchar_t HostServiceName[] = L"BaristaWindowsExperiment";
inline constexpr auto StatusPipeName = "Barista.WindowsExperiment.Status.v1";

// No value means the experiment is running from a portable directory.
std::optional<bool> InstalledGuestStatus(QString& result);
bool ReadServicePipe(const QString& name, unsigned long expectedPid, QString& result);
}
