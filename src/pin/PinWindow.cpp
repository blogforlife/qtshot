#include "PinWindow.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>

#include "contracts/Canvas.h"

namespace {

int normalizedRotation(int rotation)
{
    int r = rotation % 360;
    if (r < 0)
        r += 360;
    return ((r + 45) / 90 * 90) % 360;
}

QSize sizeFor(const QSizeF &logicalSize, qreal zoom, int rotation)
{
    const qreal w = qMax(1.0, logicalSize.width()) * zoom;
    const qreal h = qMax(1.0, logicalSize.height()) * zoom;
    const bool swap = (normalizedRotation(rotation) % 180) == 90;
    return QSize(qMax(1, qRound(swap ? h : w)), qMax(1, qRound(swap ? w : h)));
}

bool isDefaultTransform(const PinRecord &r)
{
    return qFuzzyCompare(r.zoom, 1.0) && normalizedRotation(r.rotation) == 0 && !r.flipH && !r.flipV
           && qFuzzyCompare(r.opacity, 1.0);
}

} // namespace

struct PinWindow::Private {
    PinWindow *q = nullptr;
    PinRecord record;
    qtshot::StoredImage image;
    qtshot::ImageOutputService *output = nullptr;
    PersistCallback persist;
    QVector<QRect> workAreaOverride;
    QTimer *toastTimer = nullptr;
    QString toastText;
    bool toastError = false;
    bool dragging = false;
    bool dragDirty = false;
    QPoint dragOffset;
    bool allowClose = false;
    int wheelAccumZoom = 0;
    int wheelAccumOpacity = 0;

    QVector<QRect> workAreas() const
    {
        if (!workAreaOverride.isEmpty())
            return workAreaOverride;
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

    PinRecord currentRecord() const
    {
        PinRecord r = record;
        r.position = QPointF(q->pos());
        return r;
    }

    void showToast(const QString &text, bool error)
    {
        toastText = text;
        toastError = error;
        if (toastTimer)
            toastTimer->start(2200);
        q->update();
    }

    void notifyMessage(const QString &text, bool error)
    {
        showToast(text, error);
        if (error)
            emit q->errorOccurred(text);
        else
            emit q->noticeRequested(text);
    }

    void reportError(const QString &text)
    {
        notifyMessage(text, true);
    }

    void rejectHint(const QString &text)
    {
        notifyMessage(text, false);
    }

    // Persists the desired record. On failure the previous display state is kept
    // (callers only apply their visual change after this returns true) and the
    // error is reported.
    bool commitRecord(const PinRecord &desired)
    {
        if (!persist)
            return true;
        QString err;
        if (!persist(desired, &err)) {
            reportError(err.trimmed().isEmpty() ? QStringLiteral("保存贴图状态失败。")
                                                : QStringLiteral("保存贴图状态失败：%1").arg(err));
            return false;
        }
        return true;
    }

    void finishDrag()
    {
        if (!dragging)
            return;
        dragging = false;
        q->unsetCursor();
        const PinRecord desired = currentRecord();
        record.position = desired.position;
        const bool dirty = dragDirty;
        dragDirty = false;
        if (dirty)
            commitRecord(desired);
    }

    // ---- state changes (all guarded by lock where required) ----

    void applyZoom(qreal requested, bool announce)
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法缩放（按 L 解锁）。"));
            return;
        }
        const qreal clamped = qBound(0.10, requested, 4.00);
        const qreal newZoom = qRound(clamped * 100.0) / 100.0;
        if (qFuzzyCompare(newZoom, record.zoom)) {
            if (requested > record.zoom)
                rejectHint(QStringLiteral("已达到最大缩放 400%。"));
            else
                rejectHint(QStringLiteral("已达到最小缩放 10%。"));
            return;
        }
        finishDrag();
        PinRecord desired = currentRecord();
        desired.zoom = newZoom;
        const QSize newSize = sizeFor(image.logicalSize, newZoom, desired.rotation);
        const QPoint clampedPos = clampTopLeftToWorkAreas(q->pos(), newSize, workAreas());
        desired.position = QPointF(clampedPos);
        if (!commitRecord(desired))
            return;
        record = desired;
        q->resize(newSize);
        q->move(clampedPos);
        q->update();
        if (announce)
            showToast(QStringLiteral("缩放 %1%").arg(qRound(newZoom * 100)), false);
    }

    void applyOpacity(qreal requested, bool announce)
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法调整不透明度（按 L 解锁）。"));
            return;
        }
        const qreal clamped = qBound(0.10, requested, 1.00);
        const qreal newOpacity = qRound(clamped * 100.0) / 100.0;
        if (qFuzzyCompare(newOpacity, record.opacity)) {
            if (requested > record.opacity)
                rejectHint(QStringLiteral("不透明度已达到最大值 100%。"));
            else
                rejectHint(QStringLiteral("不透明度已达到最小值 10%。"));
            return;
        }
        PinRecord desired = currentRecord();
        desired.opacity = newOpacity;
        if (!commitRecord(desired))
            return;
        record = desired;
        q->update();
        if (announce)
            showToast(QStringLiteral("不透明度 %1%").arg(qRound(newOpacity * 100)), false);
    }

    void applyRotation(int deltaDegrees)
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法旋转（按 L 解锁）。"));
            return;
        }
        finishDrag();
        PinRecord desired = currentRecord();
        desired.rotation = normalizedRotation(desired.rotation + deltaDegrees);
        const QSize oldSize = q->size();
        const QSize newSize = sizeFor(image.logicalSize, desired.zoom, desired.rotation);
        const QPointF oldCenter = QPointF(q->pos()) + QPointF(oldSize.width() / 2.0, oldSize.height() / 2.0);
        const QPoint newTopLeft(qRound(oldCenter.x() - newSize.width() / 2.0),
                                qRound(oldCenter.y() - newSize.height() / 2.0));
        const QPoint clampedPos = clampTopLeftToWorkAreas(newTopLeft, newSize, workAreas());
        desired.position = QPointF(clampedPos);
        if (!commitRecord(desired))
            return;
        record = desired;
        q->resize(newSize);
        q->move(clampedPos);
        q->update();
        showToast(deltaDegrees >= 0 ? QStringLiteral("已顺时针旋转 90°") : QStringLiteral("已逆时针旋转 90°"), false);
    }

    void applyFlip(bool horizontal)
    {
        if (record.locked) {
            rejectHint(horizontal ? QStringLiteral("贴图已锁定，无法水平翻转（按 L 解锁）。")
                                  : QStringLiteral("贴图已锁定，无法垂直翻转（按 L 解锁）。"));
            return;
        }
        PinRecord desired = currentRecord();
        if (horizontal)
            desired.flipH = !desired.flipH;
        else
            desired.flipV = !desired.flipV;
        if (!commitRecord(desired))
            return;
        record = desired;
        q->update();
        showToast(horizontal ? QStringLiteral("已水平翻转") : QStringLiteral("已垂直翻转"), false);
    }

    void applyResetTransform()
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法重置显示变换（按 L 解锁）。"));
            return;
        }
        if (isDefaultTransform(record)) {
            rejectHint(QStringLiteral("显示变换已是默认状态。"));
            return;
        }
        finishDrag();
        PinRecord desired = currentRecord();
        desired.zoom = 1.0;
        desired.rotation = 0;
        desired.flipH = false;
        desired.flipV = false;
        desired.opacity = 1.0;
        const QSize oldSize = q->size();
        const QSize newSize = sizeFor(image.logicalSize, 1.0, 0);
        const QPointF oldCenter = QPointF(q->pos()) + QPointF(oldSize.width() / 2.0, oldSize.height() / 2.0);
        const QPoint newTopLeft(qRound(oldCenter.x() - newSize.width() / 2.0),
                                qRound(oldCenter.y() - newSize.height() / 2.0));
        const QPoint clampedPos = clampTopLeftToWorkAreas(newTopLeft, newSize, workAreas());
        desired.position = QPointF(clampedPos);
        if (!commitRecord(desired))
            return;
        record = desired;
        q->resize(newSize);
        q->move(clampedPos);
        q->update();
        showToast(QStringLiteral("已重置显示变换"), false);
    }

    void applyTopmost(bool on)
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法切换置顶（按 L 解锁）。"));
            return;
        }
        if (on == record.topmost)
            return;
        finishDrag();
        PinRecord desired = currentRecord();
        desired.topmost = on;
        const QPoint keepPos(qRound(desired.position.x()), qRound(desired.position.y()));
        desired.position = QPointF(keepPos);
        if (!commitRecord(desired))
            return;
        record = desired;

        const bool wasVisible = q->isVisible();
        const bool hadFocus = q->isActiveWindow() || q->hasFocus();
        // setWindowFlag() on a visible top-level window hides it and recreates
        // the native window (required to change WindowStaysOnTopHint). The object
        // itself stays alive; re-show it at the same position and focus.
        q->setWindowFlag(Qt::WindowStaysOnTopHint, on);
        q->move(keepPos);
        if (wasVisible) {
            q->show();
            if (hadFocus) {
                q->raise();
                q->activateWindow();
                q->setFocus(Qt::ActiveWindowFocusReason);
            }
        }
        q->update();
        showToast(on ? QStringLiteral("已保持置顶") : QStringLiteral("已取消置顶，可从任务栏找回"), false);
    }

    void applyLocked(bool on)
    {
        if (on == record.locked)
            return;
        if (on)
            finishDrag();
        PinRecord desired = currentRecord();
        desired.locked = on;
        if (!commitRecord(desired))
            return;
        record = desired;
        if (on) {
            dragging = false;
            q->unsetCursor();
        }
        q->update();
        showToast(on ? QStringLiteral("已锁定贴图（按 L 解锁）") : QStringLiteral("已解锁贴图"), false);
    }

    // ---- output (always original stored pixels) ----

    void doCopy()
    {
        if (!output) {
            reportError(QStringLiteral("复制失败：输出服务不可用。"));
            return;
        }
        QString err;
        if (output->copyImage(image.pixels, &err)) {
            notifyMessage(QStringLiteral("已复制到剪贴板"), false);
        } else {
            reportError(QStringLiteral("复制失败：%1").arg(err.trimmed().isEmpty() ? QStringLiteral("剪贴板暂时不可用") : err.trimmed()));
        }
    }

    void doSaveAs()
    {
        if (!output) {
            reportError(QStringLiteral("保存失败：输出服务不可用。"));
            return;
        }
        QString err;
        QString savedPath;
        if (output->saveImageAs(image.pixels, q, &savedPath, &err)) {
            notifyMessage(savedPath.trimmed().isEmpty()
                              ? QStringLiteral("已保存")
                              : QStringLiteral("已保存：%1").arg(QDir::toNativeSeparators(savedPath)),
                          false);
            return;
        }
        const QString trimmed = err.trimmed();
        if (trimmed.isEmpty() || trimmed.contains(QStringLiteral("取消")) || trimmed.contains(QLatin1String("cancel"), Qt::CaseInsensitive))
            return; // user cancelled: no output, no error
        reportError(QStringLiteral("保存失败：%1").arg(trimmed));
    }

    void doQuickSave()
    {
        if (!output) {
            reportError(QStringLiteral("快速保存失败：输出服务不可用。"));
            return;
        }
        QString err;
        QString savedPath;
        if (output->quickSave(image.pixels, &savedPath, &err)) {
            notifyMessage(savedPath.trimmed().isEmpty()
                              ? QStringLiteral("已快速保存")
                              : QStringLiteral("已快速保存：%1").arg(QDir::toNativeSeparators(savedPath)),
                          false);
            return;
        }
        reportError(QStringLiteral("快速保存失败：%1")
                        .arg(err.trimmed().isEmpty() ? QStringLiteral("无法写入快速保存目录") : err.trimmed()));
    }

    void confirmDestroy()
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法销毁（按 L 解锁）。"));
            return;
        }
        QMessageBox box(q);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("销毁贴图"));
        box.setText(QStringLiteral("确定要永久销毁这张贴图吗？"));
        box.setInformativeText(QStringLiteral("销毁后窗口、历史记录和缓存图片都会被删除，无法通过 Ctrl+3 恢复。"));
        QPushButton *destroyButton = box.addButton(QStringLiteral("销毁"), QMessageBox::DestructiveRole);
        QPushButton *cancelButton = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(cancelButton);
        box.setEscapeButton(cancelButton);
        box.exec();
        if (box.clickedButton() == destroyButton)
            emit q->destroyRequested(record.id);
    }

    void requestClose()
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法关闭（按 L 解锁）。"));
            return;
        }
        emit q->closeRequested(record.id);
    }

    void moveBy(int dx, int dy)
    {
        if (record.locked) {
            rejectHint(QStringLiteral("贴图已锁定，无法移动（按 L 解锁）。"));
            return;
        }
        finishDrag();
        const QPoint raw = q->pos() + QPoint(dx, dy);
        const QPoint clamped = clampTopLeftToWorkAreas(raw, q->size(), workAreas());
        if (clamped == q->pos()) {
            if (raw != clamped)
                showToast(QStringLiteral("已到可见区域边界"), false);
            return;
        }
        q->move(clamped);
        const PinRecord desired = currentRecord();
        record.position = desired.position;
        commitRecord(desired);
    }

    void buildContextMenu(QMenu &menu)
    {
        const bool locked = record.locked;

        QAction *copyAct = menu.addAction(QStringLiteral("复制"));
        copyAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+C")));
        copyAct->setObjectName(QStringLiteral("pinActionCopy"));
        QObject::connect(copyAct, &QAction::triggered, q, [this] { doCopy(); });

        QAction *saveAsAct = menu.addAction(QStringLiteral("保存为…"));
        saveAsAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
        saveAsAct->setObjectName(QStringLiteral("pinActionSaveAs"));
        QObject::connect(saveAsAct, &QAction::triggered, q, [this] { doSaveAs(); });

        QAction *quickSaveAct = menu.addAction(QStringLiteral("快速保存"));
        quickSaveAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
        quickSaveAct->setObjectName(QStringLiteral("pinActionQuickSave"));
        QObject::connect(quickSaveAct, &QAction::triggered, q, [this] { doQuickSave(); });

        menu.addSeparator();

        QAction *topAct = menu.addAction(QStringLiteral("保持置顶"));
        topAct->setCheckable(true);
        topAct->setChecked(record.topmost);
        topAct->setEnabled(!locked);
        topAct->setObjectName(QStringLiteral("pinActionTopmost"));
        if (locked)
            topAct->setToolTip(QStringLiteral("贴图已锁定，解锁后可切换置顶"));
        QObject::connect(topAct, &QAction::triggered, q, [this](bool checked) { applyTopmost(checked); });

        QAction *lockAct = menu.addAction(locked ? QStringLiteral("解锁") : QStringLiteral("锁定"));
        lockAct->setObjectName(QStringLiteral("pinActionLock"));
        QObject::connect(lockAct, &QAction::triggered, q, [this] { applyLocked(!record.locked); });

        menu.addSeparator();

        QAction *cwAct = menu.addAction(QStringLiteral("顺时针旋转 90°"));
        cwAct->setEnabled(!locked);
        cwAct->setObjectName(QStringLiteral("pinActionRotateCW"));
        QObject::connect(cwAct, &QAction::triggered, q, [this] { applyRotation(90); });

        QAction *ccwAct = menu.addAction(QStringLiteral("逆时针旋转 90°"));
        ccwAct->setEnabled(!locked);
        ccwAct->setObjectName(QStringLiteral("pinActionRotateCCW"));
        QObject::connect(ccwAct, &QAction::triggered, q, [this] { applyRotation(-90); });

        QAction *flipHAct = menu.addAction(QStringLiteral("水平翻转"));
        flipHAct->setCheckable(true);
        flipHAct->setChecked(record.flipH);
        flipHAct->setEnabled(!locked);
        flipHAct->setObjectName(QStringLiteral("pinActionFlipH"));
        QObject::connect(flipHAct, &QAction::triggered, q, [this](bool checked) {
            if (checked != record.flipH)
                applyFlip(true);
        });

        QAction *flipVAct = menu.addAction(QStringLiteral("垂直翻转"));
        flipVAct->setCheckable(true);
        flipVAct->setChecked(record.flipV);
        flipVAct->setEnabled(!locked);
        flipVAct->setObjectName(QStringLiteral("pinActionFlipV"));
        QObject::connect(flipVAct, &QAction::triggered, q, [this](bool checked) {
            if (checked != record.flipV)
                applyFlip(false);
        });

        QAction *resetAct = menu.addAction(QStringLiteral("重置显示变换"));
        resetAct->setEnabled(!locked && !isDefaultTransform(record));
        resetAct->setObjectName(QStringLiteral("pinActionResetTransform"));
        QObject::connect(resetAct, &QAction::triggered, q, [this] { applyResetTransform(); });

        menu.addSeparator();

        QAction *closeAct = menu.addAction(QStringLiteral("关闭"));
        closeAct->setShortcut(QKeySequence(Qt::Key_Escape));
        closeAct->setEnabled(!locked);
        closeAct->setObjectName(QStringLiteral("pinActionClose"));
        if (locked)
            closeAct->setToolTip(QStringLiteral("贴图已锁定，解锁后可关闭"));
        QObject::connect(closeAct, &QAction::triggered, q, [this] { requestClose(); });

        QAction *destroyAct = menu.addAction(QStringLiteral("销毁…"));
        destroyAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
        destroyAct->setEnabled(!locked);
        destroyAct->setObjectName(QStringLiteral("pinActionDestroy"));
        if (locked)
            destroyAct->setToolTip(QStringLiteral("贴图已锁定，解锁后可销毁"));
        QObject::connect(destroyAct, &QAction::triggered, q, [this] { confirmDestroy(); });
    }
};

PinWindow::PinWindow(const PinRecord &record, const QImage &pixels, QWidget *parent)
    : QWidget(parent)
    , d(new Private)
{
    d->q = this;
    d->record = record;
    d->record.rotation = normalizedRotation(d->record.rotation);
    d->record.zoom = qBound(0.10, d->record.zoom, 4.00);
    d->record.opacity = qBound(0.10, d->record.opacity, 1.00);
    d->image.pixels = pixels;
    d->image.logicalSize = record.logicalSize;
    if (d->image.logicalSize.width() <= 0.0 || d->image.logicalSize.height() <= 0.0) {
        d->image.logicalSize = pixels.isNull() ? QSizeF(1, 1)
                                               : QSizeF(pixels.width() / qMax(1.0, pixels.devicePixelRatio()),
                                                        pixels.height() / qMax(1.0, pixels.devicePixelRatio()));
        d->record.logicalSize = d->image.logicalSize;
    }

    Qt::WindowFlags flags = Qt::Window | Qt::FramelessWindowHint;
    if (d->record.topmost)
        flags |= Qt::WindowStaysOnTopHint;
    setWindowFlags(flags);
    // Let the stored image's alpha show the desktop through: no opaque fill.
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(false);
    setWindowTitle(QStringLiteral("QtShot 贴图"));
    setCursor(Qt::OpenHandCursor);
    setMinimumSize(0, 0);

    d->toastTimer = new QTimer(this);
    d->toastTimer->setSingleShot(true);
    connect(d->toastTimer, &QTimer::timeout, this, [this] {
        d->toastText.clear();
        update();
    });

    resize(displaySize());
    move(record.position.toPoint());
}

PinWindow::~PinWindow()
{
    delete d;
    d = nullptr;
}

QString PinWindow::pinId() const
{
    return d->record.id;
}

PinRecord PinWindow::record() const
{
    return d->currentRecord();
}

const qtshot::StoredImage &PinWindow::storedImage() const
{
    return d->image;
}

const QImage &PinWindow::originalPixels() const
{
    return d->image.pixels;
}

qreal PinWindow::zoom() const
{
    return d->record.zoom;
}

int PinWindow::rotation() const
{
    return d->record.rotation;
}

bool PinWindow::flipH() const
{
    return d->record.flipH;
}

bool PinWindow::flipV() const
{
    return d->record.flipV;
}

qreal PinWindow::opacity() const
{
    return d->record.opacity;
}

bool PinWindow::topmost() const
{
    return d->record.topmost;
}

bool PinWindow::locked() const
{
    return d->record.locked;
}

bool PinWindow::hasActiveModalDialog() const
{
    return QApplication::activeModalWidget() != nullptr;
}

QSize PinWindow::displaySize() const
{
    return displaySizeFor(d->image.logicalSize, d->record.zoom, d->record.rotation);
}

QSize PinWindow::displaySizeFor(const QSizeF &logicalSize, qreal zoom, int rotation)
{
    return sizeFor(logicalSize, zoom, rotation);
}

void PinWindow::setOutputService(qtshot::ImageOutputService *output)
{
    d->output = output;
}

void PinWindow::setPersistCallback(PersistCallback callback)
{
    d->persist = std::move(callback);
}

void PinWindow::setWorkAreaOverride(const QVector<QRect> &workAreas)
{
    d->workAreaOverride = workAreas;
}

QPoint PinWindow::clampTopLeftToWorkAreas(const QPoint &topLeft, const QSize &size, const QVector<QRect> &workAreas)
{
    if (workAreas.isEmpty())
        return topLeft;
    const int w = qMax(1, size.width());
    const int h = qMax(1, size.height());
    const int visW = qMin(48, w);
    const int visH = qMin(48, h);

    bool have = false;
    QPoint best = topLeft;
    qint64 bestDist = 0;
    for (const QRect &area : workAreas) {
        if (area.isEmpty())
            continue;
        // Valid top-left ranges that leave at least visW x visH of the window
        // inside this work area (or the whole window when it is smaller than 48).
        const int minX = area.left() + visW - w;
        const int maxX = area.right() - visW + 1;
        const int minY = area.top() + visH - h;
        const int maxY = area.bottom() - visH + 1;
        QPoint candidate;
        candidate.setX(qBound(minX, topLeft.x(), qMax(minX, maxX)));
        candidate.setY(qBound(minY, topLeft.y(), qMax(minY, maxY)));
        const qint64 dx = qint64(candidate.x()) - topLeft.x();
        const qint64 dy = qint64(candidate.y()) - topLeft.y();
        const qint64 dist = dx * dx + dy * dy;
        if (!have || dist < bestDist) {
            have = true;
            best = candidate;
            bestDist = dist;
        }
    }
    return have ? best : topLeft;
}

bool PinWindow::ensureVisibleOnScreens()
{
    const QVector<QRect> areas = d->workAreas();
    const QPoint cur = pos();
    const QPoint clamped = clampTopLeftToWorkAreas(cur, size(), areas);
    if (clamped == cur) {
        // Keep the in-memory record in sync with the real window position.
        if (QPoint(qRound(d->record.position.x()), qRound(d->record.position.y())) != cur) {
            const PinRecord desired = d->currentRecord();
            if (d->commitRecord(desired))
                d->record.position = desired.position;
        }
        return false;
    }
    PinRecord desired = d->currentRecord();
    desired.position = QPointF(clamped);
    if (!d->commitRecord(desired))
        d->record.position = desired.position; // window still becomes visible
    else
        d->record = desired;
    move(clamped);
    return true;
}

void PinWindow::showAndActivate()
{
    ensureVisibleOnScreens();
    show();
    raise();
    activateWindow();
    setFocus(Qt::ActiveWindowFocusReason);
}

void PinWindow::closeForManager()
{
    d->allowClose = true;
    close();
    d->allowClose = false;
}

void PinWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (!d->image.pixels.isNull() && width() > 0 && height() > 0) {
        const QRectF logical(0, 0, d->image.logicalSize.width(), d->image.logicalSize.height());
        p.save();
        // Opacity applies only to the image layer; badge and toast are drawn at
        // full opacity afterwards. The window itself is never made translucent
        // with setWindowOpacity().
        p.setOpacity(d->record.opacity);
        QTransform t;
        t.translate(width() / 2.0, height() / 2.0);
        t.rotate(d->record.rotation);
        t.scale(d->record.flipH ? -1.0 : 1.0, d->record.flipV ? -1.0 : 1.0);
        t.scale(d->record.zoom, d->record.zoom);
        t.translate(-logical.width() / 2.0, -logical.height() / 2.0);
        p.setTransform(t);
        p.drawImage(logical, d->image.pixels);
        p.restore();
    }

    // ---- self-drawn lock badge (never part of stored pixels or output) ----
    if (d->record.locked) {
        const QString lockText = QStringLiteral("已锁定");
        QFont bf = font();
        bf.setBold(true);
        if (bf.pointSizeF() > 0)
            bf.setPointSizeF(qMax(8.0, qMin(10.0, bf.pointSizeF() * 0.85)));
        QFontMetrics fm(bf);
        const int fullW = 10 + 9 + 4 + fm.horizontalAdvance(lockText) + 8;
        const int fullH = qMax(20, fm.height() + 6);
        if (width() >= fullW + 10 && height() >= fullH + 10) {
            const int bx = width() - fullW - 6;
            const int by = 6;
            const QRectF badge(bx, by, fullW, fullH);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(22, 22, 24, 200));
            p.drawRoundedRect(badge, 6, 6);

            // padlock body + shackle
            const QColor ink(255, 255, 255, 238);
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            const QRectF body(bx + 8, by + fullH / 2.0 - 1.5, 9.5, 7.5);
            p.drawRoundedRect(body, 1.8, 1.8);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(ink, 1.7));
            p.drawArc(QRectF(bx + 9.6, by + 4.2, 6.3, 8.6), 0, 180 * 16);

            p.setPen(ink);
            p.setFont(bf);
            p.drawText(QRectF(bx + 22, by, fullW - 26, fullH), Qt::AlignVCenter | Qt::AlignLeft, lockText);
        } else if (width() >= 14 && height() >= 14) {
            // Very small pin: compact lock glyph at top-left so the identifier
            // remains visible without covering the whole image.
            const QColor ink(255, 255, 255, 235);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(22, 22, 24, 190));
            p.drawRoundedRect(QRectF(2, 2, 15, 15), 4, 4);
            p.setBrush(ink);
            p.drawRoundedRect(QRectF(6, 9, 7, 5.5), 1.2, 1.2);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(ink, 1.4));
            p.drawArc(QRectF(7.1, 5.6, 4.8, 6.5), 0, 180 * 16);
        }
    }

    // ---- transient light toast (boundary / lock reasons / save results) ----
    if (!d->toastText.isEmpty() && width() > 0 && height() > 0) {
        QFont tf = font();
        if (tf.pointSizeF() > 0)
            tf.setPointSizeF(qMax(8.0, qMin(10.0, tf.pointSizeF() * 0.9)));
        tf.setBold(false);
        QFontMetrics fm(tf);
        const QString text = fm.elidedText(d->toastText, Qt::ElideMiddle, qMax(40, width() - 24));
        const int tw = qMin(width(), fm.horizontalAdvance(text) + 16);
        const int th = fm.height() + 10;
        const QRectF box((width() - tw) / 2.0, qMax(2, height() - th - 8), tw, th);
        p.setPen(Qt::NoPen);
        p.setBrush(d->toastError ? QColor(150, 32, 32, 225) : QColor(20, 20, 22, 210));
        p.drawRoundedRect(box, 5, 5);
        p.setPen(QColor(255, 255, 255, 245));
        p.setFont(tf);
        p.drawText(box.adjusted(6, 0, -6, 0), Qt::AlignCenter, text);
    }
}

void PinWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        setFocus(Qt::MouseFocusReason);
        activateWindow();
        if (d->record.locked) {
            d->rejectHint(QStringLiteral("贴图已锁定，解锁后可移动（按 L）。"));
            event->accept();
            return;
        }
        d->dragging = true;
        d->dragDirty = false;
        d->dragOffset = event->globalPosition().toPoint() - pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    // Right and middle buttons never move the pin. The right-button context
    // menu is handled in contextMenuEvent().
    QWidget::mousePressEvent(event);
}

void PinWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (d->dragging && (event->buttons() & Qt::LeftButton)) {
        if (d->record.locked) {
            d->finishDrag();
            event->accept();
            return;
        }
        const QPoint raw = event->globalPosition().toPoint() - d->dragOffset;
        const QPoint clamped = clampTopLeftToWorkAreas(raw, size(), d->workAreas());
        if (clamped != pos()) {
            move(clamped);
            d->dragDirty = true;
            d->record.position = QPointF(clamped);
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void PinWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && d->dragging) {
        d->finishDrag();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent *event)
{
    // No unplanned double-click action; swallow so it cannot start a second drag.
    event->accept();
}

void PinWindow::wheelEvent(QWheelEvent *event)
{
    if (d->record.locked) {
        d->rejectHint(QStringLiteral("贴图已锁定，无法缩放或调整不透明度（按 L 解锁）。"));
        event->accept();
        return;
    }
    const QPoint deltaPos = event->angleDelta();
    const int delta = deltaPos.y() != 0 ? deltaPos.y() : deltaPos.x();
    if (delta == 0) {
        event->accept();
        return;
    }
    const bool opacityMode = event->modifiers().testFlag(Qt::ControlModifier);
    int &accum = opacityMode ? d->wheelAccumOpacity : d->wheelAccumZoom;
    accum += delta;
    const int steps = accum / 120;
    accum -= steps * 120;
    if (steps == 0) {
        event->accept();
        return;
    }
    if (opacityMode)
        d->applyOpacity(d->record.opacity + 0.05 * steps, true);
    else
        d->applyZoom(d->record.zoom + 0.10 * steps, true);
    event->accept();
}

void PinWindow::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool shift = mods.testFlag(Qt::ShiftModifier);
    const bool alt = mods.testFlag(Qt::AltModifier);
    const bool meta = mods.testFlag(Qt::MetaModifier);
    const int key = event->key();
    const bool autoRepeat = event->isAutoRepeat();

    if (key == Qt::Key_L && !ctrl && !shift && !alt && !meta) {
        if (!autoRepeat)
            d->applyLocked(!d->record.locked);
        event->accept();
        return;
    }

    if (ctrl && !alt && !meta) {
        if (key == Qt::Key_C && !shift) {
            if (!autoRepeat)
                d->doCopy();
            event->accept();
            return;
        }
        if (key == Qt::Key_S) {
            if (!autoRepeat) {
                if (shift)
                    d->doQuickSave();
                else
                    d->doSaveAs();
            }
            event->accept();
            return;
        }
        if (key == Qt::Key_D && !shift) {
            if (!autoRepeat) {
                if (d->record.locked)
                    d->rejectHint(QStringLiteral("贴图已锁定，无法销毁（按 L 解锁）。"));
                else
                    d->confirmDestroy();
            }
            event->accept();
            return;
        }
    }

    if (key == Qt::Key_Escape) {
        if (!autoRepeat)
            d->requestClose();
        event->accept();
        return;
    }

    if (key == Qt::Key_T && !ctrl && !shift && !alt && !meta) {
        if (!autoRepeat)
            d->applyTopmost(!d->record.topmost);
        event->accept();
        return;
    }

    if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down) {
        const int step = shift ? 10 : 1;
        int dx = 0;
        int dy = 0;
        if (key == Qt::Key_Left)
            dx = -step;
        else if (key == Qt::Key_Right)
            dx = step;
        else if (key == Qt::Key_Up)
            dy = -step;
        else
            dy = step;
        d->moveBy(dx, dy);
        event->accept();
        return;
    }

    QWidget::keyPressEvent(event);
}

void PinWindow::contextMenuEvent(QContextMenuEvent *event)
{
    // Right click must not move the pin; just show the menu at the cursor.
    QMenu menu(this);
    d->buildContextMenu(menu);
    menu.exec(event->globalPos());
    event->accept();
}

void PinWindow::closeEvent(QCloseEvent *event)
{
    if (d->allowClose) {
        event->accept();
        return;
    }
    // Window-manager close (Alt+F4 / taskbar close): route through PinManager so
    // the history transition commits first. The pin is never destroyed here.
    event->ignore();
    d->requestClose();
}

void PinWindow::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    update();
}

void PinWindow::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    update();
}

void PinWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event && (event->type() == QEvent::ActivationChange || event->type() == QEvent::WindowStateChange))
        update();
}
