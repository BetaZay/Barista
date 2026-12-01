#pragma once

#include <QString>

namespace barista::windows
{
bool ReadGuestStatus(const QString& imagePath, const QString& qemuPath, QString& result);
}
