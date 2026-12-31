#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

#include "PinRecord.h"

// SQLite persistence + state machine for pins (UI-free and directly testable).
//
//  - One table `pins` holds active and history rows; PNGs live in imagesDir().
//  - Every state transition is a single transaction. PNG files are deleted only
//    after the transaction that removed/evicted their rows committed.
//  - PRAGMA user_version carries the schema version (current: 1).
//  - active limit is qtshot::kMaxActivePins (50); history limit defaults to 100
//    and is clamped to 10..500.
class PinRepo {
public:
    static constexpr int kSchemaVersion = 1;

    PinRepo(const QString &dbFilePath, const QString &imagesDir, const QString &connectionName = QString());
    ~PinRepo();

    PinRepo(const PinRepo &) = delete;
    PinRepo &operator=(const PinRepo &) = delete;

    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const;

    QString dbFilePath() const;
    QString imagesDir() const;
    QString imagePath(const PinRecord &record) const;
    QString imagePathForFileName(const QString &fileName) const;

    void setHistoryLimit(int limit); // clamped to 10..500
    int historyLimit() const;

    // Inserts an active record. Fails (without writing) when 50 active rows
    // already exist: error is exactly
    // "活动贴图已达上限 50，请关闭或销毁部分贴图".
    bool insertNew(const PinRecord &record, QString *error = nullptr);

    std::optional<PinRecord> recordById(const QString &id, QString *error = nullptr) const;
    QVector<PinRecord> activeRecords(QString *error = nullptr) const;   // seq ASC
    QVector<PinRecord> historyRecords(QString *error = nullptr) const;  // closed_at DESC, seq DESC
    std::optional<PinRecord> latestHistory(QString *error = nullptr) const;

    int activeCount(QString *error = nullptr) const;
    int historyCount(QString *error = nullptr) const;

    // Persists mutable display attributes (position, zoom, rotation, flips,
    // opacity, topmost, locked). Never changes state, id, image or timestamps of
    // creation/closing. Rows are looked up by id; unknown id -> false.
    bool saveRecord(const PinRecord &record, QString *error = nullptr);

    // active -> history (closed_at becomes strictly newer than every existing
    // closed_at, so history order is true LIFO). Enforces the history limit and
    // deletes files of evicted oldest rows. *warning (optional) receives a
    // non-fatal note when a cache file could not be removed after commit.
    bool closeToHistory(const QString &id, QString *error = nullptr, QString *warning = nullptr);

    // Normal exit with restoreOnStartup == false: every active row (including
    // locked ones) becomes history in one transaction, then the limit is enforced.
    bool closeAllActiveToHistory(QString *error = nullptr, QString *warning = nullptr);

    // history -> active. Fails with the limit message when 50 active rows exist;
    // the history row then stays untouched.
    bool restoreFromHistory(const QString &id, QString *error = nullptr);

    // Permanently removes one row (active or history) and then its PNG. A row
    // that no longer exists -> false. If the row was removed but the PNG could
    // not be deleted, returns true and fills *warning.
    bool destroy(const QString &id, QString *error = nullptr, QString *warning = nullptr);

    // Removes every history row and then its PNG; active rows/files untouched.
    bool clearHistory(QStringList *removedIds = nullptr, QString *error = nullptr,
                      QString *warning = nullptr);

    // Deletes the oldest history rows beyond historyLimit() and their PNGs.
    bool enforceHistoryLimit(QStringList *removedIds = nullptr, QString *error = nullptr,
                             QString *warning = nullptr);

    // Helpers shared by PinManager and tests.
    static QString limitReachedMessage();
    static bool isValidStateName(const QString &state);

private:
    struct Private;
    Private *d = nullptr;
};

Q_DECLARE_METATYPE(PinRecord)
