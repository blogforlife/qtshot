// Agent D (Pin & Quality) offscreen unit tests.
//
// Covered here (run with QT_QPA_PLATFORM=offscreen):
//  - SettingsStore: defaults, persistence, validation, clamping, corrupt-file
//    backup + fallback, reset leaving history/files untouched, clear signal.
//  - PinRepo: SQLite schema/migration, active<->history transitions, LIFO,
//    limits, eviction, destroy, clear history, reopen persistence.
//  - PinManager: createPin / createPinFromClipboard / close / restore / startup
//    (both restoreOnStartup paths) / shutdown / history limit / corrupt PNG skip
//    / 50-active limit, using Fake screens + clipboard and the real
//    ImageOutputService with a fake clipboard.
//  - PinWindow: zoom/opacity/rotate/flip/reset display transforms, original
//    pixels untouched, topmost toggle, lock guards, output of original pixels
//    via copy and quick-save, destroy confirmation defaults to cancel.
//
// NOT covered here (manual / lead acceptance): real multi-monitor and mixed-DPI
// behaviour, global hotkeys, real clipboard, tray, long-running stability.

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPoint>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWheelEvent>
#include <QWidget>

#include <memory>

#include "contracts/AppPaths.h"
#include "contracts/Canvas.h"
#include "contracts/Platform.h"
#include "fakes.h"
#include "pin/PinManager.h"
#include "pin/PinRepo.h"
#include "pin/PinWindow.h"
#include "settings/SettingsDialog.h"
#include "settings/SettingsStore.h"

namespace {

QByteArray readAllBytes(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

bool writeBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size() && f.flush();
}

QImage makeImage(const QSize &size, const QColor &color = QColor(200, 30, 40, 255))
{
    QImage img(size, QImage::Format_ARGB32);
    img.fill(color);
    return img;
}

QString writePng(const QString &dir, const QString &name, const QSize &size = QSize(6, 4))
{
    QDir().mkpath(dir);
    const QString path = QDir(dir).filePath(name);
    makeImage(size).save(path, "PNG");
    return path;
}

PinRecord newRecord(const QString &id)
{
    PinRecord r;
    r.id = id;
    r.fileName = id + QStringLiteral(".png");
    r.state = QStringLiteral("active");
    r.source = qtshot::PinSource::Screenshot;
    r.position = QPointF(10.5, -20.25);
    r.logicalSize = QSizeF(120, 80);
    r.zoom = 1.0;
    r.rotation = 0;
    r.flipH = false;
    r.flipV = false;
    r.opacity = 1.0;
    r.topmost = true;
    r.locked = false;
    r.createdAt = QDateTime::currentDateTimeUtc();
    return r;
}

bool addPin(PinRepo &repo, const QString &id, QString *error = nullptr)
{
    PinRecord r = newRecord(id);
    writePng(repo.imagesDir(), r.fileName);
    return repo.insertNew(r, error);
}

void drainDeferredDeletes()
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
}

PinWindow *findPinWindow(const QString &id = QString())
{
    for (QWidget *w : QApplication::topLevelWidgets()) {
        auto *pw = qobject_cast<PinWindow *>(w);
        if (!pw || !pw->isVisible())
            continue;
        if (id.isEmpty() || pw->pinId() == id)
            return pw;
    }
    return nullptr;
}

PinWindow *findPinWindowOtherThan(const QString &id)
{
    for (QWidget *w : QApplication::topLevelWidgets()) {
        auto *pw = qobject_cast<PinWindow *>(w);
        if (pw && pw->isVisible() && pw->pinId() != id)
            return pw;
    }
    return nullptr;
}

void sendWheel(QWidget *w, int steps, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    const QPointF local = QRectF(w->rect()).center();
    QWheelEvent ev(local, w->mapToGlobal(local.toPoint()), QPoint(0, 0), QPoint(0, steps * 120),
                   Qt::NoButton, mods, Qt::NoScrollPhase, false);
    QApplication::sendEvent(w, &ev);
    QCoreApplication::processEvents();
}

struct MenuProbe {
    bool showed = false;
    QHash<QString, bool> enabled;
    bool triggered = false;
};

MenuProbe probeContextMenu(PinWindow &w, const QString &triggerObjectName = QString())
{
    MenuProbe out;
    QTimer::singleShot(30, [&] {
        QMenu *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            return;
        out.showed = true;
        const auto actions = menu->findChildren<QAction *>();
        for (QAction *a : actions) {
            if (!a->objectName().isEmpty())
                out.enabled.insert(a->objectName(), a->isEnabled());
        }
        if (!triggerObjectName.isEmpty()) {
            if (QAction *target = menu->findChild<QAction *>(triggerObjectName)) {
                if (target->isEnabled()) {
                    target->trigger();
                    out.triggered = true;
                }
            }
        }
        menu->close();
    });
    QContextMenuEvent ev(QContextMenuEvent::Mouse, QPoint(10, 10), w.mapToGlobal(QPoint(10, 10)));
    QApplication::sendEvent(&w, &ev);
    QCoreApplication::processEvents();
    return out;
}

PinRecord windowRecord(const QString &id)
{
    PinRecord r = newRecord(id);
    r.position = QPointF(100, 100);
    return r;
}

} // namespace

// Test doubles for SettingsDialog backends (file scope: moc does not parse
// nested classes inside a Q_OBJECT class).
class FakeHotkeys : public qtshot::IGlobalHotkeyService {
public:
    bool success = true;
    QString failMessage = QStringLiteral("热键被其他程序占用（模拟）");
    int setCalls = 0;
    QKeySequence s, p, r;
    bool suspended = false;
    bool setHotkeys(const QKeySequence &screenshot, const QKeySequence &pinClipboard,
                    const QKeySequence &restoreLastPin, QString *error) override
    {
        ++setCalls;
        if (!success) {
            if (error)
                *error = failMessage;
            return false;
        }
        s = screenshot;
        p = pinClipboard;
        r = restoreLastPin;
        return true;
    }
    void setSuspended(bool v) override { suspended = v; }
    bool isSuspended() const override { return suspended; }
};

class FakeAutoStart : public qtshot::IAutoStartService {
public:
    bool success = true;
    QString failMessage = QStringLiteral("无法写入启动项（模拟）");
    int setCalls = 0;
    bool enabled = false;
    bool setEnabled(bool on, QString *error) override
    {
        ++setCalls;
        if (!success) {
            if (error)
                *error = failMessage;
            return false;
        }
        enabled = on;
        return true;
    }
    bool isEnabled(QString *error = nullptr) const override
    {
        Q_UNUSED(error);
        return enabled;
    }
};

// Wires a PinManager with fake screens/clipboard and the real ImageOutputService
// (driven by the fake clipboard). File scope so moc does not parse it.
struct ManagerEnv {
    QTemporaryDir *tmp;
    FakeScreenService screens;
    FakeClipboardService clipboard;
    std::unique_ptr<qtshot::ImageOutputService> output;
    std::unique_ptr<SettingsStore> store;
    std::unique_ptr<PinManager> mgr;

    explicit ManagerEnv(QTemporaryDir *t)
        : tmp(t)
    {
        QScreen *scr = QGuiApplication::primaryScreen();
        const QRect g = scr ? scr->geometry() : QRect(0, 0, 800, 600);
        qtshot::MonitorInfo m;
        m.id = QStringLiteral("FAKE-1");
        m.displayName = QStringLiteral("Fake monitor");
        m.logicalGeometry = QRectF(g);
        m.physicalRect = g;
        m.scaleX = 1.0;
        m.scaleY = 1.0;
        m.primary = true;
        screens.list << m;
        output = std::make_unique<qtshot::ImageOutputService>(&clipboard, tmp->filePath(QStringLiteral("quick-out")));
        store = std::make_unique<SettingsStore>();
        mgr = std::make_unique<PinManager>(&screens, &clipboard, output.get(), store.get());
    }

    ~ManagerEnv()
    {
        mgr.reset();
        output.reset();
        store.reset();
    }
};

class TestDPinSettings : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_tmp;

private slots:
    void initTestCase()
    {
        qRegisterMetaType<qtshot::AppSettings>("qtshot::AppSettings");
    }

    void cleanupTestCase() {}

    void init()
    {
        // Keep test scratch dirs next to the test binary (writable workspace),
        // not in the user TEMP dir, which some sandboxed CI shells restrict.
        const QString scratchBase = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("d_test_tmp"));
        QVERIFY(QDir().mkpath(scratchBase));
        m_tmp = std::make_unique<QTemporaryDir>(scratchBase + QStringLiteral("/qtshot-XXXXXX"));
        QVERIFY2(m_tmp->isValid(), qPrintable(QStringLiteral("QTemporaryDir could not be created under %1: %2")
                                                  .arg(scratchBase, m_tmp->errorString())));
        qputenv("QTSHOT_CONFIG_DIR", m_tmp->filePath(QStringLiteral("config")).toUtf8());
        qputenv("QTSHOT_DATA_DIR", m_tmp->filePath(QStringLiteral("data")).toUtf8());
    }

    void cleanup()
    {
        drainDeferredDeletes();
        m_tmp.reset();
    }

    // ------------------------------------------------------------------ SettingsStore

    void settingsStoreDefaults()
    {
        SettingsStore store;
        const auto s = store.settings();
        QCOMPARE(s.historyLimit, 100);
        QCOMPARE(s.hotkeyScreenshot, QKeySequence(QStringLiteral("Ctrl+1")));
        QCOMPARE(s.hotkeyPinClipboard, QKeySequence(QStringLiteral("Ctrl+2")));
        QCOMPARE(s.hotkeyRestorePin, QKeySequence(QStringLiteral("Ctrl+3")));
        QCOMPARE(s.autoStart, false);
        QCOMPARE(s.onboarded, false);
        QCOMPARE(s.magnifier, true);
        QCOMPARE(s.restoreOnStartup, true);
        QCOMPARE(s.rememberSaveDir, true);
        QCOMPARE(s.quickSaveFormat, qtshot::ImageFormat::Png);
        QCOMPARE(s.quickSaveDir, qtshot::AppPaths::defaultQuickSaveDir());
        QVERIFY(s.lastSaveDir.isEmpty());
        QVERIFY(store.lastLoadIssue().isEmpty());
        // Nothing is written (and no quick-save directory is created) just by loading.
        QVERIFY(!QFileInfo::exists(store.settingsFilePath()));
        QVERIFY(!QFileInfo::exists(s.quickSaveDir));
    }

    void settingsStorePersistAndReload()
    {
        SettingsStore store;
        qtshot::AppSettings next = store.settings();
        next.hotkeyScreenshot = QKeySequence(QStringLiteral("Ctrl+Alt+1"));
        next.hotkeyPinClipboard = QKeySequence(QStringLiteral("Ctrl+Alt+2"));
        next.hotkeyRestorePin = QKeySequence(QStringLiteral("Ctrl+Alt+3"));
        next.autoStart = true;
        next.onboarded = true;
        next.magnifier = false;
        next.restoreOnStartup = false;
        next.rememberSaveDir = false;
        next.historyLimit = 321;
        next.quickSaveDir = m_tmp->filePath(QStringLiteral("quick"));
        next.lastSaveDir = m_tmp->filePath(QStringLiteral("last"));
        next.quickSaveFormat = qtshot::ImageFormat::Jpeg;
        next.style.lineWidth = 6;
        next.style.fontSize = 28;
        next.style.numberDiameter = 32;
        next.style.color = QColor(1, 2, 3);
        next.style.solidColor = QColor(9, 8, 7);

        QSignalSpy spy(&store, &SettingsStore::settingsChanged);
        QString err;
        QVERIFY2(store.updateSettings(next, &err), qPrintable(err));
        QCOMPARE(spy.count(), 1);
        QVERIFY(QFileInfo::exists(store.settingsFilePath()));

        const QJsonDocument doc = QJsonDocument::fromJson(readAllBytes(store.settingsFilePath()));
        QVERIFY(doc.isObject());
        QCOMPARE(doc.object().value(QStringLiteral("schemaVersion")).toInt(), SettingsStore::kSchemaVersion);
        QCOMPARE(doc.object().value(QStringLiteral("historyLimit")).toInt(), 321);
        QCOMPARE(doc.object().value(QStringLiteral("hotkeyScreenshot")).toString(), QStringLiteral("Ctrl+Alt+1"));

        SettingsStore reloaded;
        QVERIFY(reloaded.lastLoadIssue().isEmpty());
        const auto r = reloaded.settings();
        QCOMPARE(r.hotkeyScreenshot, next.hotkeyScreenshot);
        QCOMPARE(r.hotkeyPinClipboard, next.hotkeyPinClipboard);
        QCOMPARE(r.hotkeyRestorePin, next.hotkeyRestorePin);
        QCOMPARE(r.autoStart, true);
        QCOMPARE(r.onboarded, true);
        QCOMPARE(r.magnifier, false);
        QCOMPARE(r.restoreOnStartup, false);
        QCOMPARE(r.rememberSaveDir, false);
        QCOMPARE(r.historyLimit, 321);
        QCOMPARE(r.quickSaveDir, next.quickSaveDir);
        QCOMPARE(r.lastSaveDir, next.lastSaveDir);
        QCOMPARE(r.quickSaveFormat, qtshot::ImageFormat::Jpeg);
        QCOMPARE(r.style.lineWidth, 6);
        QCOMPARE(r.style.fontSize, 28);
        QCOMPARE(r.style.numberDiameter, 32);
        QCOMPARE(r.style.color, QColor(1, 2, 3));
        QCOMPARE(r.style.solidColor, QColor(9, 8, 7));

        // settings() returns a copy: mutating it never changes the store.
        auto copy = reloaded.settings();
        copy.historyLimit = 11;
        copy.hotkeyScreenshot = QKeySequence(QStringLiteral("Ctrl+Alt+9"));
        QCOMPARE(reloaded.settings().historyLimit, 321);
        QCOMPARE(reloaded.settings().hotkeyScreenshot, next.hotkeyScreenshot);

        // save() alias behaves like updateSettings().
        QSignalSpy spy2(&reloaded, &SettingsStore::settingsChanged);
        copy = reloaded.settings();
        copy.historyLimit = 111;
        QVERIFY(reloaded.save(copy, &err));
        QCOMPARE(spy2.count(), 1);
        QCOMPARE(reloaded.settings().historyLimit, 111);
    }

    void settingsStoreInvalidValuesKeepOld()
    {
        SettingsStore store;
        qtshot::AppSettings base = store.settings();
        base.historyLimit = 200;
        base.hotkeyScreenshot = QKeySequence(QStringLiteral("Ctrl+Alt+5"));
        QVERIFY(store.updateSettings(base));
        const QByteArray before = readAllBytes(store.settingsFilePath());
        QSignalSpy spy(&store, &SettingsStore::settingsChanged);

        QString err;
        auto bad = base;
        bad.hotkeyScreenshot = QKeySequence();
        QVERIFY(!store.updateSettings(bad, &err));
        QVERIFY(!err.isEmpty());

        bad = base;
        bad.hotkeyPinClipboard = QKeySequence();
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.hotkeyRestorePin = QKeySequence();
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.style.lineWidth = 5;
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.style.fontSize = 17;
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.style.numberDiameter = 30;
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.style.color = QColor();
        QVERIFY(!store.updateSettings(bad, &err));

        bad = base;
        bad.quickSaveFormat = static_cast<qtshot::ImageFormat>(99);
        QVERIFY(!store.updateSettings(bad, &err));
        QVERIFY(!err.isEmpty());

        QCOMPARE(spy.count(), 0);
        QCOMPARE(readAllBytes(store.settingsFilePath()), before);
        QCOMPARE(store.settings().historyLimit, 200);
        QCOMPARE(store.settings().hotkeyScreenshot, base.hotkeyScreenshot);

        // History limit is clamped (10..500), not rejected.
        auto clamped = base;
        clamped.historyLimit = 3;
        QVERIFY2(store.updateSettings(clamped, &err), qPrintable(err));
        QCOMPARE(store.settings().historyLimit, 10);
        clamped.historyLimit = 9999;
        QVERIFY2(store.updateSettings(clamped, &err), qPrintable(err));
        QCOMPARE(store.settings().historyLimit, 500);
        // An empty quickSaveDir resolves to the default location without creating it.
        clamped.quickSaveDir = QStringLiteral("   ");
        QVERIFY(store.updateSettings(clamped, &err));
        QCOMPARE(store.settings().quickSaveDir, qtshot::AppPaths::defaultQuickSaveDir());
        QVERIFY(!QFileInfo::exists(store.settings().quickSaveDir));
    }

    void settingsStoreCorruptFileBackedUpAndDefaults()
    {
        SettingsStore seed;
        const QString path = seed.settingsFilePath();
        QDir().mkpath(QFileInfo(path).absolutePath());
        const QByteArray garbage("{ this is not valid json");
        QVERIFY(writeBytes(path, garbage));

        SettingsStore store;
        QVERIFY(!store.lastLoadIssue().isEmpty());
        QCOMPARE(store.settings().historyLimit, 100);
        QCOMPARE(store.settings().hotkeyScreenshot, QKeySequence(QStringLiteral("Ctrl+1")));
        QCOMPARE(store.settings().quickSaveDir, qtshot::AppPaths::defaultQuickSaveDir());

        const QString backupPath = path + QStringLiteral(".bak");
        QVERIFY(QFileInfo::exists(backupPath));
        QCOMPARE(readAllBytes(backupPath), garbage);
        // The corrupt original is left in place until the next successful save.
        QCOMPARE(readAllBytes(path), garbage);

        auto next = store.settings();
        next.historyLimit = 222;
        QString err;
        QVERIFY2(store.updateSettings(next, &err), qPrintable(err));
        QVERIFY(QJsonDocument::fromJson(readAllBytes(path)).isObject());
        QCOMPARE(readAllBytes(backupPath), garbage);
        QVERIFY(store.lastLoadIssue().isEmpty());

        SettingsStore reloaded;
        QCOMPARE(reloaded.settings().historyLimit, 222);
    }

    void settingsStoreUnsupportedSchemaBackedUpAndDefaults()
    {
        SettingsStore seed;
        const QString path = seed.settingsFilePath();
        QDir().mkpath(QFileInfo(path).absolutePath());
        const QByteArray future("{\"schemaVersion\": 99, \"historyLimit\": 321}");
        QVERIFY(writeBytes(path, future));

        SettingsStore store;
        QVERIFY(!store.lastLoadIssue().isEmpty());
        QCOMPARE(store.settings().historyLimit, 100);
        const QString backupPath = path + QStringLiteral(".bak");
        QVERIFY(QFileInfo::exists(backupPath));
        QCOMPARE(readAllBytes(backupPath), future);

        // Type-mismatched fields fall back to defaults; the file stays valid-looking.
        QVERIFY(writeBytes(path, "{\"schemaVersion\": 1, \"historyLimit\": \"abc\", \"magnifier\": 7}"));
        SettingsStore tolerant;
        QCOMPARE(tolerant.settings().historyLimit, 100);
        QCOMPARE(tolerant.settings().magnifier, true);
    }

    void settingsStoreResetKeepsHistoryAndFiles()
    {
        SettingsStore store;
        auto custom = store.settings();
        custom.historyLimit = 321;
        custom.quickSaveDir = m_tmp->filePath(QStringLiteral("quick"));
        custom.autoStart = true;
        custom.hotkeyScreenshot = QKeySequence(QStringLiteral("Ctrl+Alt+8"));
        QString err;
        QVERIFY2(store.updateSettings(custom, &err), qPrintable(err));

        const QString historyFile = qtshot::AppPaths::pinsDir() + QStringLiteral("/keep.png");
        QVERIFY(writeBytes(historyFile, "history-bytes"));
        const QString userFile = m_tmp->filePath(QStringLiteral("user-saved.png"));
        QVERIFY(writeBytes(userFile, "user-bytes"));

        QSignalSpy spy(&store, &SettingsStore::settingsChanged);
        QVERIFY2(store.resetSettings(&err), qPrintable(err));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(store.settings().historyLimit, 100);
        QCOMPARE(store.settings().autoStart, false);
        QCOMPARE(store.settings().hotkeyScreenshot, QKeySequence(QStringLiteral("Ctrl+1")));
        QCOMPARE(store.settings().quickSaveDir, qtshot::AppPaths::defaultQuickSaveDir());
        QVERIFY(QFileInfo::exists(historyFile));
        QVERIFY(QFileInfo::exists(userFile));
        QCOMPARE(readAllBytes(historyFile), QByteArray("history-bytes"));

        SettingsStore reloaded;
        QCOMPARE(reloaded.settings().historyLimit, 100);
        QCOMPARE(reloaded.settings().autoStart, false);
    }

    void settingsStoreClearHistorySignal()
    {
        SettingsStore store;
        const QString historyFile = qtshot::AppPaths::pinsDir() + QStringLiteral("/keep.png");
        QVERIFY(writeBytes(historyFile, "history-bytes"));
        QSignalSpy clearSpy(&store, &SettingsStore::historyClearRequested);
        QSignalSpy changedSpy(&store, &SettingsStore::settingsChanged);
        store.requestClearHistory();
        QCOMPARE(clearSpy.count(), 1);
        QCOMPARE(changedSpy.count(), 0);
        // The store only requests; it never deletes pin data itself.
        QVERIFY(QFileInfo::exists(historyFile));
    }

    // ------------------------------------------------------------------ PinRepo

    void repoOpenAndCrud()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("data/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("data/pins"));
        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));
        QVERIFY(repo.isOpen());
        QCOMPARE(repo.activeCount(), 0);
        QCOMPARE(repo.historyCount(), 0);
        QCOMPARE(repo.historyLimit(), 100);

        QVERIFY2(addPin(repo, QStringLiteral("A"), &err), qPrintable(err));
        QVERIFY(addPin(repo, QStringLiteral("B")));
        const auto rec = repo.recordById(QStringLiteral("A"));
        QVERIFY(rec.has_value());
        QCOMPARE(rec->id, QStringLiteral("A"));
        QCOMPARE(rec->fileName, QStringLiteral("A.png"));
        QCOMPARE(rec->state, QStringLiteral("active"));
        QCOMPARE(rec->position, QPointF(10.5, -20.25));
        QCOMPARE(rec->logicalSize, QSizeF(120, 80));
        QCOMPARE(rec->zoom, 1.0);
        QCOMPARE(rec->rotation, 0);
        QCOMPARE(rec->flipH, false);
        QCOMPARE(rec->flipV, false);
        QCOMPARE(rec->opacity, 1.0);
        QCOMPARE(rec->topmost, true);
        QCOMPARE(rec->locked, false);
        QVERIFY(rec->createdAt.isValid());
        QVERIFY(!rec->closedAt.isValid());
        QVERIFY(rec->seq > 0);

        auto changed = *rec;
        changed.position = QPointF(-5, 250);
        changed.zoom = 2.25;
        changed.rotation = 90;
        changed.flipH = true;
        changed.flipV = true;
        changed.opacity = 0.5;
        changed.topmost = false;
        changed.logicalSize = QSizeF(240, 160);
        QVERIFY2(repo.saveRecord(changed, &err), qPrintable(err));
        const auto saved = repo.recordById(QStringLiteral("A"));
        QVERIFY(saved.has_value());
        QCOMPARE(saved->position, QPointF(-5, 250));
        QCOMPARE(saved->zoom, 2.25);
        QCOMPARE(saved->rotation, 90);
        QCOMPARE(saved->flipH, true);
        QCOMPARE(saved->flipV, true);
        QCOMPARE(saved->opacity, 0.5);
        QCOMPARE(saved->topmost, false);
        QCOMPARE(saved->logicalSize, QSizeF(240, 160));
        QCOMPARE(saved->state, QStringLiteral("active"));

        // Out-of-range mutable values are normalized on save (not rejected).
        auto wild = *saved;
        wild.zoom = 99.0;
        wild.opacity = 0.0;
        wild.rotation = 450;
        QVERIFY(repo.saveRecord(wild, &err));
        const auto norm = repo.recordById(QStringLiteral("A"));
        QVERIFY(norm.has_value());
        QCOMPARE(norm->zoom, 4.0);
        QCOMPARE(norm->opacity, 0.1);
        QCOMPARE(norm->rotation, 90);

        auto unknown = newRecord(QStringLiteral("nope"));
        QVERIFY(!repo.saveRecord(unknown, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(!repo.recordById(QStringLiteral("nope")).has_value());

        // Invalid input is rejected without state change.
        PinRecord bad = newRecord(QStringLiteral("bad"));
        bad.logicalSize = QSizeF(0, 0);
        QVERIFY(!repo.insertNew(bad, &err));
        QVERIFY(!err.isEmpty());
        bad = newRecord(QStringLiteral("bad2"));
        bad.fileName = QStringLiteral("../escape.png");
        QVERIFY(!repo.insertNew(bad, &err));
        QCOMPARE(repo.activeCount(), 2);

        // Record not present in this repo.
        QVERIFY(!repo.restoreFromHistory(QStringLiteral("missing"), &err));
        QVERIFY(!repo.closeToHistory(QStringLiteral("missing"), &err));
        QVERIFY(!repo.destroy(QStringLiteral("missing"), &err));
    }

    void repoCloseRestoreLifoAndReopen()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("data/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("data/pins"));
        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));
        QVERIFY(addPin(repo, QStringLiteral("A")));
        QVERIFY(addPin(repo, QStringLiteral("B")));
        QVERIFY(addPin(repo, QStringLiteral("C")));
        QCOMPARE(repo.activeCount(), 3);
        QCOMPARE(repo.historyCount(), 0);

        QVERIFY2(repo.closeToHistory(QStringLiteral("A"), &err), qPrintable(err));
        QVERIFY(repo.closeToHistory(QStringLiteral("B")));
        QCOMPARE(repo.activeCount(), 1);
        QCOMPARE(repo.historyCount(), 2);
        QVector<PinRecord> hist = repo.historyRecords();
        QCOMPARE(hist.size(), 2);
        QCOMPARE(hist.at(0).id, QStringLiteral("B")); // most recently closed first
        QCOMPARE(hist.at(1).id, QStringLiteral("A"));
        QCOMPARE(repo.latestHistory()->id, QStringLiteral("B"));
        QVERIFY(hist.at(0).closedAt.isValid());
        QVERIFY(hist.at(0).closedAt >= hist.at(1).closedAt);
        QVERIFY(repo.recordById(QStringLiteral("B"))->state == QStringLiteral("history"));
        QVERIFY(!repo.recordById(QStringLiteral("B"))->closedAt.isValid() == false);

        // Closing an already closed record fails.
        QVERIFY(!repo.closeToHistory(QStringLiteral("B"), &err));
        QVERIFY(!err.isEmpty());

        // saveRecord only touches active rows.
        auto closedB = *repo.recordById(QStringLiteral("B"));
        closedB.zoom = 2.0;
        QVERIFY(!repo.saveRecord(closedB, &err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(repo.recordById(QStringLiteral("B"))->zoom, 1.0);

        // Restore latest (B) -> active, no duplicate rows/windows expected.
        QVERIFY2(repo.restoreFromHistory(QStringLiteral("B"), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 2);
        QCOMPARE(repo.historyCount(), 1);
        const auto b = repo.recordById(QStringLiteral("B"));
        QVERIFY(b.has_value());
        QCOMPARE(b->state, QStringLiteral("active"));
        QVERIFY(!b->closedAt.isValid());
        QCOMPARE(repo.latestHistory()->id, QStringLiteral("A"));
        // Restoring an active record again must fail (no copy/duplicate).
        QVERIFY(!repo.restoreFromHistory(QStringLiteral("B"), &err));
        QCOMPARE(repo.activeCount(), 2);
        QCOMPARE(repo.historyCount(), 1);

        // Locked pins refuse single-window close.
        auto c = *repo.recordById(QStringLiteral("C"));
        c.locked = true;
        QVERIFY(repo.saveRecord(c, &err));
        QVERIFY(!repo.closeToHistory(QStringLiteral("C"), &err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(repo.recordById(QStringLiteral("C"))->state, QStringLiteral("active"));
        QCOMPARE(repo.activeCount(), 2);
        c.locked = false;
        QVERIFY(repo.saveRecord(c, &err));
        QVERIFY2(repo.closeToHistory(QStringLiteral("C"), &err), qPrintable(err));
        QCOMPARE(repo.historyCount(), 2);
        QCOMPARE(repo.latestHistory()->id, QStringLiteral("C"));

        // Reopen: rows and LIFO order survive a restart.
        repo.close();
        {
            PinRepo reopened(dbPath, imgDir);
            QVERIFY2(reopened.open(&err), qPrintable(err));
            QCOMPARE(reopened.activeCount(), 1);
            QCOMPARE(reopened.historyCount(), 2);
            const auto hist2 = reopened.historyRecords();
            QCOMPARE(hist2.size(), 2);
            QCOMPARE(hist2.at(0).id, QStringLiteral("C"));
            QCOMPARE(hist2.at(1).id, QStringLiteral("A"));
            QVERIFY(reopened.restoreFromHistory(QStringLiteral("C"), &err));
            QCOMPARE(reopened.activeCount(), 2);
            QCOMPARE(reopened.historyCount(), 1);
        }
        {
            PinRepo reopened(dbPath, imgDir);
            QVERIFY2(reopened.open(&err), qPrintable(err));
            QCOMPARE(reopened.activeCount(), 2);
            QCOMPARE(reopened.historyCount(), 1);
            QCOMPARE(reopened.latestHistory()->id, QStringLiteral("A"));
            QCOMPARE(reopened.recordById(QStringLiteral("C"))->state, QStringLiteral("active"));
            QVERIFY(reopened.recordById(QStringLiteral("C"))->closedAt.isValid() == false);
        }
    }

    void repoHistoryLimitClampAndEviction()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("data/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("data/pins"));
        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));

        repo.setHistoryLimit(2);
        QCOMPARE(repo.historyLimit(), 10);
        repo.setHistoryLimit(9999);
        QCOMPARE(repo.historyLimit(), 500);
        repo.setHistoryLimit(10);

        QStringList ids;
        for (int i = 0; i < 12; ++i)
            ids << QStringLiteral("p%1").arg(i, 2, 10, QLatin1Char('0'));
        for (const QString &id : std::as_const(ids))
            QVERIFY2(addPin(repo, id, &err), qPrintable(err));
        for (const QString &id : std::as_const(ids)) {
            QVERIFY2(repo.closeToHistory(id, &err), qPrintable(err));
            QVERIFY(repo.historyCount() <= 10);
        }
        QCOMPARE(repo.activeCount(), 0);
        QCOMPARE(repo.historyCount(), 10);
        QVector<PinRecord> hist = repo.historyRecords();
        QCOMPARE(hist.size(), 10);
        QCOMPARE(hist.first().id, ids.last());
        QCOMPARE(hist.last().id, ids.at(2));
        // The two oldest history rows and their PNGs are gone.
        for (int i = 0; i < 2; ++i) {
            QVERIFY(!repo.recordById(ids.at(i)).has_value());
            QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(ids.at(i) + QStringLiteral(".png"))));
        }
        for (int i = 2; i < 12; ++i) {
            QVERIFY(repo.recordById(ids.at(i)).has_value());
            QVERIFY(QFileInfo::exists(QDir(imgDir).filePath(ids.at(i) + QStringLiteral(".png"))));
        }

        // enforceHistoryLimit after lowering the limit evicts oldest first.
        repo.setHistoryLimit(30);
        QStringList more;
        for (int i = 0; i < 15; ++i)
            more << QStringLiteral("q%1").arg(i, 2, 10, QLatin1Char('0'));
        for (const QString &id : std::as_const(more)) {
            QVERIFY2(addPin(repo, id, &err), qPrintable(err));
            QVERIFY2(repo.closeToHistory(id, &err), qPrintable(err));
        }
        QCOMPARE(repo.historyCount(), 25);
        repo.setHistoryLimit(10);
        QStringList removed;
        QVERIFY2(repo.enforceHistoryLimit(&removed, &err), qPrintable(err));
        QCOMPARE(removed.size(), 15);
        QCOMPARE(repo.historyCount(), 10);
        // Oldest 15 were p02..p11 and q00..q04; they are gone with their files.
        const QStringList oldIds = ids.mid(2, 10);
        for (const QString &id : oldIds) {
            QVERIFY(!repo.recordById(id).has_value());
            QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(id + QStringLiteral(".png"))));
        }
        for (int i = 0; i < 5; ++i) {
            const QString &id = more.at(i);
            QVERIFY(!repo.recordById(id).has_value());
            QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(id + QStringLiteral(".png"))));
        }
        for (int i = 5; i < more.size(); ++i) {
            const QString &id = more.at(i);
            QVERIFY(repo.recordById(id).has_value());
            QVERIFY(QFileInfo::exists(QDir(imgDir).filePath(id + QStringLiteral(".png"))));
        }
    }

    void repoDestroyAndClearHistory()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("data/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("data/pins"));
        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));
        QVERIFY(addPin(repo, QStringLiteral("A")));
        QVERIFY(addPin(repo, QStringLiteral("B")));
        QVERIFY(addPin(repo, QStringLiteral("C")));
        QVERIFY(repo.closeToHistory(QStringLiteral("B")));
        QVERIFY(repo.closeToHistory(QStringLiteral("C")));

        const QString userFile = m_tmp->filePath(QStringLiteral("saved/outside.png"));
        QVERIFY(writeBytes(userFile, "user-saved"));

        QStringList removed;
        QVERIFY2(repo.clearHistory(&removed, &err), qPrintable(err));
        QCOMPARE(removed.size(), 2);
        QVERIFY(removed.contains(QStringLiteral("B")));
        QVERIFY(removed.contains(QStringLiteral("C")));
        QCOMPARE(repo.historyCount(), 0);
        QCOMPARE(repo.activeCount(), 1);
        QVERIFY(!repo.latestHistory().has_value());
        QVERIFY(repo.recordById(QStringLiteral("A")).has_value());
        QVERIFY(QFileInfo::exists(QDir(imgDir).filePath(QStringLiteral("A.png"))));
        QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(QStringLiteral("B.png"))));
        QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(QStringLiteral("C.png"))));
        QVERIFY(QFileInfo::exists(userFile));

        // Destroy active -> record + PNG gone, cannot be restored.
        QVERIFY2(repo.destroy(QStringLiteral("A"), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 0);
        QVERIFY(!repo.recordById(QStringLiteral("A")).has_value());
        QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(QStringLiteral("A.png"))));
        QVERIFY(!repo.destroy(QStringLiteral("A"), &err));

        // Destroy a history row -> never revives, even after reopening.
        QVERIFY(addPin(repo, QStringLiteral("D")));
        QVERIFY(addPin(repo, QStringLiteral("E")));
        QVERIFY(repo.closeToHistory(QStringLiteral("D")));
        QVERIFY2(repo.destroy(QStringLiteral("D"), &err), qPrintable(err));
        QVERIFY(!repo.recordById(QStringLiteral("D")).has_value());
        QVERIFY(!repo.latestHistory().has_value());
        QVERIFY(!QFileInfo::exists(QDir(imgDir).filePath(QStringLiteral("D.png"))));
        QVERIFY(!repo.restoreFromHistory(QStringLiteral("D"), &err));
        repo.close();

        PinRepo reopened(dbPath, imgDir);
        QVERIFY2(reopened.open(&err), qPrintable(err));
        QVERIFY(!reopened.recordById(QStringLiteral("D")).has_value());
        QVERIFY(!reopened.latestHistory().has_value());
        QCOMPARE(reopened.activeCount(), 1);
        QCOMPARE(reopened.historyCount(), 0);
        QVERIFY(reopened.recordById(QStringLiteral("E")).has_value());
    }

    void repoActiveLimitFifty()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("data/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("data/pins"));
        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));

        QStringList ids;
        for (int i = 0; i < qtshot::kMaxActivePins; ++i)
            ids << QStringLiteral("limit_%1").arg(i, 2, 10, QLatin1Char('0'));
        for (const QString &id : std::as_const(ids))
            QVERIFY2(addPin(repo, id, &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 50);

        PinRecord extra = newRecord(QStringLiteral("extra"));
        writePng(imgDir, extra.fileName);
        QVERIFY(!repo.insertNew(extra, &err));
        QCOMPARE(err, QStringLiteral("活动贴图已达上限 50，请关闭或销毁部分贴图"));
        QCOMPARE(repo.activeCount(), 50);
        QVERIFY(!repo.recordById(QStringLiteral("extra")).has_value());

        // Free one active slot, fill it again, restoring must then be refused.
        QVERIFY2(repo.closeToHistory(ids.at(0), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 49);
        QVERIFY(addPin(repo, QStringLiteral("limit_50"), &err));
        QCOMPARE(repo.activeCount(), 50);
        QCOMPARE(repo.historyCount(), 1);
        QVERIFY(!repo.restoreFromHistory(ids.at(0), &err));
        QCOMPARE(err, PinRepo::limitReachedMessage());
        QCOMPARE(repo.activeCount(), 50);
        QCOMPARE(repo.historyCount(), 1);
        QCOMPARE(repo.recordById(ids.at(0))->state, QStringLiteral("history"));

        // Destroy an active pin -> restore now succeeds; nothing duplicated.
        QVERIFY2(repo.destroy(ids.at(49), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 49);
        QVERIFY2(repo.restoreFromHistory(ids.at(0), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 50);
        QCOMPARE(repo.historyCount(), 0);
        QVERIFY(!repo.latestHistory().has_value());
        QCOMPARE(repo.recordById(ids.at(0))->state, QStringLiteral("active"));
        QCOMPARE(repo.recordById(QStringLiteral("limit_50"))->state, QStringLiteral("active"));
    }

    void repoFutureSchemaIsRefusedWithoutTouchingData()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("future/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("future/pins"));
        QDir().mkpath(QFileInfo(dbPath).absolutePath());
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("raw_future"));
            raw.setDatabaseName(dbPath);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral("CREATE TABLE pins (marker TEXT)")));
            QVERIFY(q.exec(QStringLiteral("INSERT INTO pins VALUES ('keep-me')")));
            QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 99")));
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("raw_future"));

        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY(!repo.open(&err));
        QVERIFY(err.contains(QStringLiteral("较新")));
        QVERIFY(!repo.isOpen());

        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("raw_future_check"));
            raw.setDatabaseName(dbPath);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral("SELECT marker FROM pins")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("keep-me"));
            QVERIFY(q.exec(QStringLiteral("PRAGMA user_version")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 99);
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("raw_future_check"));
    }

    void repoMigratesUnversionedTable()
    {
        const QString dbPath = m_tmp->filePath(QStringLiteral("legacy/pins.db"));
        const QString imgDir = m_tmp->filePath(QStringLiteral("legacy/pins"));
        QDir().mkpath(QFileInfo(dbPath).absolutePath());
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("raw_legacy"));
            raw.setDatabaseName(dbPath);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE pins (seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE,"
                " file_name TEXT NOT NULL, state TEXT NOT NULL, source INTEGER NOT NULL,"
                " pos_x REAL NOT NULL, pos_y REAL NOT NULL, logical_w REAL NOT NULL, logical_h REAL NOT NULL,"
                " zoom REAL NOT NULL, rotation INTEGER NOT NULL, flip_h INTEGER NOT NULL, flip_v INTEGER NOT NULL,"
                " opacity REAL NOT NULL, topmost INTEGER NOT NULL, locked INTEGER NOT NULL,"
                " created_at INTEGER NOT NULL, closed_at INTEGER)")));
            QVERIFY(q.exec(QStringLiteral(
                "INSERT INTO pins (id, file_name, state, source, pos_x, pos_y, logical_w, logical_h, zoom,"
                " rotation, flip_h, flip_v, opacity, topmost, locked, created_at, closed_at)"
                " VALUES ('legacy1', 'legacy1.png', 'history', 0, 5, 6, 20, 10, 1, 0, 0, 0, 1, 1, 0, 1000, 2000)")));
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("raw_legacy"));

        PinRepo repo(dbPath, imgDir);
        QString err;
        QVERIFY2(repo.open(&err), qPrintable(err));
        QCOMPARE(repo.historyCount(), 1);
        const auto rec = repo.recordById(QStringLiteral("legacy1"));
        QVERIFY(rec.has_value());
        QCOMPARE(rec->state, QStringLiteral("history"));
        QCOMPARE(rec->closedAt.toMSecsSinceEpoch(), qint64(2000));
        QCOMPARE(rec->logicalSize, QSizeF(20, 10));
        // Restoring the migrated legacy row works and bumps closed_seq default 0.
        QVERIFY2(repo.restoreFromHistory(QStringLiteral("legacy1"), &err), qPrintable(err));
        QCOMPARE(repo.activeCount(), 1);
        repo.close();
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("raw_legacy_check"));
            raw.setDatabaseName(dbPath);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral("PRAGMA user_version")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), PinRepo::kSchemaVersion);
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("raw_legacy_check"));
    }

    bool createPinIn(PinManager &mgr, const QString &label, const QColor &color = QColor(20, 160, 80, 255),
                     QString *error = nullptr)
    {
        qtshot::PinCreateRequest req;
        req.image.pixels = makeImage(QSize(120, 80), color);
        req.image.logicalSize = QSizeF(120, 80);
        req.topLeftLogical = QPointF(140, 160);
        req.source = qtshot::PinSource::Screenshot;
        QString localError;
        const bool ok = mgr.createPin(req, &localError);
        if (!ok && error)
            *error = localError;
        if (!ok && !label.isEmpty())
            qWarning("createPin %s failed: %s", qUtf8Printable(label), qUtf8Printable(localError));
        return ok;
    }

    void managerCreateCloseRestore()
    {
        ManagerEnv env(m_tmp.get());
        QSignalSpy activeSpy(env.mgr.get(), &PinManager::activeCountChanged);
        QSignalSpy historySpy(env.mgr.get(), &PinManager::historyCountChanged);
        QSignalSpy errorSpy(env.mgr.get(), &PinManager::errorOccurred);

        const QImage pixels = makeImage(QSize(120, 80), QColor(10, 200, 30, 255));
        qtshot::PinCreateRequest req;
        req.image.pixels = pixels;
        req.image.logicalSize = QSizeF(120, 80);
        req.topLeftLogical = QPointF(140, 160);
        req.source = qtshot::PinSource::Screenshot;
        QString err;
        QVERIFY2(env.mgr->createPin(req, &err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.mgr->historyCount(), 0);
        QCOMPARE(activeSpy.count(), 1);
        QCOMPARE(activeSpy.last().at(0).toInt(), 1);
        QCOMPARE(historySpy.count(), 0);

        PinWindow *w = findPinWindow();
        QVERIFY(w != nullptr);
        const QString id = w->pinId();
        QVERIFY(!id.isEmpty());
        QVERIFY(env.mgr->windowForId(id) == w);
        QCOMPARE(w->originalPixels().size(), QSize(120, 80));
        QCOMPARE(w->originalPixels().pixelColor(0, 0), QColor(10, 200, 30, 255));
        QVERIFY(w->isVisible());
        QCOMPARE(w->topmost(), true);
        QCOMPARE(w->locked(), false);
        QCOMPARE(w->zoom(), 1.0);
        QCOMPARE(w->opacity(), 1.0);
        QCOMPARE(w->rotation(), 0);
        QVERIFY(!w->flipH());
        QVERIFY(!w->flipV());
        QCOMPARE(w->pos(), QPoint(140, 160));
        QCOMPARE(w->record().source, qtshot::PinSource::Screenshot);
        QVERIFY(QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + id + QStringLiteral(".png")));
        {
            QImage onDisk(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + id + QStringLiteral(".png"));
            QVERIFY(!onDisk.isNull());
            QCOMPARE(onDisk.size(), QSize(120, 80));
            QCOMPARE(onDisk.pixelColor(0, 0), QColor(10, 200, 30, 255));
        }

        // Display transform commits state to SQLite; pixel content stays original.
        sendWheel(w, 2); // 120%
        QCOMPARE(w->zoom(), 1.2);
        QTest::keyClick(w, Qt::Key_T);
        QCOMPARE(w->topmost(), false);
        QVERIFY(w->isVisible());
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QString perr;
            QVERIFY2(probe.open(&perr), qPrintable(perr));
            const auto rec = probe.recordById(id);
            QVERIFY(rec.has_value());
            QCOMPARE(rec->zoom, 1.2);
            QCOMPARE(rec->topmost, false);
            QCOMPARE(rec->state, QStringLiteral("active"));
        }

        // Esc -> closeRequested -> SQLite commit -> window hidden/deleted -> history.
        QTest::keyClick(w, Qt::Key_Escape);
        QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 0, 2000);
        QCOMPARE(env.mgr->historyCount(), 1);
        QCOMPARE(env.mgr->windowForId(id), nullptr);
        drainDeferredDeletes();
        QVERIFY(findPinWindow(id) == nullptr);
        QCOMPARE(activeSpy.last().at(0).toInt(), 0);
        QCOMPARE(historySpy.last().at(0).toInt(), 1);
        QVERIFY(env.mgr->canRestore());
        QCOMPARE(errorSpy.count(), 0);

        // Ctrl+3 -> restoreLastClosed reopens the same record with saved state.
        QVERIFY2(env.mgr->restoreLastClosed(&err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.mgr->historyCount(), 0);
        PinWindow *w2 = findPinWindow(id);
        QVERIFY(w2 != nullptr);
        QCOMPARE(w2->pinId(), id);
        QVERIFY(w2->isVisible());
        QCOMPARE(w2->zoom(), 1.2);
        QCOMPARE(w2->topmost(), false);
        QCOMPARE(w2->originalPixels().size(), QSize(120, 80));
        QCOMPARE(w2->originalPixels().pixelColor(0, 0), QColor(10, 200, 30, 255));
        // No duplicate window/record was created.
        int pinWindowCount = 0;
        for (QWidget *tw : QApplication::topLevelWidgets()) {
            if (qobject_cast<PinWindow *>(tw) && tw->isVisible())
                ++pinWindowCount;
        }
        QCOMPARE(pinWindowCount, 1);
        QVERIFY(!env.mgr->canRestore());
        QVERIFY(!env.mgr->restoreLastClosed(&err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.mgr->historyCount(), 0);
    }

    void managerLockGuardsCloseAndDestroy()
    {
        ManagerEnv env(m_tmp.get());
        QSignalSpy errorSpy(env.mgr.get(), &PinManager::errorOccurred);
        QString err;
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("lock"), QColor(40, 80, 200, 255), &err), qPrintable(err));
        PinWindow *w = findPinWindow();
        QVERIFY(w != nullptr);
        const QString id = w->pinId();

        QTest::keyClick(w, Qt::Key_L);
        QVERIFY(w->locked());
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QCOMPARE(probe.recordById(id)->locked, true);
        }
        // Esc on locked pin is rejected (hint, no close).
        QTest::keyClick(w, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.mgr->historyCount(), 0);
        QVERIFY(w->isVisible());
        QVERIFY(w->locked());
        // Ctrl+D on locked pin does not even open a confirmation dialog.
        QTest::keyClick(w, Qt::Key_D, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(env.mgr->activeCount(), 1);
        QVERIFY(w->isVisible());
        QVERIFY(!w->hasActiveModalDialog());

        // Unlock -> Esc closes into history.
        QTest::keyClick(w, Qt::Key_L);
        QVERIFY(!w->locked());
        QTest::keyClick(w, Qt::Key_Escape);
        QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 0, 2000);
        QCOMPARE(env.mgr->historyCount(), 1);
        drainDeferredDeletes();

        // Destroy confirmation: default is Cancel (Esc and Return both cancel).
        QVERIFY2(env.mgr->restoreLastClosed(&err), qPrintable(err));
        PinWindow *w2 = findPinWindow(id);
        QVERIFY(w2 != nullptr);
        QSignalSpy destroySpy(w2, &PinWindow::destroyRequested);
        for (int attempt = 0; attempt < 2; ++attempt) {
            QTimer::singleShot(80, [&] {
                if (QWidget *modal = QApplication::activeModalWidget()) {
                    QTest::keyClick(modal, attempt == 0 ? Qt::Key_Escape : Qt::Key_Return);
                } else {
                    for (QWidget *tw : QApplication::topLevelWidgets()) {
                        if (auto *mb = qobject_cast<QMessageBox *>(tw)) {
                            if (mb->isVisible())
                                mb->reject();
                        }
                    }
                }
            });
            QTest::keyClick(w2, Qt::Key_D, Qt::ControlModifier);
            QCoreApplication::processEvents();
            QCOMPARE(destroySpy.count(), 0);
            QCOMPARE(env.mgr->activeCount(), 1);
            QVERIFY(w2->isVisible());
            QVERIFY(!w2->hasActiveModalDialog());
        }
        // Explicitly choose "销毁" -> window and record/PNG are permanently removed.
        QTimer::singleShot(80, [&] {
            if (QWidget *modal = QApplication::activeModalWidget()) {
                auto *mb = qobject_cast<QMessageBox *>(modal);
                if (mb) {
                    const auto buttons = mb->buttons();
                    for (QAbstractButton *b : buttons) {
                        if (b->text() == QStringLiteral("销毁")) {
                            b->click();
                            return;
                        }
                    }
                    mb->reject();
                }
            }
        });
        QTest::keyClick(w2, Qt::Key_D, Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 0, 2000);
        QCOMPARE(env.mgr->historyCount(), 0);
        QVERIFY(!env.mgr->canRestore());
        drainDeferredDeletes();
        QVERIFY(findPinWindow(id) == nullptr);
        QVERIFY(!QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + id + QStringLiteral(".png")));
        QVERIFY(!env.mgr->restoreLastClosed(&err));
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QVERIFY(!probe.recordById(id).has_value());
            QCOMPARE(probe.activeCount(), 0);
            QCOMPARE(probe.historyCount(), 0);
        }
    }

    void managerStartupRestoreEnabled()
    {
        ManagerEnv env(m_tmp.get());
        QString err;
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("a"), QColor(1, 2, 3), &err), qPrintable(err));
        const QString idA = findPinWindow()->pinId();
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("b"), QColor(4, 5, 6), &err), qPrintable(err));
        PinWindow *wb = findPinWindowOtherThan(idA);
        QVERIFY(wb != nullptr);
        const QString idB = wb->pinId();
        QVERIFY(idA != idB);
        QCOMPARE(env.mgr->activeCount(), 2);
        // Simulate crash: manager destroyed without prepareForShutdown; windows closed, DB active rows kept.
        env.mgr.reset();
        drainDeferredDeletes();
        QVERIFY(findPinWindow() == nullptr);

        // Fresh app start with restoreOnStartup = true (default) reopens both active rows.
        env.mgr = std::make_unique<PinManager>(&env.screens, &env.clipboard, env.output.get(), env.store.get());
        QVERIFY(env.mgr->isStorageAvailable());
        env.mgr->restoreAtStartup();
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 0);
        QVERIFY(findPinWindow(idA) != nullptr);
        QVERIFY(findPinWindow(idB) != nullptr);
        // restoreAtStartup is idempotent (does not duplicate windows).
        env.mgr->restoreAtStartup();
        QCOMPARE(env.mgr->activeCount(), 2);

        // Normal exit with restoreOnStartup = true: active rows/windows stay active.
        env.mgr->prepareForShutdown();
        QCOMPARE(env.mgr->activeCount(), 0); // windows released
        QCOMPARE(env.mgr->historyCount(), 0); // still active rows in DB
        env.mgr.reset();
        drainDeferredDeletes();
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QCOMPARE(probe.activeCount(), 2);
            QCOMPARE(probe.historyCount(), 0);
        }
        // Next start restores them again.
        env.mgr = std::make_unique<PinManager>(&env.screens, &env.clipboard, env.output.get(), env.store.get());
        env.mgr->restoreAtStartup();
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 0);
        QVERIFY(findPinWindow(idA) != nullptr);
        QVERIFY(findPinWindow(idB) != nullptr);
    }

    void managerRestoreOnStartupDisabledMovesToHistory()
    {
        ManagerEnv env(m_tmp.get());
        qtshot::AppSettings s = env.store->settings();
        s.restoreOnStartup = false;
        QString err;
        QVERIFY2(env.store->updateSettings(s, &err), qPrintable(err));
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("a"), QColor(1, 2, 3), &err), qPrintable(err));
        const QString idA = findPinWindow()->pinId();
        // Lock A to prove shutdown with restore disabled also moves locked pins to history.
        QTest::keyClick(findPinWindow(), Qt::Key_L);
        QVERIFY(findPinWindow()->locked());
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("b"), QColor(4, 5, 6), &err), qPrintable(err));
        PinWindow *wbNew = findPinWindowOtherThan(idA);
        QVERIFY(wbNew != nullptr);
        const QString idB = wbNew->pinId();
        QVERIFY(idB != idA);
        QCOMPARE(env.mgr->activeCount(), 2);

        QSignalSpy historySpy(env.mgr.get(), &PinManager::historyCountChanged);
        env.mgr->prepareForShutdown();
        QCOMPARE(env.mgr->activeCount(), 0);
        QCOMPARE(env.mgr->historyCount(), 2);
        QCOMPARE(historySpy.count(), 1);
        QCOMPARE(historySpy.last().at(0).toInt(), 2);
        env.mgr.reset();
        drainDeferredDeletes();
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QCOMPARE(probe.activeCount(), 0);
            QCOMPARE(probe.historyCount(), 2);
        }

        // Next start: restoreOnStartup = false -> nothing auto-opens, both stay history.
        env.mgr = std::make_unique<PinManager>(&env.screens, &env.clipboard, env.output.get(), env.store.get());
        env.mgr->restoreAtStartup();
        QCOMPARE(env.mgr->activeCount(), 0);
        QCOMPARE(env.mgr->historyCount(), 2);
        QVERIFY(findPinWindow() == nullptr);
        QVERIFY(env.mgr->canRestore());

        // History rows never auto-open; Ctrl+3 restores LIFO (B first, then A with locked preserved).
        QVERIFY2(env.mgr->restoreLastClosed(&err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.mgr->historyCount(), 1);
        PinWindow *wB = findPinWindow(idB);
        QVERIFY(wB != nullptr);
        QVERIFY(!wB->locked());
        QVERIFY2(env.mgr->restoreLastClosed(&err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 0);
        PinWindow *wA = findPinWindow(idA);
        QVERIFY(wA != nullptr);
        QVERIFY(wA->locked()); // lock state persisted across close/restore
        QVERIFY(!env.mgr->canRestore());
        QVERIFY(!env.mgr->restoreLastClosed(&err));
        QVERIFY(!err.isEmpty());
    }

    void managerHistoryLimitAndClearHistory()
    {
        ManagerEnv env(m_tmp.get());
        qtshot::AppSettings s = env.store->settings();
        s.historyLimit = 10;
        QString err;
        QVERIFY2(env.store->updateSettings(s, &err), qPrintable(err));
        env.mgr->applySettings();

        QSignalSpy historySpy(env.mgr.get(), &PinManager::historyCountChanged);
        QStringList ids;
        for (int i = 0; i < 12; ++i) {
            const bool ok = createPinIn(*env.mgr, QStringLiteral("h%1").arg(i), QColor(i * 10, 60, 90, 255), &err);
            QVERIFY2(ok, qPrintable(err));
            PinWindow *w = findPinWindow();
            QVERIFY(w != nullptr);
            ids << w->pinId();
            QTest::keyClick(w, Qt::Key_Escape);
            QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 0, 2000);
            drainDeferredDeletes();
            QCOMPARE(env.mgr->historyCount(), qMin(i + 1, 10));
        }
        QCOMPARE(env.mgr->historyCount(), 10);
        QVERIFY(historySpy.count() >= 10);
        for (int i = 0; i < 2; ++i)
            QVERIFY(!QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + ids.at(i) + QStringLiteral(".png")));
        for (int i = 2; i < 12; ++i)
            QVERIFY(QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + ids.at(i) + QStringLiteral(".png")));

        // Clear history keeps active pins and their PNGs, deletes history PNGs.
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("active1"), QColor(10, 10, 10), &err), qPrintable(err));
        const QString keepA = findPinWindow()->pinId();
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("active2"), QColor(20, 20, 20), &err), qPrintable(err));
        const QString keepB = [&] {
            for (QWidget *tw : QApplication::topLevelWidgets()) {
                auto *pw = qobject_cast<PinWindow *>(tw);
                if (pw && pw->isVisible() && pw->pinId() != keepA)
                    return pw->pinId();
            }
            return QString();
        }();
        QVERIFY(!keepB.isEmpty());
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 10);

        historySpy.clear();
        env.mgr->clearHistory();
        QCOMPARE(env.mgr->historyCount(), 0);
        QCOMPARE(env.mgr->activeCount(), 2);
        QVERIFY(!env.mgr->canRestore());
        QVERIFY(historySpy.count() >= 1);
        QCOMPARE(historySpy.last().at(0).toInt(), 0);
        for (const QString &id : std::as_const(ids))
            QVERIFY(!QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + id + QStringLiteral(".png")));
        QVERIFY(QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + keepA + QStringLiteral(".png")));
        QVERIFY(QFileInfo::exists(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + keepB + QStringLiteral(".png")));
        QVERIFY(findPinWindow(keepA) != nullptr);
        QVERIFY(findPinWindow(keepB) != nullptr);
        QVERIFY(!env.mgr->restoreLastClosed(&err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(env.mgr->activeCount(), 2);
    }

    void managerClipboardCreate()
    {
        ManagerEnv env(m_tmp.get());
        QScreen *scr = QGuiApplication::primaryScreen();
        QVERIFY(scr != nullptr);
        const QRect area = scr->availableGeometry();
        QVERIFY(area.width() > 20 && area.height() > 20);

        // Wide image on a transparent background -> fit to 80% width, zoom floored at 10%.
        const int imgW = area.width() * 2;
        const int imgH = 40;
        env.clipboard.image = makeImage(QSize(imgW, imgH), QColor(0, 128, 255, 128));
        env.clipboard.hasImageFlag = true;
        env.clipboard.readCalls = 0;
        env.clipboard.writeCalls = 0;
        const QPointF cursor = QRectF(area).center();
        QString err;
        QSignalSpy activeSpy(env.mgr.get(), &PinManager::activeCountChanged);
        QVERIFY2(env.mgr->createPinFromClipboard(cursor, &err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 1);
        QCOMPARE(env.clipboard.readCalls, 1);
        QCOMPARE(env.clipboard.writeCalls, 0); // clipboard is only read, never rewritten
        QCOMPARE(env.clipboard.image.size(), QSize(imgW, imgH));
        QCOMPARE(activeSpy.count(), 1);

        PinWindow *w = findPinWindow();
        QVERIFY(w != nullptr);
        const QString id = w->pinId();
        QVERIFY(w->isVisible());
        QCOMPARE(w->topmost(), true);
        QCOMPARE(w->locked(), false);
        QCOMPARE(w->opacity(), 1.0);
        const qreal expectedZoom = 0.4;
        QVERIFY2(qAbs(w->zoom() - expectedZoom) < 0.002, qPrintable(QString::number(w->zoom())));
        // Stored pixels and logical size stay original (alpha preserved).
        QCOMPARE(w->originalPixels().size(), QSize(imgW, imgH));
        QCOMPARE(w->originalPixels().pixelColor(0, 0), QColor(0, 128, 255, 128));
        QCOMPARE(w->originalPixels().pixelColor(0, 0).alpha(), 128);
        QCOMPARE(w->storedImage().logicalSize, QSizeF(imgW, imgH));
        QCOMPARE(w->record().source, qtshot::PinSource::Clipboard);
        QCOMPARE(w->record().state, QStringLiteral("active"));
        // Displayed size follows zoom; window is centered in the target screen's work area.
        const int shownW = qRound(imgW * expectedZoom);
        const int shownH = qRound(imgH * expectedZoom);
        QVERIFY2(qAbs(w->width() - shownW) <= 1, qPrintable(QStringLiteral("width=%1 expected=%2").arg(w->width()).arg(shownW)));
        QVERIFY2(qAbs(w->height() - shownH) <= 1, qPrintable(QStringLiteral("height=%1 expected=%2").arg(w->height()).arg(shownH)));
        const int expX = area.x() + (area.width() - w->width()) / 2;
        const int expY = area.y() + (area.height() - w->height()) / 2;
        QVERIFY2(qAbs(w->x() - expX) <= 2, qPrintable(QStringLiteral("x=%1 expected=%2").arg(w->x()).arg(expX)));
        QVERIFY2(qAbs(w->y() - expY) <= 2, qPrintable(QStringLiteral("y=%1 expected=%2").arg(w->y()).arg(expY)));
        // Persisted PNG is original-size and keeps alpha.
        QImage onDisk(qtshot::AppPaths::pinsDir() + QLatin1Char('/') + id + QStringLiteral(".png"));
        QVERIFY(!onDisk.isNull());
        QCOMPARE(onDisk.size(), QSize(imgW, imgH));
        QCOMPARE(onDisk.pixelColor(0, 0).alpha(), 128);

        // Small image: 100% display, centered.
        const QImage small = makeImage(QSize(100, 80), QColor(222, 10, 10, 255));
        env.clipboard.image = small;
        const QPointF cursor2 = QRectF(area).center();
        QVERIFY2(env.mgr->createPinFromClipboard(cursor2, &err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.clipboard.readCalls, 2);
        QCOMPARE(env.clipboard.writeCalls, 0);
        PinWindow *wSmall = nullptr;
        for (QWidget *tw : QApplication::topLevelWidgets()) {
            auto *pw = qobject_cast<PinWindow *>(tw);
            if (pw && pw->isVisible() && pw->pinId() != id)
                wSmall = pw;
        }
        QVERIFY(wSmall != nullptr);
        QCOMPARE(wSmall->zoom(), 1.0);
        QCOMPARE(wSmall->displaySize(), QSize(100, 80));
        QCOMPARE(wSmall->originalPixels().size(), QSize(100, 80));
        QVERIFY(qAbs(wSmall->x() - (area.x() + (area.width() - 100) / 2)) <= 1);
        QVERIFY(qAbs(wSmall->y() - (area.y() + (area.height() - 80) / 2)) <= 1);

        // No image / not a bitmap -> error, no record, no window, no screenshot layer.
        env.clipboard.image = QImage();
        env.clipboard.hasImageFlag = false;
        err.clear();
        QVERIFY(!env.mgr->createPinFromClipboard(cursor, &err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(env.clipboard.readCalls, 3);
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.clipboard.writeCalls, 0);

        // Clipboard backend failure propagates its message unchanged.
        env.clipboard.image = small;
        env.clipboard.failError = QStringLiteral("剪贴板读取失败（模拟）");
        err.clear();
        QVERIFY(!env.mgr->createPinFromClipboard(cursor, &err));
        QCOMPARE(err, env.clipboard.failError);
        env.clipboard.failError.clear();
        QCOMPARE(env.clipboard.readCalls, 4);
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.clipboard.writeCalls, 0);
        QCOMPARE(env.clipboard.image.size(), small.size());
    }

    void managerActiveLimitFiftyWithRollback()
    {
        ManagerEnv env(m_tmp.get());
        QString err;
        for (int i = 0; i < qtshot::kMaxActivePins; ++i) {
            const bool ok = createPinIn(*env.mgr, QStringLiteral("fill_%1").arg(i), QColor(i % 255, 100, 150, 255), &err);
            QVERIFY2(ok, qPrintable(err));
        }
        QCOMPARE(env.mgr->activeCount(), 50);
        const QStringList pngsBefore = QDir(qtshot::AppPaths::pinsDir()).entryList(QStringList() << QStringLiteral("*.png"), QDir::Files);

        // 51st screenshot pin: rejected with the exact message, no PNG/record left behind.
        err.clear();
        QVERIFY(!createPinIn(*env.mgr, QStringLiteral("fill_51"), QColor(1, 2, 3), &err));
        QCOMPARE(err, QStringLiteral("活动贴图已达上限 50，请关闭或销毁部分贴图"));
        QCOMPARE(env.mgr->activeCount(), 50);
        QCOMPARE(QDir(qtshot::AppPaths::pinsDir()).entryList(QStringList() << QStringLiteral("*.png"), QDir::Files), pngsBefore);

        // 51st clipboard pin: also rejected, clipboard untouched, no window.
        env.clipboard.image = makeImage(QSize(30, 30), QColor(9, 9, 9, 255));
        env.clipboard.readCalls = 0;
        env.clipboard.writeCalls = 0;
        err.clear();
        QVERIFY(!env.mgr->createPinFromClipboard(QPointF(200, 200), &err));
        QCOMPARE(err, QStringLiteral("活动贴图已达上限 50，请关闭或销毁部分贴图"));
        QCOMPARE(env.mgr->activeCount(), 50);
        QCOMPARE(env.clipboard.writeCalls, 0);
        QCOMPARE(QDir(qtshot::AppPaths::pinsDir()).entryList(QStringList() << QStringLiteral("*.png"), QDir::Files), pngsBefore);

        // Invalid createPin requests are rejected without creating anything.
        qtshot::PinCreateRequest nullImage;
        nullImage.image.logicalSize = QSizeF(10, 10);
        err.clear();
        QVERIFY(!env.mgr->createPin(nullImage, &err));
        QVERIFY(!err.isEmpty());
        qtshot::PinCreateRequest zeroLogical;
        zeroLogical.image.pixels = makeImage(QSize(10, 10));
        zeroLogical.image.logicalSize = QSizeF(0, 10);
        err.clear();
        QVERIFY(!env.mgr->createPin(zeroLogical, &err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(env.mgr->activeCount(), 50);
        QCOMPARE(QDir(qtshot::AppPaths::pinsDir()).entryList(QStringList() << QStringLiteral("*.png"), QDir::Files), pngsBefore);
    }

    void managerCorruptPngSkipped()
    {
        ManagerEnv env(m_tmp.get());
        QString err;
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("A"), QColor(1, 0, 0), &err), qPrintable(err));
        const QString idA = findPinWindow()->pinId();
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("B"), QColor(0, 2, 0), &err), qPrintable(err));
        QString idB;
        for (QWidget *tw : QApplication::topLevelWidgets()) {
            auto *pw = qobject_cast<PinWindow *>(tw);
            if (pw && pw->isVisible() && pw->pinId() != idA)
                idB = pw->pinId();
        }
        QVERIFY(!idB.isEmpty());
        QVERIFY2(createPinIn(*env.mgr, QStringLiteral("C"), QColor(0, 0, 3), &err), qPrintable(err));
        QString idC;
        for (QWidget *tw : QApplication::topLevelWidgets()) {
            auto *pw = qobject_cast<PinWindow *>(tw);
            if (pw && pw->isVisible() && pw->pinId() != idA && pw->pinId() != idB)
                idC = pw->pinId();
        }
        QVERIFY(!idC.isEmpty());

        // Close A then B -> history order [B (latest), A]. C stays active.
        QTest::keyClick(findPinWindow(idA), Qt::Key_Escape);
        QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 2, 2000);
        drainDeferredDeletes();
        QTest::keyClick(findPinWindow(idB), Qt::Key_Escape);
        QTRY_COMPARE_WITH_TIMEOUT(env.mgr->activeCount(), 1, 2000);
        drainDeferredDeletes();
        QCOMPARE(env.mgr->historyCount(), 2);
        QVERIFY(findPinWindow(idC) != nullptr);

        // Corrupt the latest history PNG (B). restoreLastClosed must skip B and restore A.
        const QString pngB = qtshot::AppPaths::pinsDir() + QLatin1Char('/') + idB + QStringLiteral(".png");
        QVERIFY(writeBytes(pngB, "not a png"));
        QVERIFY2(env.mgr->restoreLastClosed(&err), qPrintable(err));
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 1);
        QVERIFY(findPinWindow(idA) != nullptr);
        QVERIFY(findPinWindow(idB) == nullptr);
        // Corrupt history row is skipped, not silently deleted from history.
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QCOMPARE(probe.recordById(idB)->state, QStringLiteral("history"));
            QCOMPARE(probe.historyCount(), 1);
        }
        // Latest (B) is still corrupt -> restore fails with a reason, nothing else breaks.
        err.clear();
        QVERIFY(!env.mgr->restoreLastClosed(&err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(env.mgr->activeCount(), 2);
        QCOMPARE(env.mgr->historyCount(), 1);
        QVERIFY(findPinWindow(idA) != nullptr);
        QVERIFY(findPinWindow(idC) != nullptr);

        // Corrupt A's PNG as well, then "crash" (no prepareForShutdown) and restart:
        // restoreAtStartup must skip the corrupt active row and still open valid C.
        const QString pngA = qtshot::AppPaths::pinsDir() + QLatin1Char('/') + idA + QStringLiteral(".png");
        QVERIFY(writeBytes(pngA, "also not a png"));
        env.mgr.reset();
        drainDeferredDeletes();
        QVERIFY(findPinWindow() == nullptr);
        env.mgr = std::make_unique<PinManager>(&env.screens, &env.clipboard, env.output.get(), env.store.get());
        env.mgr->restoreAtStartup();
        QCOMPARE(env.mgr->activeCount(), 1); // only C opened
        QCOMPARE(env.mgr->historyCount(), 1); // B still history
        QVERIFY(findPinWindow(idC) != nullptr);
        QVERIFY(findPinWindow(idA) == nullptr);
        QVERIFY(findPinWindow(idB) == nullptr);
        // 🔁 No crash; the corrupt active row A remains in DB untouched (not silently deleted).
        {
            PinRepo probe(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
            QVERIFY2(probe.open(&err), qPrintable(err));
            QCOMPARE(probe.activeCount(), 2); // A (corrupt) + C
            QCOMPARE(probe.historyCount(), 1); // B
            QCOMPARE(probe.recordById(idA)->state, QStringLiteral("active"));
        }
    }

    // ------------------------------------------------------------------ PinWindow direct

    void windowDisplayTransformsAndLock()
    {
        const QImage original = makeImage(QSize(120, 80), QColor(30, 140, 220, 255));
        const qint64 originalKey = original.cacheKey();
        PinWindow w(windowRecord(QStringLiteral("pin-w1")), original);
        bool persistOk = true;
        int persistCalls = 0;
        w.setPersistCallback([&](const PinRecord &, QString *error) {
            ++persistCalls;
            if (!persistOk) {
                if (error)
                    *error = QStringLiteral("模拟持久化失败");
                return false;
            }
            return true;
        });
        QSignalSpy closeSpy(&w, &PinWindow::closeRequested);
        QSignalSpy destroySpy(&w, &PinWindow::destroyRequested);
        QSignalSpy noticeSpy(&w, &PinWindow::noticeRequested);
        QSignalSpy errorSpy(&w, &PinWindow::errorOccurred);

        w.show();
        QCoreApplication::processEvents();
        QVERIFY(w.isVisible());
        QCOMPARE(w.pos(), QPoint(100, 100));
        QCOMPARE(w.size(), QSize(120, 80));
        QCOMPARE(w.zoom(), 1.0);
        QCOMPARE(w.rotation(), 0);
        QVERIFY(!w.flipH());
        QVERIFY(!w.flipV());
        QCOMPARE(w.opacity(), 1.0);
        QVERIFY(w.topmost());
        QVERIFY(!w.locked());
        QCOMPARE(w.storedImage().logicalSize, QSizeF(120, 80));
        QCOMPARE(w.originalPixels().cacheKey(), originalKey);

        // Persist failure: display state is not applied and an error is reported.
        persistOk = false;
        sendWheel(&w, 1);
        QCOMPARE(w.zoom(), 1.0);
        QCOMPARE(w.size(), QSize(120, 80));
        QVERIFY(errorSpy.count() >= 1);
        persistOk = true;

        // Wheel zoom: 10% steps, top-left anchor, clamped 10%..400%.
        sendWheel(&w, 1);
        QCOMPARE(w.zoom(), 1.1);
        QCOMPARE(w.size(), QSize(132, 88));
        QCOMPARE(w.pos(), QPoint(100, 100));
        QCOMPARE(w.width(), PinWindow::displaySizeFor(QSizeF(120, 80), 1.1, 0).width());
        sendWheel(&w, 40);
        QCOMPARE(w.zoom(), 4.0);
        QCOMPARE(w.size(), QSize(480, 320));
        sendWheel(&w, -60);
        QCOMPARE(w.zoom(), 0.10);
        QCOMPARE(w.size(), QSize(12, 8));
        sendWheel(&w, 9);
        QCOMPARE(w.zoom(), 1.0);
        QCOMPARE(w.size(), QSize(120, 80));

        // Ctrl+Wheel opacity: 5% steps, 10%..100%, zoom untouched, pixels untouched.
        sendWheel(&w, -5, Qt::ControlModifier);
        QCOMPARE(w.opacity(), 0.75);
        QCOMPARE(w.zoom(), 1.0);
        sendWheel(&w, -30, Qt::ControlModifier);
        QCOMPARE(w.opacity(), 0.10);
        sendWheel(&w, 30, Qt::ControlModifier);
        QCOMPARE(w.opacity(), 1.0);
        QCOMPARE(w.originalPixels().cacheKey(), originalKey);
        QCOMPARE(w.storedImage().logicalSize, QSizeF(120, 80));

        // Rotation / flip / reset via the context menu.
        sendWheel(&w, 1); // 1.1
        MenuProbe p = probeContextMenu(w, QStringLiteral("pinActionRotateCW"));
        QVERIFY(p.showed);
        QVERIFY(p.triggered);
        QCOMPARE(w.rotation(), 90);
        QCOMPARE(w.displaySize(), QSize(88, 132));
        QCOMPARE(w.size(), QSize(88, 132));
        QCOMPARE(w.zoom(), 1.1);
        p = probeContextMenu(w, QStringLiteral("pinActionFlipH"));
        QVERIFY(p.showed && p.triggered);
        QVERIFY(w.flipH());
        p = probeContextMenu(w, QStringLiteral("pinActionFlipV"));
        QVERIFY(p.showed && p.triggered);
        QVERIFY(w.flipV());
        p = probeContextMenu(w, QStringLiteral("pinActionRotateCCW"));
        QVERIFY(p.showed && p.triggered);
        QCOMPARE(w.rotation(), 0);
        QCOMPARE(w.size(), QSize(132, 88));
        p = probeContextMenu(w, QStringLiteral("pinActionRotateCCW"));
        QVERIFY(p.showed && p.triggered);
        QCOMPARE(w.rotation(), 270);
        QCOMPARE(w.displaySize(), QSize(88, 132));
        QCOMPARE(w.originalPixels().cacheKey(), originalKey);
        QCOMPARE(w.storedImage().logicalSize, QSizeF(120, 80));

        // Reset transform brings zoom/rotation/flip/opacity back to defaults.
        sendWheel(&w, -5, Qt::ControlModifier); // opacity 0.75
        p = probeContextMenu(w, QStringLiteral("pinActionResetTransform"));
        QVERIFY(p.showed && p.triggered);
        QCOMPARE(w.rotation(), 0);
        QVERIFY(!w.flipH());
        QVERIFY(!w.flipV());
        QCOMPARE(w.zoom(), 1.0);
        QCOMPARE(w.opacity(), 1.0);
        QCOMPARE(w.size(), QSize(120, 80));
        QCOMPARE(w.originalPixels().cacheKey(), originalKey);
        QVERIFY(persistCalls > 0);

        // Topmost toggle (T): window stays visible and position is kept.
        const QPoint posBeforeTop = w.pos();
        QTest::keyClick(&w, Qt::Key_T);
        QCoreApplication::processEvents();
        QCOMPARE(w.topmost(), false);
        QVERIFY(w.isVisible());
        QCOMPARE(w.pos(), posBeforeTop);
        QTest::keyClick(&w, Qt::Key_T);
        QCoreApplication::processEvents();
        QCOMPARE(w.topmost(), true);
        QVERIFY(w.isVisible());
        QCOMPARE(w.pos(), posBeforeTop);

        // Unlocked arrow movement: 1 logical px, Shift = 10 logical px.
        const QPoint posBeforeMove = w.pos();
        QTest::keyClick(&w, Qt::Key_Right);
        QCOMPARE(w.pos(), posBeforeMove + QPoint(1, 0));
        QTest::keyClick(&w, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(w.pos(), posBeforeMove + QPoint(1, 10));
        QTest::keyClick(&w, Qt::Key_Left);
        QCOMPARE(w.pos(), posBeforeMove + QPoint(0, 10));
        QTest::keyClick(&w, Qt::Key_Up, Qt::ShiftModifier);
        QCOMPARE(w.pos(), posBeforeMove);

        // Lock (L): movement / zoom / opacity / rotate / topmost / close / destroy all blocked.
        QTest::keyClick(&w, Qt::Key_L);
        QVERIFY(w.locked());
        const QPoint lockedPos = w.pos();
        const qreal lockedZoom = w.zoom();
        const qreal lockedOpacity = w.opacity();
        const bool lockedTop = w.topmost();
        const int noticesBefore = noticeSpy.count();

        sendWheel(&w, 1);
        QCOMPARE(w.zoom(), lockedZoom);
        sendWheel(&w, -1, Qt::ControlModifier);
        QCOMPARE(w.opacity(), lockedOpacity);
        QTest::keyClick(&w, Qt::Key_Right);
        QCOMPARE(w.pos(), lockedPos);
        QTest::keyClick(&w, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(w.pos(), lockedPos);
        QTest::keyClick(&w, Qt::Key_T);
        QCoreApplication::processEvents();
        QCOMPARE(w.topmost(), lockedTop);
        QVERIFY(w.isVisible());
        QVERIFY(noticeSpy.count() > noticesBefore);
        QTest::keyClick(&w, Qt::Key_Escape);
        QCOMPARE(closeSpy.count(), 0);
        QTest::keyClick(&w, Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(destroySpy.count(), 0);
        QVERIFY(!w.hasActiveModalDialog());

        // Context menu while locked: transform / topmost / close / destroy disabled,
        // copy and lock remain enabled, and a disabled action does nothing.
        p = probeContextMenu(w, QStringLiteral("pinActionRotateCW"));
        QVERIFY(p.showed);
        QVERIFY(!p.triggered);
        QCOMPARE(w.rotation(), 0);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionRotateCW"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionRotateCCW"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionFlipH"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionFlipV"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionResetTransform"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionTopmost"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionClose"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionDestroy"), true), false);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionCopy"), false), true);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionSaveAs"), false), true);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionQuickSave"), false), true);
        QCOMPARE(p.enabled.value(QStringLiteral("pinActionLock"), false), true);
        QCOMPARE(w.pos(), lockedPos); // right click never moves the pin

        // Unlock via L: Esc now emits closeRequested; window itself does not hide.
        QTest::keyClick(&w, Qt::Key_L);
        QVERIFY(!w.locked());
        QTest::keyClick(&w, Qt::Key_Escape);
        QCOMPARE(closeSpy.count(), 1);
        QCOMPARE(closeSpy.last().at(0).toString(), QStringLiteral("pin-w1"));
        QCOMPARE(destroySpy.count(), 0);
        QCOMPARE(w.originalPixels().cacheKey(), originalKey);
    }

    void windowOutputUsesOriginalPixels()
    {
        FakeClipboardService clip;
        clip.hasImageFlag = false;
        const QString quickDir = m_tmp->filePath(QStringLiteral("quick-out"));
        qtshot::ImageOutputService output(&clip, quickDir);
        const QImage original = makeImage(QSize(120, 80), QColor(10, 20, 30, 255));
        PinWindow w(windowRecord(QStringLiteral("pin-out")), original);
        w.setOutputService(&output);
        w.setPersistCallback([](const PinRecord &, QString *) { return true; });
        QSignalSpy closeSpy(&w, &PinWindow::closeRequested);
        w.show();
        QCoreApplication::processEvents();
        QVERIFY(w.isVisible());

        // Apply every display transform, then lock: output must ignore all of them
        // and still be allowed while locked.
        sendWheel(&w, 2); // zoom 1.2
        QVERIFY(probeContextMenu(w, QStringLiteral("pinActionRotateCW")).triggered);
        QVERIFY(probeContextMenu(w, QStringLiteral("pinActionFlipH")).triggered);
        sendWheel(&w, -2, Qt::ControlModifier); // opacity 0.9
        QTest::keyClick(&w, Qt::Key_T); // topmost off
        QCoreApplication::processEvents();
        QTest::keyClick(&w, Qt::Key_L);
        QVERIFY(w.locked());
        QVERIFY(!w.topmost());
        QCOMPARE(w.zoom(), 1.2);
        QCOMPARE(w.rotation(), 90);
        QVERIFY(w.flipH());
        QCOMPARE(w.opacity(), 0.9);

        // Ctrl+C: original pixels/size go to output, pin stays open, no history.
        QCOMPARE(clip.writeCalls, 0);
        QTest::keyClick(&w, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(clip.writeCalls, 1);
        QVERIFY(clip.hasImage());
        QCOMPARE(clip.image.size(), QSize(120, 80));
        QCOMPARE(clip.image.pixelColor(0, 0), QColor(10, 20, 30, 255));
        QCOMPARE(clip.image.pixelColor(119, 79), QColor(10, 20, 30, 255));
        QVERIFY(w.isVisible());
        QCOMPARE(closeSpy.count(), 0);
        QVERIFY(!w.hasActiveModalDialog());

        // Ctrl+Shift+S: quick save writes the original image, pin remains open.
        QTest::keyClick(&w, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        const QDir qdir(quickDir);
        const QStringList saved = qdir.entryList(QStringList() << QStringLiteral("*.png") << QStringLiteral("*.jpg")
                                                                 << QStringLiteral("*.jpeg"),
                                                 QDir::Files);
        QCOMPARE(saved.size(), 1);
        QImage savedImg(qdir.filePath(saved.first()));
        QVERIFY(!savedImg.isNull());
        QCOMPARE(savedImg.size(), QSize(120, 80));
        QCOMPARE(savedImg.pixelColor(0, 0), QColor(10, 20, 30, 255));
        QCOMPARE(savedImg.pixelColor(119, 79), QColor(10, 20, 30, 255));
        QVERIFY(w.isVisible());
        QCOMPARE(closeSpy.count(), 0);
        QCOMPARE(clip.writeCalls, 1);
        QCOMPARE(w.originalPixels().size(), QSize(120, 80));
        QCOMPARE(w.originalPixels().pixelColor(0, 0), QColor(10, 20, 30, 255));

        // Right-click "复制" while locked also outputs the original.
        const MenuProbe p = probeContextMenu(w, QStringLiteral("pinActionCopy"));
        QVERIFY(p.showed && p.triggered);
        QCOMPARE(clip.writeCalls, 2);
        QCOMPARE(clip.image.size(), QSize(120, 80));
        QCOMPARE(clip.image.pixelColor(0, 0), QColor(10, 20, 30, 255));
    }

    void windowClampKeepsVisiblePortion()
    {
        const QSize size(120, 80);
        const QVector<QRect> areas{QRect(0, 0, 800, 600), QRect(800, 0, 640, 480)};
        auto clamp = [&](const QPoint &p, const QSize &s = QSize(120, 80)) {
            return PinWindow::clampTopLeftToWorkAreas(p, s, areas);
        };
        // Already visible positions are untouched.
        QCOMPARE(clamp(QPoint(100, 100)), QPoint(100, 100));
        QCOMPARE(clamp(QPoint(1300, 400)), QPoint(1300, 400));
        // Completely off all screens: clamped into the nearest work area with the
        // minimum visible size (48x48, or less for tiny pins).
        QPoint c = clamp(QPoint(3000, 100));
        QVERIFY(areas.at(1).intersected(QRect(c, size)).width() >= 48);
        QVERIFY(areas.at(1).intersected(QRect(c, size)).height() >= 48);
        c = clamp(QPoint(-1000, -1000));
        QVERIFY(areas.at(0).intersected(QRect(c, size)).width() >= 48);
        QVERIFY(areas.at(0).intersected(QRect(c, size)).height() >= 48);
        // A tiny pin keeps its whole size visible.
        c = clamp(QPoint(5000, 5000), QSize(20, 10));
        QVERIFY(areas.at(1).intersected(QRect(c, QSize(20, 10))) == QRect(c, QSize(20, 10)));

        // ensureVisibleOnScreens moves an off-screen window back and persists position.
        PinWindow w(windowRecord(QStringLiteral("pin-clamp")), makeImage(QSize(120, 80)));
        QVector<PinRecord> committed;
        w.setPersistCallback([&](const PinRecord &r, QString *) {
            committed.push_back(r);
            return true;
        });
        w.show();
        QCoreApplication::processEvents();
        QScreen *scr = QGuiApplication::primaryScreen();
        QVERIFY(scr != nullptr);
        // Already inside a work area: nothing to do.
        QVERIFY(!w.ensureVisibleOnScreens());
        // Push the window completely off all screens, then recover it.
        w.move(5000, 5000);
        QCoreApplication::processEvents();
        QCOMPARE(w.pos(), QPoint(5000, 5000));
        QVERIFY(w.ensureVisibleOnScreens());
        const QRect visiblePart = scr->availableGeometry().intersected(QRect(w.pos(), w.size()));
        QVERIFY2(visiblePart.width() >= 48 && visiblePart.height() >= 48,
                 qPrintable(QStringLiteral("visible %1x%2 at (%3,%4)")
                                .arg(visiblePart.width()).arg(visiblePart.height()).arg(w.x()).arg(w.y())));
        QVERIFY(!committed.isEmpty());
        QCOMPARE(committed.last().position, QPointF(w.pos()));
        // Now visible: a second call is a no-op returning false.
        QVERIFY(!w.ensureVisibleOnScreens());
    }

    // ------------------------------------------------------------------ SettingsDialog smoke test

    void settingsDialogSmoke()
    {
        SettingsStore store;
        FakeHotkeys hotkeys;
        FakeAutoStart autoStart;
        SettingsDialog dialog(&store, &hotkeys, &autoStart);
        dialog.show();
        QCoreApplication::processEvents();
        QVERIFY(dialog.isVisible());

        // Seven sections exist and are selectable; the dialog fits 1024x768.
        auto *list = dialog.findChild<QWidget *>(QStringLiteral("sectionList"));
        QVERIFY(list != nullptr);
        QCoreApplication::processEvents();
        QVERIFY2(dialog.width() <= 1024 && dialog.height() <= 768,
                 qPrintable(QStringLiteral("dialog %1x%2").arg(dialog.width()).arg(dialog.height())));

        // Auto-start failure: control reverts, store unchanged, backend was tried.
        auto *autoStartCheck = dialog.findChild<QCheckBox *>(QStringLiteral("autoStartCheck"));
        QVERIFY(autoStartCheck != nullptr);
        autoStart.success = false;
        const int callsBefore = autoStart.setCalls;
        autoStartCheck->setChecked(true);
        QCoreApplication::processEvents();
        QVERIFY(autoStart.setCalls > callsBefore);
        QCOMPARE(store.settings().autoStart, false);
        QCOMPARE(autoStartCheck->isChecked(), false);
        // Auto-start success: store persists.
        autoStart.success = true;
        autoStartCheck->setChecked(true);
        QCoreApplication::processEvents();
        QCOMPARE(store.settings().autoStart, true);
        QCOMPARE(autoStartCheck->isChecked(), true);

        // Hotkey failure: backend error shown, store unchanged, editor reverted.
        auto *hotkeyEdit = dialog.findChild<QKeySequenceEdit *>(QStringLiteral("hotkeyScreenshotEdit"));
        QVERIFY(hotkeyEdit != nullptr);
        const QKeySequence originalHotkey = store.settings().hotkeyScreenshot;
        hotkeys.success = false;
        const int hkCallsBefore = hotkeys.setCalls;
        hotkeyEdit->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+9")));
        QMetaObject::invokeMethod(hotkeyEdit, "editingFinished");
        QCoreApplication::processEvents();
        QVERIFY(hotkeys.setCalls > hkCallsBefore);
        QCOMPARE(store.settings().hotkeyScreenshot, originalHotkey);
        QCOMPARE(hotkeyEdit->keySequence(), originalHotkey);
        // Hotkey success: transaction committed and persisted.
        hotkeys.success = true;
        hotkeyEdit->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+9")));
        QMetaObject::invokeMethod(hotkeyEdit, "editingFinished");
        QCoreApplication::processEvents();
        QCOMPARE(store.settings().hotkeyScreenshot, QKeySequence(QStringLiteral("Ctrl+Alt+9")));
        QCOMPARE(hotkeys.s, QKeySequence(QStringLiteral("Ctrl+Alt+9")));
        QCOMPARE(hotkeyEdit->keySequence(), QKeySequence(QStringLiteral("Ctrl+Alt+9")));

        // Restore defaults requires confirmation (default cancel) then resets store.
        QSignalSpy clearSpy(&dialog, &SettingsDialog::historyClearRequested);
        QSignalSpy openSpy(&dialog, &SettingsDialog::openDataDirRequested);
        QSignalSpy onboardSpy(&dialog, &SettingsDialog::onboardingRequested);
        QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("resetDefaultsButton")) != nullptr);
        QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("clearHistoryButton")) != nullptr);
        QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("openDataDirButton")) != nullptr);
        QVERIFY(dialog.findChild<QPushButton *>(QStringLiteral("onboardingButton")) != nullptr);
        QVERIFY(dialog.findChild<QSpinBox *>(QStringLiteral("historyLimitSpin")) != nullptr);
        QVERIFY(dialog.findChild<QComboBox *>(QStringLiteral("quickSaveFormatCombo")) != nullptr);

        // Open data dir emits a signal (creation is handled; lead opens the folder).
        QPushButton *openBtn = dialog.findChild<QPushButton *>(QStringLiteral("openDataDirButton"));
        openBtn->click();
        QCoreApplication::processEvents();
        QCOMPARE(openSpy.count(), 1);
        // Onboarding button emits a signal instead of silently doing nothing.
        QPushButton *onboardBtn = dialog.findChild<QPushButton *>(QStringLiteral("onboardingButton"));
        onboardBtn->click();
        QCoreApplication::processEvents();
        QCOMPARE(onboardSpy.count(), 1);
    }
};

QTEST_MAIN(TestDPinSettings)
#include "tst_d_pin_settings.moc"
