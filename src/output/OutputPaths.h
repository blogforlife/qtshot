#pragma once

#include <QString>

namespace qtshot::output_internal {

// Returns true when a throw-away file can be created in (and removed from) the
// directory. When createIfMissing is true, missing directories are created.
//
// Some managed Windows machines restrict which folders an executable may write
// to (for example, a binary living under a protected workspace tree may only be
// allowed to write below that tree and AppData\LocalLow). A folder that exists
// is therefore not necessarily usable: probe it before offering it as a save
// location.
bool directoryAcceptsWrites(const QString &directory, bool createIfMissing);

struct ManualSaveDirectory
{
    QString directory;
    bool fallback = false;  // true when neither the remembered directory nor the default Pictures folder was used
    QString fallbackReason; // "" | "pictures" (Pictures not writable) | "last" (remembered directory unusable)
};

// Chooses the starting directory for the manual "Save As" dialog. Decision logic
// with explicit path inputs so it can be unit-tested without GUI dialogs.
//
// Order: remembered last directory (if writable) -> Pictures (if writable) ->
// quick-save directory (only if it already exists and is writable) ->
// <dataDir>/screenshots (created on demand) -> <tempDir>/QtShot (created on
// demand). Only the last three count as a fallback and set fallbackReason.
ManualSaveDirectory chooseManualSaveDirectory(const QString &lastSaveDir,
                                              const QString &quickSaveDir,
                                              const QString &picturesDir,
                                              const QString &dataDir,
                                              const QString &tempDir);

} // namespace qtshot::output_internal
