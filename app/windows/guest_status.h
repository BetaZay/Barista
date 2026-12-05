#pragma once

#include <QString>
#include <atomic>

namespace barista::windows
{
bool ReadGuestStatus(const QString& imagePath, const QString& qemuPath, QString& result,
    const std::atomic_bool* stopping = nullptr);
}
