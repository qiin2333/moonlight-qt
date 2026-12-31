#pragma once

#include <QSettings>
#include "versionutils.h"

namespace UpdatePrompt {
// Manifest versions and GitHub release tags may have different prefixes.
inline QString versionKey(const QString& version)
{
    return VersionUtils::parseRelease(version).normalized().toString();
}

inline bool shouldShow(const QSettings& settings, const QString& version, bool manual)
{
    return manual || settings.value("updates/skippedVersion").toString() != versionKey(version);
}

inline bool skip(QSettings& settings, const QString& version)
{
    const auto key = versionKey(version);
    if (key.isEmpty())
        return false;
    settings.setValue("updates/skippedVersion", key);
    settings.sync();
    return settings.status() == QSettings::NoError;
}
}
