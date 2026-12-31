#pragma once

#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>

#include "PinRecord.h"
#include "contracts/Pin.h"
#include "contracts/Types.h"

class SettingsStore;
class PinRepo;
class PinWindow;

namespace qtshot {
class IScreenService;
class IClipboardService;
class ImageOutputService;
}

// Owns every pin window and the SQLite history (active + history rows, PNG files
// under qtshot::AppPaths::pinsDir()). Implements qtshot::IPinService unchanged.
//
// Lifecycle:
//  - restoreAtStartup(): called once by AppController after SettingsStore exists.
//  - prepareForShutdown(): called once by AppController before normal exit.
//  - The destructor never mutates the database; it only releases windows.
class PinManager : public QObject, public qtshot::IPinService {
    Q_OBJECT
public:
    explicit PinManager(qtshot::IScreenService *screens,
                        qtshot::IClipboardService *clipboard,
                        qtshot::ImageOutputService *output,
                        SettingsStore *settings,
                        QObject *parent = nullptr);
    ~PinManager() override;

    bool createPin(const qtshot::PinCreateRequest &request, QString *error = nullptr) override;
    bool createPinFromClipboard(const QPointF &globalCursorLogical, QString *error = nullptr) override;
    bool restoreLastClosed(QString *error = nullptr) override;
    bool canRestore() const override;
    int activeCount() const override;
    int historyCount() const override;
    void clearHistory() override;
    void prepareForShutdown() override;
    void restoreAtStartup() override;

    // Re-reads historyLimit / quick-save directory / format / last directory
    // from SettingsStore and enforces the history limit. Connected to
    // SettingsStore::settingsChanged in the constructor; safe to call again.
    void applySettings();

    // Extensions (not required by AppController).
    PinWindow *windowForId(const QString &id) const; // nullptr unless active
    bool isStorageAvailable() const;
    QString storageError() const;

signals:
    void activeCountChanged(int count);
    void historyCountChanged(int count);
    void noticeRequested(const QString &message);
    void errorOccurred(const QString &message);

private:
    void handleCloseRequested(const QString &id);
    void handleDestroyRequested(const QString &id);
    void handleWindowNotice(const QString &message);
    void handleWindowError(const QString &message);
    bool openStorageIfNeeded();
    bool createFromPrepared(const PinRecord &record, const QImage &pixels, QString *error);
    bool commitWindowState(const PinRecord &desired, QString *error);
    PinWindow *makeWindow(const PinRecord &record, const QImage &pixels);
    bool loadPixels(const PinRecord &record, QImage *pixels, QString *error) const;
    bool restoreRecordIntoWindow(const PinRecord &record, QString *error);
    void clampAllWindows();
    void hookScreen(QObject *screen);
    void scheduleClamp();
    void releaseWindow(PinWindow *window, bool deleteLater);
    void emitCountsIfChanged(bool activeChanged, bool historyChanged);
    void shutdownWindows();
    bool writePngAtomic(const QString &fileName, const QImage &pixels, QString *error) const;

    qtshot::IScreenService *m_screens = nullptr;
    qtshot::IClipboardService *m_clipboard = nullptr;
    qtshot::ImageOutputService *m_output = nullptr;
    SettingsStore *m_settings = nullptr;
    PinRepo *m_repo = nullptr;
    QHash<QString, PinWindow *> m_windows;
    bool m_shuttingDown = false;
    bool m_startupRestored = false;
    bool m_preparedForShutdown = false;
    bool m_clampScheduled = false;
    QSet<QObject *> m_hookedScreens;
    int m_lastActiveCount = 0;
    int m_lastHistoryCount = 0;
    int m_lastHistoryLimit = 100;
    QString m_storageError; // last storage-open failure; shown when recovery is refused
};
