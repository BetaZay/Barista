#pragma once

#include "api/diagnostics.h"
#include "api/types.h"
#include "drh/server/subnet_conflict.h"
#include <QString>

namespace barista
{
inline QString GamePadSubnetWarning(std::string_view selectedInterface)
{
    const auto otherInterface = drh::FindGamePadSubnetConflict(selectedInterface);
    if (!otherInterface) return {};

    const auto advice = api::AdviceForDiagnostic("NETWORK_SUBNET_CONFLICT");
    QString warning = QString::fromLatin1(advice.summary);
    if (api::ValidInterfaceName(*otherInterface))
        warning += QString(" The overlapping interface is %1.").arg(QString::fromStdString(*otherInterface));
    return warning + ' ' + QString::fromLatin1(advice.action);
}
}
