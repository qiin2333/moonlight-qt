#pragma once

#include <QSettings>
#include <QUrl>
#include "versionutils.h"

namespace UpdatePrompt {
// The manifest strips the optional v prefix, but its release page retains it.
// Only choose between the two spellings of the already validated version.
inline QString releaseTag(const QString& version, const QString& page)
{
    const auto path = QUrl(page).path();
    return path.endsWith(QStringLiteral("/releases/tag/") + version)
               ? version
               : QStringLiteral("v") + version;
}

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
