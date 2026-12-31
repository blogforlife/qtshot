#pragma once

#include <QDir>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryFile>
#include <QtGlobal>

#ifndef QTSHOT_VERSION
#define QTSHOT_VERSION "0.1.0"
#endif

namespace qtshot {

namespace AppInfo {
inline QString productName() { return QStringLiteral("QtShot"); }
inline QString version() { return QStringLiteral(QTSHOT_VERSION); }
inline QString buildLabel() { return QStringLiteral("Windows x64 / Qt 6.8"); }
} // namespace AppInfo

// Environment overrides are honored so automated tests never touch real user data.
namespace AppPaths {
inline QString envDir(const char *name)
{
    const QString value = qEnvironmentVariable(name).trimmed();
    return value;
}

inline QString configDir()
{
    const QString overrideDir = envDir("QTSHOT_CONFIG_DIR");
    if (!overrideDir.isEmpty())
        return overrideDir;
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/QtShot");
}

inline QString dataDir()
{
    const QString overrideDir = envDir("QTSHOT_DATA_DIR");
    if (!overrideDir.isEmpty())
        return overrideDir;
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
           + QStringLiteral("/QtShot");
}

inline QString pinsDir() { return dataDir() + QStringLiteral("/pins"); }
inline QString logsDir() { return dataDir() + QStringLiteral("/logs"); }

// The documented default remains Desktop/QtShot. Some managed machines
// restrict writes according to where the executable lives (for example, a
// binary under a protected workspace may only write inside that workspace and
// AppData\LocalLow). Probe the Desktop with a throw-away file so the default
// remains usable there; never create QtShot itself just to answer this query.
inline bool directoryAcceptsWrites(const QString &directory)
{
    if (directory.trimmed().isEmpty())
        return false;
    QDir dir(directory);
    if (!dir.exists())
        return false;
    QTemporaryFile probe(dir.filePath(QStringLiteral("qtshot_probe_XXXXXX")));
    probe.setAutoRemove(true);
    if (!probe.open())
        return false;
    probe.close();
    return true;
}

inline QString legacyDefaultQuickSaveDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
           + QStringLiteral("/QtShot");
}

inline QString defaultQuickSaveDir()
{
    const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (directoryAcceptsWrites(desktop))
        return legacyDefaultQuickSaveDir();
    return dataDir() + QStringLiteral("/screenshots");
}

// Manual "Save As" starts in the system Pictures directory unless the user
// enabled remembering the last successful manual save directory.
inline QString defaultManualSaveDir()
{
    const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    return pictures.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::HomeLocation) : pictures;
}
} // namespace AppPaths

} // namespace qtshot
