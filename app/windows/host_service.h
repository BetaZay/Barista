#pragma once

#include <QString>
#include <QVariant>
#include <optional>

namespace barista::windows
{
inline constexpr wchar_t HostServiceName[] = L"Barista";
inline constexpr auto StatusPipeName = "Barista.Status.v1";

// No value means the experiment is running from a portable directory.
std::optional<bool> InstalledGuestStatus(QString& result);
bool ReadServicePipe(const QString& name, unsigned long expectedPid, QString& result,
                     const QString& method = QStringLiteral("CheckLinuxBackend"));
bool CallHost(const QString& method, const QVariantList& arguments, QVariant& result, QString& error);
}
