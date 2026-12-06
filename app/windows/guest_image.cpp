#include "guest_image.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace barista::windows
{
QDir InstalledRuntime()
{
    return QDir(QCoreApplication::applicationDirPath() + "/../runtime");
}

bool GuestImage::environmentPresent() const
{
    return !environmentPath.isEmpty() && QFileInfo(environmentPath).isFile();
}

bool GuestImage::present() const
{
    return !path.isEmpty() && QFileInfo(path).isFile() && (environmentPath.isEmpty() || environmentPresent());
}

QString GuestImage::unavailableMessage() const
{
    if (!error.isEmpty()) return error;
    if (environmentPresent()) return "Open Barista to apply the Linux backend update.";
    if (!backendId.isEmpty()) return "Open Barista to build the Linux environment on this PC.";
    return "Repair the Barista installation to restore its Linux runtime.";
}

GuestImage FindGuestImage(const QDir& runtime)
{
    QFile recipe(runtime.absoluteFilePath("provision/recipe.json"));
    if (!recipe.exists())
        return {runtime.absoluteFilePath("guest.qcow2"), {}, {}, {}};
    if (recipe.open(QIODevice::ReadOnly) && recipe.size() <= 16384)
    {
        const auto data = QJsonDocument::fromJson(recipe.readAll()).object();
        const auto seed = data.value("seedSha256").toString().toLower();
        // Older recipes identified the installed guest by its provisioning ISO.
        const auto backendId = data.contains("backendId") ? data.value("backendId").toString() : seed;
        static const QRegularExpression digest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (digest.match(seed).hasMatch() && digest.match(backendId).hasMatch())
        {
            QStringList compatibleSeeds;
            QString environment;
            if (data.contains("environmentId"))
            {
                const auto id = data.value("environmentId").toString();
                if (!data.contains("backendId") || !digest.match(id).hasMatch())
                    return {{}, {}, "Repair the Barista installation. The Linux environment ID is invalid.", {}};
                environment = runtime.absoluteFilePath("environment-" + id + ".qcow2");
            }
            if (data.contains("backendId"))
            {
                const auto legacySeeds = data.value("compatibleSeedSha256").toArray();
                for (const auto& value : legacySeeds)
                    if (digest.match(value.toString()).hasMatch()) compatibleSeeds.append(value.toString());
            }
            return {runtime.absoluteFilePath("guest-" + backendId + ".qcow2"), backendId, {}, compatibleSeeds, environment};
        }
    }
    return {{}, {}, "Repair the Barista installation. The Linux setup recipe is invalid.", {}};
}
}
