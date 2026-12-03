#pragma once

#include <QDir>

namespace barista::windows
{
struct GuestImage
{
    QString path;
    QString seed;
    QString error;
    bool present() const;
    QString unavailableMessage() const;
};

QDir InstalledRuntime();
GuestImage FindGuestImage(const QDir& runtime);
}
