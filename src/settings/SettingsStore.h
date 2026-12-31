#pragma once

#include <QObject>
#include <QString>

#include "contracts/Types.h"

// Versioned JSON settings store owned by Agent D.
//
// File: qtshot::AppPaths::configDir()/settings.json (resolved on every save/load,
// so QTSHOT_CONFIG_DIR / QTSHOT_DATA_DIR isolate tests and parallel runs).
//
// Guarantees:
//  - settings() always returns a copy; quickSaveDir is resolved to
//    qtshot::AppPaths::defaultQuickSaveDir() when stored empty (no directory is
//    created here; quick save creates it on the first save action).
//  - updateSettings()/save() validate first, write atomically (QSaveFile), and
//    only then replace the in-memory snapshot and emit settingsChanged().
//    A rejected or unwritable update leaves the previous snapshot untouched.
//  - historyLimit is clamped to 10..500. Hotkey sequences must be non-empty.
//  - A missing file yields defaults. A corrupt / non-object / unsupported-schema
//    file is copied to settings.json.bak and defaults are used in memory; the
//    corrupt file is never deleted before a successful new write.
class SettingsStore : public QObject {
    Q_OBJECT
public:
    static constexpr int kSchemaVersion = 1;

    explicit SettingsStore(QObject *parent = nullptr);
    ~SettingsStore() override;

    qtshot::AppSettings settings() const;

    // Validate + persist + emit settingsChanged(). On failure returns false,
    // fills *error with a Chinese, user-readable reason and changes nothing.
    bool updateSettings(const qtshot::AppSettings &next, QString *error = nullptr);

    // Restores only the defaults of the settings file. Never touches pin
    // history, images, user-saved files or the currently open pins.
    bool resetSettings(QString *error = nullptr);

    // Alias of updateSettings() with the same transactional semantics.
    bool save(const qtshot::AppSettings &next, QString *error = nullptr);

    // Emits historyClearRequested(); PinManager::clearHistory is connected by
    // the application controller (this store does not know about pins).
    void requestClearHistory();

    // Extensions (not required by AppController).
    QString settingsFilePath() const;
    QString lastLoadIssue() const;

signals:
    void settingsChanged();
    void historyClearRequested();

private:
    struct Private;
    Private *d = nullptr;

    Q_DISABLE_COPY(SettingsStore)
};
