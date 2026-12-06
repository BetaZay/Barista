#pragma once

#include <QDir>
#include <QStringList>

namespace barista::windows
{
struct GuestImage
{
    QString path;
    QString backendId;
    QString error;
    QStringList compatibleSeedHashes;
    QString environmentPath;
    bool environmentPresent() const;
    bool present() const;
    QString unavailableMessage() const;
};

QDir InstalledRuntime();
GuestImage FindGuestImage(const QDir& runtime);
}
