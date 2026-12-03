#include "guest_image.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace barista::windows
{
QDir InstalledRuntime()
{
    return QDir(QCoreApplication::applicationDirPath() + "/../runtime");
}

bool GuestImage::present() const
{
    return !path.isEmpty() && QFileInfo(path).isFile();
}

QString GuestImage::unavailableMessage() const
{
    if (!error.isEmpty()) return error;
    if (!seed.isEmpty()) return "Open Barista to build the Linux environment on this PC.";
    return "Repair the Barista installation to restore its Linux runtime.";
}

GuestImage FindGuestImage(const QDir& runtime)
{
    QFile recipe(runtime.absoluteFilePath("provision/recipe.json"));
    if (!recipe.exists())
        return {runtime.absoluteFilePath("guest.qcow2"), {}, {}};
    if (recipe.open(QIODevice::ReadOnly) && recipe.size() <= 16384)
    {
        const auto seed = QJsonDocument::fromJson(recipe.readAll()).object().value("seedSha256").toString();
        static const QRegularExpression digest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (digest.match(seed).hasMatch())
            return {runtime.absoluteFilePath("guest-" + seed + ".qcow2"), seed, {}};
    }
    return {{}, {}, "Repair the Barista installation. The Linux setup recipe is invalid."};
}
}
