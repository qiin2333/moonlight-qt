#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QString>

namespace FileMapping {

inline QString localDataDirectory()
{
    // CacheLocation already scopes to the app (~/Library/Caches/<org>/<app>
    // on macOS, %LOCALAPPDATA%/<org>/<app>/cache on Windows,
    // ~/.cache/<org>/<app> on Linux). Only if it is unexpectedly empty, fall
    // back to a shared cache root scoped with the same organization and
    // application names Qt uses itself, then to the temp directory, so a
    // writable location always exists.
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) {
        base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        if (base.isEmpty()) {
            QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
            if (home.isEmpty()) {
                home = QDir::homePath();
            }
            if (!home.isEmpty()) {
                base = QDir(home).filePath(QStringLiteral(".cache"));
            }
        }
        if (!base.isEmpty()) {
            // Mirror QStandardPaths' own app scoping (appendOrganizationAndApp)
            // instead of hard-coding an application name here.
            const QString org = QCoreApplication::organizationName();
            if (!org.isEmpty()) {
                base += QLatin1Char('/') + org;
            }
            const QString appName = QCoreApplication::applicationName();
            if (!appName.isEmpty()) {
                base += QLatin1Char('/') + appName;
            }
        }
    }
    if (base.isEmpty()) {
        base = QDir::tempPath();
    }
    return QDir(base).filePath(QStringLiteral("file-mapping"));
}

} // namespace FileMapping
