#include "OutputPaths.h"

#include <QDir>
#include <QStringList>
#include <QTemporaryFile>

namespace qtshot::output_internal {

bool directoryAcceptsWrites(const QString &directory, bool createIfMissing)
{
    if (directory.trimmed().isEmpty())
        return false;
    QDir dir(directory);
    if (!dir.exists()) {
        if (!createIfMissing || !QDir().mkpath(directory))
            return false;
    }
    QTemporaryFile probe(dir.filePath(QStringLiteral("qtshot_write_probe_XXXXXX")));
    probe.setAutoRemove(true);
    if (!probe.open())
        return false;
    probe.close();
    return true;
}

ManualSaveDirectory chooseManualSaveDirectory(const QString &lastSaveDir,
                                              const QString &quickSaveDir,
                                              const QString &picturesDir,
                                              const QString &dataDir,
                                              const QString &tempDir)
{
    const bool hasLast = !lastSaveDir.trimmed().isEmpty();
    const bool lastWritable = hasLast && QDir(lastSaveDir).exists() && directoryAcceptsWrites(lastSaveDir, false);
    if (lastWritable)
        return { lastSaveDir, false, QString() };

    const bool picturesWritable = !picturesDir.trimmed().isEmpty() && QDir(picturesDir).exists()
                                  && directoryAcceptsWrites(picturesDir, false);
    if (picturesWritable) {
        // A remembered directory that is missing or write-protected falls back to Pictures.
        const bool lastUnusable = hasLast && QDir::cleanPath(lastSaveDir) != QDir::cleanPath(picturesDir);
        return { picturesDir, lastUnusable, lastUnusable ? QStringLiteral("last") : QString() };
    }

    // Neither the remembered directory nor the default Pictures folder accepts writes.
    if (!quickSaveDir.trimmed().isEmpty() && QDir(quickSaveDir).exists()
        && directoryAcceptsWrites(quickSaveDir, false)) {
        return { quickSaveDir, true, QStringLiteral("pictures") };
    }

    QStringList creatable;
    if (!dataDir.trimmed().isEmpty())
        creatable << dataDir + QStringLiteral("/screenshots");
    if (!tempDir.trimmed().isEmpty())
        creatable << tempDir + QStringLiteral("/QtShot");
    for (const QString &candidate : creatable) {
        if (directoryAcceptsWrites(candidate, true))
            return { candidate, true, QStringLiteral("pictures") };
    }

    // Nothing writable was found: keep the standard location so the dialog (or
    // the save error path) reports the real problem instead of hiding it.
    const QString lastResort = !picturesDir.trimmed().isEmpty() ? picturesDir : tempDir;
    return { lastResort, true, QStringLiteral("pictures") };
}

} // namespace qtshot::output_internal
