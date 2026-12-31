#include "PinManager.h"

#include "PinRepo.h"
#include "PinWindow.h"
#include "contracts/AppPaths.h"
#include "contracts/Canvas.h"
#include "contracts/Platform.h"
#include "settings/SettingsStore.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSaveFile>
#include <QScreen>
#include <QTimer>
#include <QUuid>

#include <cmath>

namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

QString makeId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QVector<QRect> screenWorkAreas()
{
    QVector<QRect> areas;
    const auto screens = QGuiApplication::screens();
    for (QScreen *s : screens) {
        const QRect r = s->availableGeometry();
        if (!r.isEmpty())
            areas.push_back(r);
    }
    if (areas.isEmpty()) {
        if (QScreen *p = QGuiApplication::primaryScreen()) {
            if (!p->availableGeometry().isEmpty())
                areas.push_back(p->availableGeometry());
        }
    }
    if (areas.isEmpty())
        areas.push_back(QRect(0, 0, 1280, 720));
    return areas;
}

bool looksLikeCorruptImageError(const QString &err)
{
    if (!err.contains(QStringLiteral("图片")))
        return false;
    return err.contains(QStringLiteral("损坏")) || err.contains(QStringLiteral("不存在"))
           || err.contains(QStringLiteral("无效")) || err.contains(QStringLiteral("无法解码"))
           || err.contains(QStringLiteral("解码失败"));
}

} // namespace

PinManager::PinManager(qtshot::IScreenService *screens,
                       qtshot::IClipboardService *clipboard,
                       qtshot::ImageOutputService *output,
                       SettingsStore *settings,
                       QObject *parent)
    : QObject(parent)
    , m_screens(screens)
    , m_clipboard(clipboard)
    , m_output(output)
    , m_settings(settings)
{
    m_repo = new PinRepo(qtshot::AppPaths::dataDir() + QStringLiteral("/pins.db"), qtshot::AppPaths::pinsDir());
    openStorageIfNeeded();

    if (m_settings) {
        connect(m_settings, &SettingsStore::settingsChanged, this, &PinManager::applySettings);
    }

    // Screen geometry may change at any time (resolution change, monitor removed,
    // primary switch). Clamp every pin back into a visible work area, coalescing
    // bursts of signals into one deferred pass.
    if (QGuiApplication *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::screenAdded, this, [this](QScreen *screen) {
            hookScreen(screen);
            scheduleClamp();
        });
        connect(app, &QGuiApplication::screenRemoved, this, [this](QScreen *screen) {
            m_hookedScreens.remove(screen);
            scheduleClamp();
        });
        connect(app, &QGuiApplication::primaryScreenChanged, this, [this](QScreen *screen) {
            hookScreen(screen);
            scheduleClamp();
        });
        const auto screensList = app->screens();
        for (QScreen *screen : screensList)
            hookScreen(screen);
    }

    applySettings();
}

PinManager::~PinManager()
{
    m_shuttingDown = true;
    shutdownWindows();
    delete m_repo;
    m_repo = nullptr;
}

void PinManager::hookScreen(QObject *screen)
{
    if (!screen || m_hookedScreens.contains(screen))
        return;
    QScreen *s = qobject_cast<QScreen *>(screen);
    if (!s)
        return;
    m_hookedScreens.insert(s);
    connect(s, &QScreen::geometryChanged, this, [this](const QRect &) { scheduleClamp(); });
    connect(s, &QScreen::availableGeometryChanged, this, [this](const QRect &) { scheduleClamp(); });
}

void PinManager::scheduleClamp()
{
    if (m_clampScheduled || m_shuttingDown)
        return;
    m_clampScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_clampScheduled = false;
        if (!m_shuttingDown)
            clampAllWindows();
    });
}

void PinManager::clampAllWindows()
{
    const auto windows = m_windows.values();
    for (PinWindow *w : windows) {
        if (w)
            w->ensureVisibleOnScreens();
    }
}

bool PinManager::openStorageIfNeeded()
{
    if (!m_repo) {
        m_storageError = QStringLiteral("贴图存储未初始化。");
        return false;
    }
    if (m_repo->isOpen())
        return true;
    QString err;
    if (!m_repo->open(&err)) {
        m_storageError = err.trimmed().isEmpty() ? QStringLiteral("无法打开贴图数据库。") : err.trimmed();
        return false;
    }
    m_storageError.clear();
    if (m_settings) {
        const int limit = m_settings->settings().historyLimit;
        m_repo->setHistoryLimit(limit);
        m_lastHistoryLimit = limit;
    }
    return true;
}

bool PinManager::isStorageAvailable() const
{
    return m_repo && m_repo->isOpen();
}

QString PinManager::storageError() const
{
    return m_storageError;
}

PinWindow *PinManager::windowForId(const QString &id) const
{
    return m_windows.value(id, nullptr);
}

void PinManager::applySettings()
{
    const qtshot::AppSettings s = m_settings ? m_settings->settings() : qtshot::AppSettings{};
    if (m_repo)
        m_repo->setHistoryLimit(s.historyLimit);
    if (m_output) {
        m_output->setQuickSaveDir(s.quickSaveDir.isEmpty() ? qtshot::AppPaths::defaultQuickSaveDir() : s.quickSaveDir);
        m_output->setQuickSaveFormat(s.quickSaveFormat);
    }
    if (m_repo && m_repo->isOpen()) {
        QStringList removed;
        QString err;
        QString warn;
        if (!m_repo->enforceHistoryLimit(&removed, &err, &warn)) {
            if (!err.isEmpty())
                emit errorOccurred(QStringLiteral("应用历史保留上限失败：%1").arg(err));
        } else if (!warn.isEmpty()) {
            emit noticeRequested(warn);
        }
    }
    m_lastHistoryLimit = s.historyLimit;
    emitCountsIfChanged(true, true);
}

bool PinManager::writePngAtomic(const QString &fileName, const QImage &pixels, QString *error) const
{
    if (!m_repo) {
        setError(error, QStringLiteral("贴图存储未初始化，无法写入贴图图片。"));
        return false;
    }
    const QString path = m_repo->imagePathForFileName(fileName);
    if (path.isEmpty()) {
        setError(error, QStringLiteral("贴图文件名无效：%1").arg(fileName));
        return false;
    }
    if (!QDir().mkpath(m_repo->imagesDir())) {
        setError(error, QStringLiteral("无法创建贴图图片目录：%1").arg(QDir::toNativeSeparators(m_repo->imagesDir())));
        return false;
    }
    if (pixels.isNull()) {
        setError(error, QStringLiteral("贴图图片为空，无法写入。"));
        return false;
    }
    // QSaveFile writes a temporary file and renames it over the final path on
    // commit(), so a crash can never leave a half-written PNG at the final name.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        setError(error, QStringLiteral("无法写入贴图图片：%1").arg(file.errorString()));
        return false;
    }
    if (!pixels.save(&file, "PNG")) {
        const QString reason = file.errorString();
        file.cancelWriting();
        setError(error, QStringLiteral("无法编码或写入贴图 PNG：%1").arg(reason.isEmpty() ? QStringLiteral("写入失败") : reason));
        return false;
    }
    if (!file.commit()) {
        setError(error, QStringLiteral("无法保存贴图图片：%1").arg(file.errorString()));
        return false;
    }
    return true;
}

bool PinManager::loadPixels(const PinRecord &record, QImage *pixels, QString *error) const
{
    if (!m_repo) {
        setError(error, QStringLiteral("贴图存储未初始化。"));
        return false;
    }
    const QString path = m_repo->imagePath(record);
    if (path.isEmpty()) {
        setError(error, QStringLiteral("贴图文件名无效，无法读取图片。"));
        return false;
    }
    if (!QFileInfo::exists(path)) {
        setError(error, QStringLiteral("贴图图片文件不存在：%1").arg(QDir::toNativeSeparators(path)));
        return false;
    }
    QImage img;
    if (!img.load(path)) {
        setError(error, QStringLiteral("贴图图片损坏或无法解码：%1").arg(QDir::toNativeSeparators(path)));
        return false;
    }
    if (img.isNull() || img.width() <= 0 || img.height() <= 0) {
        setError(error, QStringLiteral("贴图图片损坏或无法解码：%1").arg(QDir::toNativeSeparators(path)));
        return false;
    }
    if (pixels)
        *pixels = img;
    return true;
}

PinWindow *PinManager::makeWindow(const PinRecord &record, const QImage &pixels)
{
    PinWindow *w = new PinWindow(record, pixels, nullptr);
    w->setOutputService(m_output);
    w->setPersistCallback([this](const PinRecord &desired, QString *err) {
        return commitWindowState(desired, err);
    });
    connect(w, &PinWindow::closeRequested, this, &PinManager::handleCloseRequested);
    connect(w, &PinWindow::destroyRequested, this, &PinManager::handleDestroyRequested);
    connect(w, &PinWindow::noticeRequested, this, &PinManager::handleWindowNotice);
    connect(w, &PinWindow::errorOccurred, this, &PinManager::handleWindowError);
    m_windows.insert(record.id, w);
    return w;
}

void PinManager::releaseWindow(PinWindow *window, bool deleteLater)
{
    if (!window)
        return;
    const QString id = window->pinId();
    m_windows.remove(id);
    disconnect(window, nullptr, this, nullptr);
    window->setPersistCallback(nullptr);
    window->setOutputService(nullptr);
    window->closeForManager(); // closeEvent accepts (allowClose) and hides
    if (deleteLater)
        window->deleteLater();
    else
        delete window;
}

void PinManager::shutdownWindows()
{
    const auto windows = m_windows.values();
    for (PinWindow *w : windows)
        releaseWindow(w, false);
    m_windows.clear();
    if (m_lastActiveCount != 0) {
        m_lastActiveCount = 0;
        emit activeCountChanged(0);
    }
}

void PinManager::emitCountsIfChanged(bool activeChanged, bool historyChanged)
{
    if (activeChanged) {
        const int a = m_windows.size();
        if (a != m_lastActiveCount) {
            m_lastActiveCount = a;
            emit activeCountChanged(a);
        }
    }
    if (historyChanged) {
        const int h = historyCount();
        if (h != m_lastHistoryCount) {
            m_lastHistoryCount = h;
            emit historyCountChanged(h);
        }
    }
}

bool PinManager::commitWindowState(const PinRecord &desired, QString *error)
{
    if (m_shuttingDown) {
        setError(error, QStringLiteral("应用正在退出，无法保存贴图状态。"));
        return false;
    }
    if (!openStorageIfNeeded()) {
        setError(error, m_storageError);
        return false;
    }
    return m_repo->saveRecord(desired, error);
}

bool PinManager::createFromPrepared(const PinRecord &record, const QImage &pixels, QString *error)
{
    if (m_shuttingDown) {
        setError(error, QStringLiteral("应用正在退出，无法创建贴图。"));
        return false;
    }
    if (!openStorageIfNeeded()) {
        setError(error, m_storageError);
        return false;
    }
    if (m_windows.size() >= qtshot::kMaxActivePins) {
        setError(error, PinRepo::limitReachedMessage());
        return false;
    }
    {
        QString countErr;
        const int dbActive = m_repo->activeCount(&countErr);
        if (!countErr.isEmpty()) {
            setError(error, countErr);
            return false;
        }
        if (dbActive >= qtshot::kMaxActivePins) {
            setError(error, PinRepo::limitReachedMessage());
            return false;
        }
    }

    // 1) PNG first (atomic temp+rename), 2) DB transaction, 3) only then show.
    QString err;
    if (!writePngAtomic(record.fileName, pixels, &err)) {
        setError(error, err);
        return false;
    }
    if (!m_repo->insertNew(record, &err)) {
        const QString path = m_repo->imagePath(record);
        if (!path.isEmpty() && QFileInfo::exists(path))
            QFile::remove(path);
        setError(error, err);
        return false;
    }
    QString showErr;
    if (!restoreRecordIntoWindow(record, &showErr)) {
        // Roll back so no half-created record or PNG remains.
        QString derr;
        QString dwarn;
        m_repo->destroy(record.id, &derr, &dwarn);
        setError(error, showErr.isEmpty() ? QStringLiteral("无法打开贴图窗口。") : showErr);
        return false;
    }
    emitCountsIfChanged(true, true);
    return true;
}

bool PinManager::createPin(const qtshot::PinCreateRequest &request, QString *error)
{
    if (error)
        error->clear();
    const QImage &pixels = request.image.pixels;
    if (pixels.isNull() || pixels.width() <= 0 || pixels.height() <= 0) {
        setError(error, QStringLiteral("贴图为空，无法创建贴图。"));
        return false;
    }
    if (!(request.image.logicalSize.width() > 0.0) || !(request.image.logicalSize.height() > 0.0)) {
        setError(error, QStringLiteral("贴图逻辑尺寸无效，无法创建贴图。"));
        return false;
    }
    PinRecord rec;
    rec.id = makeId();
    rec.fileName = rec.id + QStringLiteral(".png");
    rec.state = QStringLiteral("active");
    rec.source = request.source;
    rec.position = request.topLeftLogical;
    rec.logicalSize = request.image.logicalSize;
    rec.zoom = 1.0;
    rec.rotation = 0;
    rec.flipH = false;
    rec.flipV = false;
    rec.opacity = 1.0;
    rec.topmost = true;
    rec.locked = false;
    rec.createdAt = QDateTime::currentDateTimeUtc();
    return createFromPrepared(rec, pixels, error);
}

bool PinManager::createPinFromClipboard(const QPointF &globalCursorLogical, QString *error)
{
    if (error)
        error->clear();
    if (m_shuttingDown) {
        setError(error, QStringLiteral("应用正在退出，无法创建贴图。"));
        return false;
    }
    if (!m_clipboard) {
        setError(error, QStringLiteral("剪贴板服务不可用，无法读取剪贴板图片。"));
        return false;
    }

    // Only readImage(); never text, HTML, file lists or other formats, and never
    // write back to the clipboard.
    QImage img;
    QString readErr;
    if (!m_clipboard->readImage(&img, &readErr)) {
        setError(error, readErr.trimmed().isEmpty() ? QStringLiteral("剪贴板中没有可贴出的图片。") : readErr.trimmed());
        return false;
    }
    if (img.isNull() || img.width() <= 0 || img.height() <= 0) {
        setError(error, QStringLiteral("剪贴板中没有可贴出的图片。"));
        return false;
    }

    const qreal dpr = img.devicePixelRatio() > 0.0 ? img.devicePixelRatio() : 1.0;
    const QSizeF logical(img.width() / dpr, img.height() / dpr);

    // ---- target work area: monitor under the cursor, refined to its QScreen
    // availableGeometry() (which excludes the taskbar) when one matches ----
    QRectF area;
    if (m_screens) {
        bool monOk = false;
        const qtshot::MonitorInfo info = m_screens->monitorForPoint(globalCursorLogical, &monOk);
        if (monOk && info.logicalGeometry.isValid() && info.logicalGeometry.width() > 0.0
            && info.logicalGeometry.height() > 0.0) {
            area = info.logicalGeometry;
            for (QScreen *scr : QGuiApplication::screens()) {
                if (QRectF(scr->geometry()) == info.logicalGeometry) {
                    area = QRectF(scr->availableGeometry());
                    break;
                }
            }
            if (area == info.logicalGeometry) {
                // Also handle a QScreen whose geometry sits inside the reported
                // monitor rectangle and contains the cursor (DPI rounding).
                const auto scrList = QGuiApplication::screens();
                for (QScreen *scr : scrList) {
                    if (info.logicalGeometry.contains(QRectF(scr->geometry()))
                        && scr->geometry().contains(globalCursorLogical.toPoint())) {
                        area = QRectF(scr->availableGeometry());
                        break;
                    }
                }
            }
        }
    }
    if (!area.isValid() || area.width() <= 0.0 || area.height() <= 0.0) {
        QScreen *scr = QGuiApplication::screenAt(globalCursorLogical.toPoint());
        if (!scr)
            scr = QGuiApplication::primaryScreen();
        if (scr)
            area = QRectF(scr->availableGeometry());
    }
    if (!area.isValid() || area.width() <= 0.0 || area.height() <= 0.0)
        area = QRectF(0, 0, 1280, 720);

    // Fit to 80% of the work area, preserving aspect ratio. Only display zoom is
    // changed; stored pixels and logical size stay native.
    qreal zoom = 1.0;
    const qreal maxW = area.width() * 0.8;
    const qreal maxH = area.height() * 0.8;
    if (logical.width() > maxW || logical.height() > maxH) {
        const qreal fit = qMin(maxW / logical.width(), maxH / logical.height());
        zoom = qBound(0.10, fit, 4.0);
        zoom = std::floor(zoom * 10000.0 + 1e-9) / 10000.0;
        if (zoom < 0.10)
            zoom = 0.10;
    }

    const QSize display = PinWindow::displaySizeFor(logical, zoom, 0);
    const QPointF centered(area.left() + (area.width() - display.width()) / 2.0,
                           area.top() + (area.height() - display.height()) / 2.0);
    const QPoint clamped = PinWindow::clampTopLeftToWorkAreas(centered.toPoint(), display, screenWorkAreas());

    PinRecord rec;
    rec.id = makeId();
    rec.fileName = rec.id + QStringLiteral(".png");
    rec.state = QStringLiteral("active");
    rec.source = qtshot::PinSource::Clipboard;
    rec.position = QPointF(clamped);
    rec.logicalSize = logical;
    rec.zoom = zoom;
    rec.rotation = 0;
    rec.flipH = false;
    rec.flipV = false;
    rec.opacity = 1.0;
    rec.topmost = true;
    rec.locked = false;
    rec.createdAt = QDateTime::currentDateTimeUtc();

    return createFromPrepared(rec, img, error);
}

bool PinManager::restoreRecordIntoWindow(const PinRecord &record, QString *error)
{
    if (m_windows.contains(record.id)) {
        setError(error, QStringLiteral("该贴图已经打开。"));
        return false;
    }
    QImage pixels;
    if (!loadPixels(record, &pixels, error))
        return false;

    const bool fromHistory = record.state == QLatin1String("history");
    PinRecord activeRec = record;
    activeRec.state = QStringLiteral("active");
    activeRec.closedAt = QDateTime();

    // Construct the window first (hidden, no persistence yet) so a failure here
    // does not leave a history record half-transitioned.
    PinWindow *w = makeWindow(activeRec, pixels);

    if (fromHistory) {
        QString err;
        if (!openStorageIfNeeded() || !m_repo->restoreFromHistory(record.id, &err)) {
            releaseWindow(w, false);
            setError(error, err.isEmpty() ? (m_storageError.isEmpty() ? QStringLiteral("无法恢复历史贴图。") : m_storageError) : err);
            return false;
        }
    }

    w->showAndActivate();
    if (!w->isVisible()) {
        releaseWindow(w, true);
        emitCountsIfChanged(true, true);
        setError(error, QStringLiteral("无法显示贴图窗口。"));
        return false;
    }
    emitCountsIfChanged(true, true);
    return true;
}

void PinManager::restoreAtStartup()
{
    if (m_startupRestored)
        return;
    m_startupRestored = true;
    if (m_shuttingDown)
        return;

    if (!openStorageIfNeeded()) {
        emit errorOccurred(QStringLiteral("无法恢复贴图：%1").arg(m_storageError));
        emitCountsIfChanged(true, true);
        return;
    }
    applySettings();

    const qtshot::AppSettings s = m_settings ? m_settings->settings() : qtshot::AppSettings{};
    if (!s.restoreOnStartup) {
        // Normal exit with restore off already moved everything to history; this
        // also catches an unclean exit (crash/forced kill). History rows are
        // never auto-opened.
        QString err;
        QString warn;
        if (!m_repo->closeAllActiveToHistory(&err, &warn)) {
            emit errorOccurred(QStringLiteral("启动恢复已关闭，但未能把上次的贴图转入历史：%1")
                                   .arg(err.isEmpty() ? QStringLiteral("未知错误") : err));
        } else if (!warn.isEmpty()) {
            emit noticeRequested(warn);
        }
        emitCountsIfChanged(true, true);
        return;
    }

    QString listErr;
    const QVector<PinRecord> actives = m_repo->activeRecords(&listErr);
    if (!listErr.isEmpty())
        emit errorOccurred(QStringLiteral("读取活动贴图失败：%1").arg(listErr));

    int skipped = 0;
    for (const PinRecord &rec : std::as_const(actives)) {
        if (m_shuttingDown)
            break;
        if (rec.state != QLatin1String("active"))
            continue;
        if (m_windows.contains(rec.id))
            continue;
        if (m_windows.size() >= qtshot::kMaxActivePins) {
            emit noticeRequested(PinRepo::limitReachedMessage());
            break;
        }
        QString err;
        if (!restoreRecordIntoWindow(rec, &err)) {
            if (looksLikeCorruptImageError(err) || err.contains(QStringLiteral("无法打开贴图窗口")))
                ++skipped; // damaged single entry: skip, keep DB row untouched
            else if (!err.isEmpty())
                emit errorOccurred(QStringLiteral("恢复贴图失败：%1").arg(err));
        }
    }
    if (skipped > 0)
        emit noticeRequested(QStringLiteral("有 %1 条贴图记录因图片缺失或损坏已跳过。").arg(skipped));
    emitCountsIfChanged(true, true);
}

bool PinManager::restoreLastClosed(QString *error)
{
    if (error)
        error->clear();
    if (m_shuttingDown) {
        setError(error, QStringLiteral("应用正在退出，无法恢复贴图。"));
        return false;
    }
    if (!openStorageIfNeeded()) {
        setError(error, m_storageError);
        return false;
    }
    if (m_windows.size() >= qtshot::kMaxActivePins || m_repo->activeCount() >= qtshot::kMaxActivePins) {
        setError(error, PinRepo::limitReachedMessage());
        return false;
    }

    QString listErr;
    const QVector<PinRecord> histories = m_repo->historyRecords(&listErr);
    if (!listErr.isEmpty()) {
        setError(error, QStringLiteral("读取贴图历史失败：%1").arg(listErr));
        return false;
    }
    if (histories.isEmpty()) {
        setError(error, QStringLiteral("没有可恢复的贴图。"));
        return false;
    }

    // Newest first. A record whose PNG is missing/corrupt is skipped (left
    // untouched in history) so one bad entry cannot block the others.
    int corrupt = 0;
    for (const PinRecord &rec : histories) {
        QString err;
        if (restoreRecordIntoWindow(rec, &err)) {
            if (corrupt > 0)
                emit noticeRequested(QStringLiteral("已跳过 %1 条图片损坏的历史贴图。").arg(corrupt));
            return true;
        }
        if (looksLikeCorruptImageError(err)) {
            ++corrupt;
            continue;
        }
        setError(error, err.trimmed().isEmpty() ? QStringLiteral("无法恢复贴图。") : err.trimmed());
        return false;
    }
    if (corrupt > 0)
        emit noticeRequested(QStringLiteral("历史贴图中有 %1 条图片已损坏，无法恢复。").arg(corrupt));
    setError(error, QStringLiteral("可恢复的贴图文件已损坏或丢失，无法恢复。"));
    return false;
}

bool PinManager::canRestore() const
{
    return historyCount() > 0;
}

int PinManager::activeCount() const
{
    return m_windows.size();
}

int PinManager::historyCount() const
{
    if (m_repo && m_repo->isOpen())
        return m_repo->historyCount();
    return 0;
}

void PinManager::clearHistory()
{
    if (!openStorageIfNeeded()) {
        emit errorOccurred(QStringLiteral("清空贴图历史失败：%1").arg(m_storageError));
        return;
    }
    QStringList removed;
    QString err;
    QString warn;
    if (!m_repo->clearHistory(&removed, &err, &warn)) {
        emit errorOccurred(QStringLiteral("清空贴图历史失败：%1").arg(err.isEmpty() ? QStringLiteral("未知错误") : err));
        return;
    }
    if (!warn.isEmpty())
        emit noticeRequested(warn);
    // Always notify after a successful clear, even when history was already empty.
    const int h = historyCount();
    m_lastHistoryCount = h;
    emit historyCountChanged(h);
}

void PinManager::handleCloseRequested(const QString &id)
{
    if (m_shuttingDown)
        return;
    PinWindow *w = m_windows.value(id, nullptr);
    if (!w)
        return;
    if (w->locked()) {
        emit noticeRequested(QStringLiteral("贴图已锁定，无法关闭。"));
        return;
    }
    if (!openStorageIfNeeded()) {
        emit errorOccurred(QStringLiteral("关闭贴图失败：%1").arg(m_storageError));
        return;
    }
    QString err;
    QString warn;
    if (!m_repo->closeToHistory(id, &err, &warn)) {
        // Keep the window visible: nothing is hidden until the commit succeeded.
        emit errorOccurred(QStringLiteral("关闭贴图失败：%1").arg(err.isEmpty() ? QStringLiteral("无法写入贴图历史。") : err));
        return;
    }
    releaseWindow(w, true);
    if (!warn.isEmpty())
        emit noticeRequested(warn);
    emitCountsIfChanged(true, true);
}

void PinManager::handleDestroyRequested(const QString &id)
{
    if (m_shuttingDown)
        return;
    PinWindow *w = m_windows.value(id, nullptr);
    if (!w)
        return;
    if (w->locked()) {
        emit noticeRequested(QStringLiteral("贴图已锁定，无法销毁。"));
        return;
    }
    if (!openStorageIfNeeded()) {
        emit errorOccurred(QStringLiteral("销毁贴图失败：%1").arg(m_storageError));
        return;
    }
    QString err;
    QString warn;
    if (!m_repo->destroy(id, &err, &warn)) {
        // Commit failed: keep the window displayed.
        emit errorOccurred(QStringLiteral("销毁贴图失败：%1").arg(err.isEmpty() ? QStringLiteral("无法删除贴图记录。") : err));
        return;
    }
    releaseWindow(w, true);
    if (!warn.isEmpty())
        emit noticeRequested(warn);
    emitCountsIfChanged(true, false);
}

void PinManager::handleWindowNotice(const QString &message)
{
    emit noticeRequested(message);
}

void PinManager::handleWindowError(const QString &message)
{
    emit errorOccurred(message);
}

void PinManager::prepareForShutdown()
{
    if (m_preparedForShutdown)
        return;
    m_preparedForShutdown = true;
    m_shuttingDown = true;

    const qtshot::AppSettings s = m_settings ? m_settings->settings() : qtshot::AppSettings{};
    if (!s.restoreOnStartup) {
        // Keep restore-on ON: active rows (including locked pins) stay active in
        // the DB. Restore OFF: move every active row (incl. locked) to history;
        // nothing is deleted and Ctrl+3 can bring them back next run.
        if (!openStorageIfNeeded()) {
            emit errorOccurred(QStringLiteral("退出时无法写入贴图历史：%1").arg(m_storageError));
        } else {
            QString err;
            QString warn;
            if (!m_repo->closeAllActiveToHistory(&err, &warn)) {
                emit errorOccurred(QStringLiteral("退出时无法写入贴图历史：%1").arg(err.isEmpty() ? QStringLiteral("未知错误") : err));
            } else if (!warn.isEmpty()) {
                emit noticeRequested(warn);
            }
        }
    }
    shutdownWindows();
    const int h = historyCount();
    if (h != m_lastHistoryCount) {
        m_lastHistoryCount = h;
        emit historyCountChanged(h);
    }
}
