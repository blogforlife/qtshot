#include "contracts/Overlay.h"

#include "contracts/Canvas.h"
#include "contracts/Pin.h"
#include "contracts/Platform.h"
#include "overlay/OverlayWindow.h"
#include "overlay/SelectionGeometry.h"

#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QVector>

namespace qtshot {

namespace {

enum class SessionState {
    Idle,
    Starting,
    Selecting,
    Annotating,
    Outputting,
};

QString defaultSuccessMessage(OutputAction action)
{
    switch (action) {
    case OutputAction::Copy:
        return QStringLiteral("已复制到剪贴板");
    case OutputAction::Save:
        return QStringLiteral("已保存");
    case OutputAction::QuickSave:
        return QStringLiteral("已快速保存");
    case OutputAction::Pin:
        return QStringLiteral("已贴图");
    default:
        break;
    }
    return QStringLiteral("已完成");
}

QString defaultErrorMessage(OutputAction action)
{
    switch (action) {
    case OutputAction::Copy:
        return QStringLiteral("复制失败，请重试。");
    case OutputAction::Save:
        return QStringLiteral("保存失败，请重试。");
    case OutputAction::QuickSave:
        return QStringLiteral("快速保存失败，请重试。");
    case OutputAction::Pin:
        return QStringLiteral("贴图失败，请重试。");
    default:
        break;
    }
    return QStringLiteral("操作失败，请重试。");
}

QRect roundedLogicalRect(const QRectF &r)
{
    return QRect(qRound(r.x()), qRound(r.y()), qRound(r.width()), qRound(r.height()));
}

} // namespace

class ScreenshotSessionController::Private {
public:
    explicit Private(ScreenshotSessionController *owner)
        : q(owner)
    {
    }

    ~Private()
    {
        for (const QMetaObject::Connection &c : guiConnections)
            QObject::disconnect(c);
        guiConnections.clear();
    }

    ScreenshotSessionController *q = nullptr;
    ScreenshotDependencies deps;
    SessionState state = SessionState::Idle;
    QPointer<overlay::OverlayWindow> overlay;
    QPointer<AnnotationController> controller;
    FrozenFrame frame;
    bool magnifierEnabled = true;
    StyleDefaults styleDefaults;
    bool hotkeysSuspended = false;
    bool inOutputCall = false;
    QVector<overlay::OverlayWindow *> retiredOverlays;
    QVector<QMetaObject::Connection> guiConnections;
    QSet<QScreen *> connectedScreens;
    bool guiConnected = false;

    // ----- connection setup -----
    void connectGuiSignals();
    void watchScreen(QScreen *screen);
    bool isTargetScreen(QScreen *screen) const;
    void abortForDisplayChange(const QString &reason);

    // ----- active session plumbing -----
    void connectOverlaySignals(overlay::OverlayWindow *ov);
    bool applySelectionSnapshot(const QRectF &localSelection);
    void handleSelectionCommitted(const QRectF &localRect);
    void handleSelectionChangeRequested(const QRectF &localRect);
    void handleOutputRequested(OutputAction action);
    void finishSession(bool completed, const QString &notice);
    void flushRetired();
};

void ScreenshotSessionController::Private::watchScreen(QScreen *screen)
{
    if (!screen || connectedScreens.contains(screen) || !q)
        return;
    connectedScreens.insert(screen);
    auto onScreenChanged = [this, screen] {
        if (state == SessionState::Idle)
            return;
        if (isTargetScreen(screen))
            abortForDisplayChange(QStringLiteral("显示器设置已变化，截图已取消。"));
    };
    guiConnections.append(QObject::connect(screen, &QScreen::geometryChanged, q,
                                           [onScreenChanged](const QRect &) { onScreenChanged(); }));
    guiConnections.append(QObject::connect(screen, &QScreen::availableGeometryChanged, q,
                                           [onScreenChanged](const QRect &) { onScreenChanged(); }));
    guiConnections.append(QObject::connect(screen, &QScreen::logicalDotsPerInchChanged, q,
                                           [onScreenChanged](qreal) { onScreenChanged(); }));
    guiConnections.append(QObject::connect(screen, &QScreen::physicalDotsPerInchChanged, q,
                                           [onScreenChanged](qreal) { onScreenChanged(); }));
    guiConnections.append(QObject::connect(screen, &QScreen::virtualGeometryChanged, q,
                                           [onScreenChanged](const QRect &) { onScreenChanged(); }));
    guiConnections.append(QObject::connect(screen, &QObject::destroyed, q, [this, screen] {
        connectedScreens.remove(screen);
    }));
}

void ScreenshotSessionController::Private::connectGuiSignals()
{
    if (guiConnected)
        return;
    auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    if (!app)
        return;
    guiConnected = true;
    guiConnections.append(QObject::connect(app, &QGuiApplication::screenAdded, q,
                                           [this](QScreen *screen) {
        watchScreen(screen);
        if (state != SessionState::Idle)
            abortForDisplayChange(QStringLiteral("显示器配置已变化，截图已取消。"));
    }));
    guiConnections.append(QObject::connect(app, &QGuiApplication::screenRemoved, q,
                                           [this](QScreen *) {
        if (state != SessionState::Idle)
            abortForDisplayChange(QStringLiteral("显示器配置已变化，截图已取消。"));
    }));
    guiConnections.append(QObject::connect(app, &QGuiApplication::primaryScreenChanged, q,
                                           [this](QScreen *) {
        if (state != SessionState::Idle)
            abortForDisplayChange(QStringLiteral("主显示器已变化，截图已取消。"));
    }));
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (QScreen *screen : screens)
        watchScreen(screen);
}

bool ScreenshotSessionController::Private::isTargetScreen(QScreen *screen) const
{
    if (!screen)
        return false;
    if (!frame.monitorId.isEmpty() && screen->name() == frame.monitorId)
        return true;
    if (!frame.logicalGeometry.isEmpty()
        && screen->geometry().intersects(roundedLogicalRect(frame.logicalGeometry))) {
        return true;
    }
    if (overlay && overlay->screen() == screen)
        return true;
    return false;
}

void ScreenshotSessionController::Private::abortForDisplayChange(const QString &reason)
{
    if (state == SessionState::Idle)
        return;
    finishSession(false, reason);
}

void ScreenshotSessionController::Private::flushRetired()
{
    const QVector<overlay::OverlayWindow *> retired = retiredOverlays;
    retiredOverlays.clear();
    for (overlay::OverlayWindow *ov : retired) {
        if (ov)
            ov->deleteLater();
    }
}

void ScreenshotSessionController::Private::finishSession(bool completed, const QString &notice)
{
    if (state == SessionState::Idle)
        return;
    overlay::OverlayWindow *ov = overlay.data();
    overlay = nullptr;
    controller = nullptr;
    state = SessionState::Idle;

    if (ov) {
        ov->prepareForClose();
        ov->hide();
        ov->unsetCursor();
        if (inOutputCall) {
            // A modal save dialog may still be running. Its parent must stay alive until the
            // synchronous output call returns, otherwise Qt would destroy the dialog mid-exec.
            retiredOverlays.append(ov);
        } else {
            ov->deleteLater();
        }
    }

    if (hotkeysSuspended) {
        hotkeysSuspended = false;
        if (deps.hotkeys)
            deps.hotkeys->setSuspended(false);
    }

    emit q->sessionEnded(completed);
    if (!notice.isEmpty())
        emit q->noticeRequested(notice);
}

void ScreenshotSessionController::Private::connectOverlaySignals(overlay::OverlayWindow *ov)
{
    QObject::connect(ov, &overlay::OverlayWindow::selectionCommitted, q,
                     [this](const QRectF &rect) { handleSelectionCommitted(rect); });
    QObject::connect(ov, &overlay::OverlayWindow::selectionChangeRequested, q,
                     [this](const QRectF &rect) { handleSelectionChangeRequested(rect); });
    QObject::connect(ov, &overlay::OverlayWindow::cancelRequested, q, [this] {
        if (q)
            q->cancel();
    });
    QObject::connect(ov, &overlay::OverlayWindow::outputRequested, q,
                     [this](OutputAction action) { handleOutputRequested(action); });
}

bool ScreenshotSessionController::Private::applySelectionSnapshot(const QRectF &localSelection)
{
    if (!controller || !overlay)
        return false;
    const QRectF local = overlay::clampSelection(localSelection, overlay->screenRect());
    if (local.width() < overlay::kMinSelectionLogical
        || local.height() < overlay::kMinSelectionLogical)
        return false;

    const FrozenFrame &f = frame;
    if (f.pixels.isNull() || f.pixels.width() <= 0 || f.pixels.height() <= 0)
        return false;
    const QRect crop = overlay::physicalCropRect(local, f.pixels.size(), f.scaleX, f.scaleY);
    if (crop.isEmpty())
        return false;
    const QImage base = f.pixels.copy(crop);
    if (base.isNull() || base.width() <= 0 || base.height() <= 0)
        return false;

    SelectionSnapshot snapshot;
    snapshot.logicalRect = local;
    snapshot.basePixels = base;
    snapshot.logicalSize = local.size();
    snapshot.scaleX = f.scaleX;
    snapshot.scaleY = f.scaleY;
    controller->setSnapshot(snapshot);
    return true;
}

void ScreenshotSessionController::Private::handleSelectionCommitted(const QRectF &localRect)
{
    if (state != SessionState::Selecting || !overlay || !controller)
        return;
    if (!applySelectionSnapshot(localRect)) {
        if (overlay)
            overlay->showToast(QStringLiteral("无法创建该选区，请重新框选。"),
                               ui::Toast::Level::Error, 3500);
        return;
    }
    state = SessionState::Annotating;
    overlay->enterAnnotating(localRect, controller);
}

void ScreenshotSessionController::Private::handleSelectionChangeRequested(const QRectF &localRect)
{
    if (state != SessionState::Annotating || !overlay || !controller)
        return;
    if (controller->objectCount() > 0 || controller->isEditingText())
        return;
    if (!applySelectionSnapshot(localRect))
        return;
    overlay->applySelection(localRect);
}

void ScreenshotSessionController::Private::handleOutputRequested(OutputAction action)
{
    if (action != OutputAction::Copy && action != OutputAction::Save
        && action != OutputAction::QuickSave && action != OutputAction::Pin)
        return;
    if (state != SessionState::Annotating || !overlay || !controller)
        return;
    if (overlay->isOutputting())
        return;

    // Output while editing text counts as clicking outside: move focus away so Agent C
    // commits a non-empty text object before compositing.
    if (controller->isEditingText()) {
        QPointer<AnnotationController> ctrlGuard(controller);
        overlay->focusAnnotation();
        if (ctrlGuard && ctrlGuard->isEditingText() && overlay)
            overlay->setFocus(Qt::OtherFocusReason);
        if (state != SessionState::Annotating || !overlay || !controller)
            return;
        if (controller->isEditingText()) {
            overlay->showToast(QStringLiteral("请先完成文字编辑，再执行输出。"),
                               ui::Toast::Level::Info, 3000);
            return;
        }
    }

    QPointer<ScreenshotSessionController> self(this->q);
    state = SessionState::Outputting;
    overlay->setOutputting(true);

    QImage image;
    if (controller)
        image = controller->renderComposite();
    if (!self)
        return;
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        if (state == SessionState::Outputting && overlay) {
            state = SessionState::Annotating;
            overlay->setOutputting(false);
            overlay->showToast(QStringLiteral("无法生成截图：合成结果为空，请重试。"),
                               ui::Toast::Level::Error, 4500);
            overlay->focusAnnotation();
        }
        return;
    }

    const QRectF selection = overlay ? overlay->selectionRect() : QRectF();
    SelectionSnapshot snapshot;
    if (controller)
        snapshot = controller->snapshot();
    const QSizeF logicalSize = (snapshot.logicalSize.width() > 0.0
                                && snapshot.logicalSize.height() > 0.0)
            ? snapshot.logicalSize
            : selection.size();

    QString message;
    QString error;
    bool ok = false;
    inOutputCall = true;
    switch (action) {
    case OutputAction::Copy:
        if (deps.output)
            ok = deps.output->copyImage(image, &message);
        else
            message = defaultErrorMessage(action);
        break;
    case OutputAction::Save:
        if (deps.output)
            ok = deps.output->saveImageAs(image, overlay ? static_cast<QWidget *>(overlay.data())
                                                         : nullptr,
                                          &message);
        else
            message = defaultErrorMessage(action);
        break;
    case OutputAction::QuickSave:
        if (deps.output)
            ok = deps.output->quickSave(image, &message);
        else
            message = defaultErrorMessage(action);
        break;
    case OutputAction::Pin:
        if (!deps.pins) {
            error = QStringLiteral("贴图服务不可用。");
            ok = false;
        } else {
            PinCreateRequest request;
            request.image = StoredImage{image, logicalSize};
            request.topLeftLogical = frame.logicalGeometry.topLeft() + selection.topLeft();
            request.source = PinSource::Screenshot;
            ok = deps.pins->createPin(request, &error);
        }
        break;
    default:
        break;
    }
    inOutputCall = false;
    if (!self)
        return;
    flushRetired();
    if (state != SessionState::Outputting || !overlay)
        return; // The session was cancelled while a modal dialog was open; never end twice.

    if (ok) {
        QString notice = message.trimmed();
        if (notice.isEmpty())
            notice = defaultSuccessMessage(action);
        finishSession(true, notice);
        return;
    }

    // "Save As" cancelled by the user: false + empty message is not an error.
    if (action == OutputAction::Save && message.trimmed().isEmpty()) {
        state = SessionState::Annotating;
        overlay->setOutputting(false);
        overlay->focusAnnotation();
        return;
    }

    QString errorText;
    if (action == OutputAction::Pin) {
        const QString detail = error.trimmed();
        errorText = detail.isEmpty() ? defaultErrorMessage(action)
                                     : QStringLiteral("贴图失败：") + detail;
    } else {
        errorText = message.trimmed();
        if (errorText.isEmpty())
            errorText = defaultErrorMessage(action);
    }
    state = SessionState::Annotating;
    overlay->setOutputting(false);
    overlay->showToast(errorText, ui::Toast::Level::Error, 4500);
    overlay->focusAnnotation();
}

// ---------------------------------------------------------------------------
// ScreenshotSessionController
// ---------------------------------------------------------------------------

ScreenshotSessionController::ScreenshotSessionController(ScreenshotDependencies deps, QObject *parent)
    : QObject(parent)
    , d(new Private(this))
{
    d->deps = deps;
    d->connectGuiSignals();
}

ScreenshotSessionController::~ScreenshotSessionController()
{
    Private *p = d;
    if (p->overlay) {
        p->overlay->prepareForClose();
        p->overlay->hide();
        p->overlay->unsetCursor();
        if (!p->inOutputCall) {
            overlay::OverlayWindow *ov = p->overlay.data();
            p->overlay = nullptr;
            delete ov;
        } else {
            // A synchronous modal output call is on the stack. Deleting its parent dialog
            // mid-exec is unsafe; the top-level overlay is released when the process exits.
            p->overlay = nullptr;
        }
    }
    p->controller = nullptr;
    if (!p->inOutputCall) {
        const QVector<overlay::OverlayWindow *> retired = p->retiredOverlays;
        p->retiredOverlays.clear();
        for (overlay::OverlayWindow *ov : retired) {
            if (ov)
                delete ov;
        }
    }
    p->retiredOverlays.clear();
    if (p->hotkeysSuspended) {
        p->hotkeysSuspended = false;
        if (p->deps.hotkeys)
            p->deps.hotkeys->setSuspended(false);
    }
    delete p;
    d = nullptr;
}

bool ScreenshotSessionController::isActive() const
{
    return d->state != SessionState::Idle;
}

void ScreenshotSessionController::setMagnifierEnabled(bool enabled)
{
    d->magnifierEnabled = enabled;
    if (d->overlay)
        d->overlay->setMagnifierEnabled(enabled);
}

void ScreenshotSessionController::setStyleDefaults(const StyleDefaults &style)
{
    d->styleDefaults = style;
    if (d->controller)
        d->controller->setStyleDefaults(style);
}

void ScreenshotSessionController::start(TriggerOrigin origin)
{
    Q_UNUSED(origin);
    Private *p = d;
    if (p->state != SessionState::Idle) {
        emit noticeRequested(QStringLiteral("截图正在进行中，请先完成或取消当前截图。"));
        return;
    }

    p->connectGuiSignals();
    p->state = SessionState::Starting;
    emit sessionStarted();

    if (p->deps.hotkeys) {
        p->deps.hotkeys->setSuspended(true);
        p->hotkeysSuspended = true;
    }

    auto fail = [p](const QString &message) { p->finishSession(false, message); };

    if (!p->deps.screens) {
        fail(QStringLiteral("截图失败：屏幕服务不可用。"));
        return;
    }
    if (!p->deps.output) {
        fail(QStringLiteral("截图失败：输出服务不可用。"));
        return;
    }

    bool ok = false;
    const QPointF pointer = QCursor::pos();
    const MonitorInfo monitor = p->deps.screens->monitorForPoint(pointer, &ok);
    if (!ok) {
        fail(QStringLiteral("截图失败：未能确定鼠标所在的显示器。"));
        return;
    }

    FrozenFrame frame;
    QString error;
    bool captured = false;
    if (p->deps.screens->captureMonitor(monitor, &frame, &error))
        captured = true;
    if (!captured || frame.pixels.isNull() || frame.pixels.width() <= 0
        || frame.pixels.height() <= 0) {
        const QString detail = error.trimmed();
        fail(detail.isEmpty() ? QStringLiteral("截图失败：无法捕获屏幕图像。")
                              : QStringLiteral("截图失败：") + detail);
        return;
    }

    if (frame.logicalGeometry.isEmpty())
        frame.logicalGeometry = monitor.logicalGeometry;
    if (frame.logicalGeometry.width() <= 0.0 || frame.logicalGeometry.height() <= 0.0) {
        fail(QStringLiteral("截图失败：显示器信息无效。"));
        return;
    }
    if (frame.scaleX <= 0.0) {
        frame.scaleX = monitor.scaleX > 0.0
                ? monitor.scaleX
                : frame.pixels.width() / frame.logicalGeometry.width();
    }
    if (frame.scaleY <= 0.0) {
        frame.scaleY = monitor.scaleY > 0.0
                ? monitor.scaleY
                : frame.pixels.height() / frame.logicalGeometry.height();
    }
    if (frame.scaleX <= 0.0 || frame.scaleY <= 0.0) {
        fail(QStringLiteral("截图失败：显示器缩放信息无效。"));
        return;
    }
    if (frame.monitorId.isEmpty())
        frame.monitorId = monitor.id;

    auto *ov = new overlay::OverlayWindow(frame, p->deps.windows);
    ov->setMagnifierEnabled(p->magnifierEnabled);
    ov->beginSelecting();

    auto *ctrl = new AnnotationController(ov);
    ctrl->setStyleDefaults(p->styleDefaults);
    ov->setAnnotationController(ctrl);

    p->frame = frame;
    p->overlay = ov;
    p->controller = ctrl;
    p->connectOverlaySignals(ov);
    p->state = SessionState::Selecting;

    ov->show();
    ov->raise();
    ov->activateWindow();
    ov->setFocus(Qt::ActiveWindowFocusReason);
}

void ScreenshotSessionController::cancel()
{
    if (d->state == SessionState::Idle)
        return;
    d->finishSession(false, QString());
}

} // namespace qtshot
