#include "fakes.h"

#include "contracts/Overlay.h"
#include "overlay/OverlayWindow.h"
#include "overlay/SelectionGeometry.h"
#include "ui/common/Toast.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

using namespace qtshot;
using namespace qtshot::overlay;
using namespace qtshot::btest;

namespace {

overlay::OverlayWindow *visibleOverlay()
{
    const QWidgetList widgets = QApplication::topLevelWidgets();
    for (QWidget *w : widgets) {
        auto *ov = qobject_cast<overlay::OverlayWindow *>(w);
        if (ov && ov->isVisible())
            return ov;
    }
    return nullptr;
}

int visibleOverlayCount()
{
    int count = 0;
    const QWidgetList widgets = QApplication::topLevelWidgets();
    for (QWidget *w : widgets) {
        auto *ov = qobject_cast<overlay::OverlayWindow *>(w);
        if (ov && ov->isVisible())
            ++count;
    }
    return count;
}

void flushDeferredDeletes()
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
}

void sendMouse(QWidget *widget, QEvent::Type type, const QPointF &localPos,
               Qt::MouseButton button, Qt::MouseButtons buttons,
               Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QPointF globalPos = localPos;
    if (auto *ov = qobject_cast<overlay::OverlayWindow *>(widget))
        globalPos = ov->localToGlobal(localPos);
    else if (widget)
        globalPos = widget->mapToGlobal(localPos);
    QMouseEvent event(type, localPos, globalPos, button, buttons, modifiers);
    QApplication::sendEvent(widget, &event);
}

void clickAt(QWidget *widget, const QPointF &pos, Qt::MouseButton button = Qt::LeftButton)
{
    sendMouse(widget, QEvent::MouseButtonPress, pos, button, button);
    sendMouse(widget, QEvent::MouseButtonRelease, pos, button, Qt::NoButton);
}

void dragSelect(QWidget *widget, const QPointF &from, const QPointF &to)
{
    sendMouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

void sendKey(QWidget *widget, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QKeyEvent event(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &event);
}

} // namespace

class TestOverlay : public QObject {
    Q_OBJECT

private slots:
    void geometryNormalizeClampMove();
    void geometryResizeMinAndAspect();
    void geometryHandlesAndHitTest();
    void geometryPhysicalCrop();
    void geometryToolbarPlacement();
    void geometryMagnifierAvoidance();
    void geometryLabelPlacement();

    void startCaptureFailureRestoresHotkeys();
    void startMissingDependenciesFailCleanly();
    void startMissingOutputFailsBeforeCapture();
    void startMonitorLookupFailure();
    void duplicateStartAndIdempotentCancel();
    void selectingDragKeyboardAndEscape();
    void windowCandidateClickAndEmptyClick();
    void invalidDragShowsNonBlockingToast();
    void outputFailureKeepsSessionAndRetryable();
    void noOutputShortcutsBeforeSelection();
};

// ---------------------------------------------------------------------------
// Pure geometry
// ---------------------------------------------------------------------------

void TestOverlay::geometryNormalizeClampMove()
{
    const QRectF screen(0, 0, 640, 480);
    QCOMPARE(normalizedSelection(QPointF(300, 200), QPointF(-10, 20), screen),
             QRectF(0, 20, 300, 180));
    QCOMPARE(normalizedSelection(QPointF(700, -5), QPointF(650, -20), screen),
             QRectF(640, 0, 0, 0));
    QCOMPARE(clampSelection(QRectF(600, 400, 100, 100), screen), QRectF(600, 400, 40, 80));
    QVERIFY(clampSelection(QRectF(700, 600, 20, 20), screen).isEmpty());

    QCOMPARE(moveSelection(QRectF(10, 10, 100, 100), QPointF(-50, -50), screen),
             QRectF(0, 0, 100, 100));
    QCOMPARE(moveSelection(QRectF(10, 10, 100, 100), QPointF(1000, 1000), screen),
             QRectF(540, 380, 100, 100));
}

void TestOverlay::geometryResizeMinAndAspect()
{
    const QRectF screen(0, 0, 640, 480);
    const QRectF start(100, 100, 100, 100);

    QCOMPARE(resizeSelection(start, Handle::BottomRight, QPointF(50, 30), screen, false),
             QRectF(100, 100, 150, 130));
    QCOMPARE(resizeSelection(start, Handle::BottomRight, QPointF(-200, -200), screen, false),
             QRectF(100, 100, 4, 4));
    QCOMPARE(resizeSelection(start, Handle::TopLeft, QPointF(200, 200), screen, false),
             QRectF(196, 196, 4, 4));
    QCOMPARE(resizeSelection(start, Handle::Left, QPointF(-50, 0), screen, false),
             QRectF(50, 100, 150, 100));
    QCOMPARE(resizeSelection(start, Handle::Right, QPointF(1000, 0), screen, false),
             QRectF(100, 100, 540, 100));
    QCOMPARE(resizeSelection(start, Handle::Top, QPointF(0, -1000), screen, false),
             QRectF(100, 0, 100, 200));
    QCOMPARE(resizeSelection(start, Handle::Bottom, QPointF(0, -500), screen, false),
             QRectF(100, 100, 100, 4));
    QCOMPARE(resizeSelection(start, Handle::Left, QPointF(-1000, 0), screen, false),
             QRectF(0, 100, 200, 100));
    QCOMPARE(resizeSelection(start, Handle::Top, QPointF(0, 1000), screen, false),
             QRectF(100, 196, 100, 4));

    // Shift locks aspect ratio for corner handles (2:1 selection).
    const QRectF wide(100, 100, 100, 50);
    const QRectF locked = resizeSelection(wide, Handle::BottomRight, QPointF(30, 40), screen, true);
    QCOMPARE(locked.topLeft(), QPointF(100, 100));
    QVERIFY(qAbs(locked.width() / locked.height() - 2.0) < 1e-6);
    QCOMPARE(locked.width(), 130.0);
    QCOMPARE(locked.height(), 65.0);

    const QRectF lockedTopLeft = resizeSelection(wide, Handle::TopLeft, QPointF(-20, 10), screen, true);
    QCOMPARE(lockedTopLeft.bottomRight(), QPointF(200, 150));
    QVERIFY(qAbs(lockedTopLeft.width() / lockedTopLeft.height() - 2.0) < 1e-6);

    // Aspect-locked resize never leaves the screen.
    const QRectF nearEdge(100, 100, 100, 50);
    const QRectF clamped = resizeSelection(nearEdge, Handle::TopLeft, QPointF(-500, -500), screen, true);
    QVERIFY(clamped.left() >= screen.left() - 1e-9);
    QVERIFY(clamped.top() >= screen.top() - 1e-9);
    QVERIFY(clamped.right() <= screen.right() + 1e-9);
    QVERIFY(clamped.bottom() <= screen.bottom() + 1e-9);
    QVERIFY(qAbs(clamped.width() / clamped.height() - 2.0) < 1e-6);

    // Edge handles ignore the aspect lock.
    QCOMPARE(resizeSelection(wide, Handle::Right, QPointF(30, 0), screen, true),
             QRectF(100, 100, 130, 50));
}

void TestOverlay::geometryHandlesAndHitTest()
{
    const QRectF screen(0, 0, 1024, 768);
    const QRectF sel(100, 100, 200, 150);
    const QVector<QRectF> handles = handleRects(sel, screen);
    QCOMPARE(handles.size(), kHandleCount);
    QCOMPARE(handles.at(0).center(), QPointF(100, 100));
    QCOMPARE(handles.at(1).center(), QPointF(200, 100));
    QCOMPARE(handles.at(2).center(), QPointF(300, 100));
    QCOMPARE(handles.at(3).center(), QPointF(300, 175));
    QCOMPARE(handles.at(4).center(), QPointF(300, 250));
    QCOMPARE(handles.at(5).center(), QPointF(200, 250));
    QCOMPARE(handles.at(6).center(), QPointF(100, 250));
    QCOMPARE(handles.at(7).center(), QPointF(100, 175));
    for (const QRectF &h : handles) {
        QCOMPARE(h.size(), QSizeF(kSelectionHandleSize, kSelectionHandleSize));
        QVERIFY(screen.contains(h));
    }

    // Handles stay fully inside the screen when the selection touches an edge.
    const QVector<QRectF> edgeHandles = handleRects(QRectF(0, 0, 1024, 768), screen);
    for (const QRectF &h : edgeHandles)
        QVERIFY2(screen.contains(h), "handle must stay inside the screen");
    QCOMPARE(edgeHandles.at(0).topLeft(), QPointF(0, 0));
    QCOMPARE(edgeHandles.at(4).bottomRight(), QPointF(1024, 768));

    QCOMPARE(hitTestSelection(sel, QPointF(100, 100), screen), Handle::TopLeft);
    QCOMPARE(hitTestSelection(sel, QPointF(200, 100), screen), Handle::Top);
    QCOMPARE(hitTestSelection(sel, QPointF(300, 100), screen), Handle::TopRight);
    QCOMPARE(hitTestSelection(sel, QPointF(300, 175), screen), Handle::Right);
    QCOMPARE(hitTestSelection(sel, QPointF(300, 250), screen), Handle::BottomRight);
    QCOMPARE(hitTestSelection(sel, QPointF(200, 250), screen), Handle::Bottom);
    QCOMPARE(hitTestSelection(sel, QPointF(100, 250), screen), Handle::BottomLeft);
    QCOMPARE(hitTestSelection(sel, QPointF(100, 175), screen), Handle::Left);
    QCOMPARE(hitTestSelection(sel, QPointF(200, 175), screen), Handle::Inside);
    QCOMPARE(hitTestSelection(sel, QPointF(105, 110), screen), Handle::Inside);
    QCOMPARE(hitTestSelection(sel, QPointF(50, 50), screen), Handle::None);
    // Dragging anywhere along an edge works, not only on midpoint handles.
    QCOMPARE(hitTestSelection(sel, QPointF(150, 101), screen), Handle::Top);
    QCOMPARE(hitTestSelection(sel, QPointF(297, 150), screen), Handle::Right);
    QCOMPARE(hitTestSelection(sel, QPointF(150, 249), screen), Handle::Bottom);
    QCOMPARE(hitTestSelection(sel, QPointF(102, 180), screen), Handle::Left);
}

void TestOverlay::geometryPhysicalCrop()
{
    // 200% display: 640x480 logical -> 1280x960 physical.
    const QSize physical(1280, 960);
    QCOMPARE(physicalCropRect(QRectF(10.3, 20.2, 100.4, 50.1), physical, 2.0, 2.0),
             QRect(21, 40, 200, 101));
    QCOMPARE(physicalCropRect(QRectF(0, 0, 640, 480), physical, 2.0, 2.0),
             QRect(0, 0, 1280, 960));
    // Clamped at the right/bottom edge and never zero-sized or out of bounds.
    QCOMPARE(physicalCropRect(QRectF(639.9, 479.9, 0.1, 0.1), physical, 2.0, 2.0),
             QRect(1279, 959, 1, 1));
    QCOMPARE(physicalCropRect(QRectF(0.01, 0.01, 0.01, 0.01), physical, 2.0, 2.0),
             QRect(0, 0, 1, 1));
    QVERIFY(physicalCropRect(QRectF(0, 0, 10, 10), QSize(), 2.0, 2.0).isEmpty());

    // 125% scaling.
    QCOMPARE(physicalCropRect(QRectF(100, 100, 200, 100), QSize(800, 600), 1.25, 1.25),
             QRect(125, 125, 250, 125));
}

void TestOverlay::geometryToolbarPlacement()
{
    const QRectF screen(0, 0, 1024, 768);
    const QSize toolbar(400, 44);
    const QRect inner = screen.adjusted(8, 8, -8, -8).toRect();

    const QRect below = toolbarRect(QRectF(100, 100, 200, 150), toolbar, screen);
    QVERIFY2(below.top() >= 258, "toolbar preferred below the selection");
    QVERIFY2(inner.contains(below), "toolbar fully on screen");
    QVERIFY(!below.intersects(QRect(100, 100, 200, 150)));

    const QRect above = toolbarRect(QRectF(100, 650, 200, 100), toolbar, screen);
    QVERIFY2(above.bottom() <= 650 - 8 + 1, "toolbar placed above when below does not fit");
    QVERIFY(inner.contains(above));
    QVERIFY(!above.intersects(QRect(100, 650, 200, 100)));

    const QRect full = toolbarRect(QRectF(0, 0, 1024, 768), toolbar, screen);
    QVERIFY2(inner.contains(full), "full-screen selection must still keep toolbar on screen");
    QCOMPARE(full.size(), toolbar);

    const QRect tall = toolbarRect(QRectF(100, 100, 600, 600), toolbar, screen);
    QVERIFY(inner.contains(tall));

    const QRect dragged = clampedToolbarPosition(QPointF(-100, -100), toolbar, screen);
    QCOMPARE(dragged, QRect(8, 8, 400, 44));
    const QRect dragged2 = clampedToolbarPosition(QPointF(2000, 2000), toolbar, screen);
    QCOMPARE(dragged2, QRect(616, 716, 400, 44));
}

void TestOverlay::geometryMagnifierAvoidance()
{
    const QRectF screen(0, 0, 1024, 768);
    const QSizeF mag(132, 130);

    auto check = [&](const QPointF &pointer, const QVector<QRectF> &avoid, QRectF *out) {
        const QRectF r = placeMagnifier(pointer, mag, screen, avoid);
        QVERIFY(!r.isEmpty());
        QCOMPARE(r.size(), mag);
        QVERIFY2(r.left() >= 6 - 1e-6 && r.top() >= 6 - 1e-6
                         && r.right() <= 1024 - 6 + 1e-6 && r.bottom() <= 768 - 6 + 1e-6,
                 "magnifier must stay on screen with margin");
        QVERIFY2(!r.adjusted(1, 1, -1, -1).contains(pointer), "magnifier must avoid the pointer");
        for (const QRectF &a : avoid) {
            const QRectF overlap = r.intersected(a);
            QVERIFY2(overlap.isEmpty() || overlap.width() * overlap.height() < 1.0,
                     "magnifier should avoid the requested rect");
        }
        *out = r;
    };

    QRectF center;
    check(QPointF(500, 400), {}, &center);
    QCOMPARE(center, QRectF(520, 420, 132, 130));
    check(QPointF(1000, 700), {}, &center);
    check(QPointF(20, 20), {}, &center);
    check(QPointF(500, 400), {QRectF(520, 420, 132, 130)}, &center);
    // 1024x768 with handles/toolbar around the pointer still resolves to a fully visible panel.
    check(QPointF(512, 384), {QRectF(600, 384, 300, 44), QRectF(500, 500, 20, 20)}, &center);
}

void TestOverlay::geometryLabelPlacement()
{
    const QRectF screen(0, 0, 1024, 768);
    const QSize label(80, 24);
    QCOMPARE(labelRectNearSelection(QRectF(100, 100, 200, 150), label, screen),
             QRect(100, 72, 80, 24));
    const QRect inside = labelRectNearSelection(QRectF(100, 10, 200, 150), label, screen);
    QVERIFY(screen.toRect().contains(inside));
    QVERIFY(inside.top() >= 6);
    // Near the right edge the label is pulled back inside the screen.
    const QRect rightEdge = labelRectNearSelection(QRectF(1000, 100, 24, 150), label, screen);
    QVERIFY(rightEdge.right() <= 1024 - 6);
}

// ---------------------------------------------------------------------------
// State machine / dependency tests
// ---------------------------------------------------------------------------

void TestOverlay::startCaptureFailureRestoresHotkeys()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    screens.captureResult = false;
    FakeWindows windows;
    FakePins pins;
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});

    QSignalSpy started(&controller, &ScreenshotSessionController::sessionStarted);
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start(TriggerOrigin::Hotkey);

    QCOMPARE(started.count(), 1);
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true, false}));
    QCOMPARE(notices.count(), 1);
    QVERIFY(notices.at(0).at(0).toString().contains(QStringLiteral("捕获失败")));
    QCOMPARE(screens.captureCalls, 1);
    QVERIFY(visibleOverlay() == nullptr);
    QCOMPARE(visibleOverlayCount(), 0);
    QCOMPARE(pins.createCalls, 0);
}

void TestOverlay::startMissingDependenciesFailCleanly()
{
    // No screen service at all: fail cleanly, still restore hotkeys and end once.
    {
        FakeHotkeys hotkeys;
        FakeWindows windows;
        FakePins pins;
        OutputController output(nullptr);
        ScreenshotSessionController controller(
                ScreenshotDependencies{nullptr, &windows, &hotkeys, &output, &pins});
        QSignalSpy started(&controller, &ScreenshotSessionController::sessionStarted);
        QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
        QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

        controller.start();
        QCOMPARE(started.count(), 1);
        QCOMPARE(ended.count(), 1);
        QCOMPARE(ended.at(0).at(0).toBool(), false);
        QVERIFY(!controller.isActive());
        QVERIFY(!hotkeys.suspended);
        QCOMPARE(hotkeys.suspendCalls, QList<bool>({true, false}));
        QCOMPARE(notices.count(), 1);
        QVERIFY(!notices.at(0).at(0).toString().isEmpty());
    }
    // Every optional dependency null must not crash.
    {
        ScreenshotSessionController controller(ScreenshotDependencies{});
        QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
        QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);
        controller.start();
        QCOMPARE(ended.count(), 1);
        QCOMPARE(ended.at(0).at(0).toBool(), false);
        QVERIFY(!controller.isActive());
        QCOMPARE(notices.count(), 1);
        controller.cancel();
        QCOMPARE(ended.count(), 1);
    }
}

void TestOverlay::startMissingOutputFailsBeforeCapture()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, nullptr, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start();
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QCOMPARE(screens.captureCalls, 0);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    QCOMPARE(notices.count(), 1);
}

void TestOverlay::startMonitorLookupFailure()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    screens.pointOk = false;
    FakeWindows windows;
    FakePins pins;
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start();
    QCOMPARE(screens.monitorForPointCalls, 1);
    QCOMPARE(screens.captureCalls, 0);
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    QCOMPARE(notices.count(), 1);
}

void TestOverlay::duplicateStartAndIdempotentCancel()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy started(&controller, &ScreenshotSessionController::sessionStarted);
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start(TriggerOrigin::Tray);
    QCOMPARE(started.count(), 1);
    QCOMPARE(ended.count(), 0);
    QVERIFY(controller.isActive());
    QVERIFY(hotkeys.suspended);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true}));
    QCOMPARE(screens.captureCalls, 1);

    overlay::OverlayWindow *ov = visibleOverlay();
    QVERIFY(ov != nullptr);
    QCOMPARE(visibleOverlayCount(), 1);
    QVERIFY(ov->parentWidget() == nullptr);
    QVERIFY(ov->isWindow());
    QVERIFY(ov->windowFlags().testFlag(Qt::FramelessWindowHint));
    QVERIFY(ov->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QCOMPARE(ov->geometry(), QRect(0, 0, 640, 480));
    QVERIFY(ov->isAnnotating() == false);
    QVERIFY(ov->selectionRect().isEmpty());
    QCOMPARE(windows.lastMonitorId, QStringLiteral("MON-B-TEST"));
    QVERIFY(ov->toast() != nullptr);
    QCOMPARE(ov->toast()->focusPolicy(), Qt::NoFocus);
    QVERIFY(ov->toast()->testAttribute(Qt::WA_TransparentForMouseEvents));
    QVERIFY(ov->focusPolicy() == Qt::StrongFocus);

    // A second start while active only shows a notice and is ignored.
    controller.start(TriggerOrigin::Hotkey);
    QCOMPARE(notices.count(), 1);
    QVERIFY(notices.at(0).at(0).toString().contains(QStringLiteral("正在进行")));
    QCOMPARE(started.count(), 1);
    QCOMPARE(ended.count(), 0);
    QCOMPARE(screens.captureCalls, 1);
    QCOMPARE(visibleOverlayCount(), 1);
    QVERIFY(controller.isActive());
    QVERIFY(hotkeys.suspended);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true}));

    QPointer<overlay::OverlayWindow> guard(ov);
    controller.cancel();
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true, false}));
    QCOMPARE(notices.count(), 1); // cancel itself does not emit a notice
    if (guard)
        QVERIFY(!guard->isVisible());
    QCOMPARE(visibleOverlayCount(), 0);

    // Idempotent cancel.
    controller.cancel();
    QCOMPARE(ended.count(), 1);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true, false}));

    flushDeferredDeletes();
    QVERIFY(guard.isNull());

    // A new session can start after cancel.
    controller.start();
    QCOMPARE(started.count(), 2);
    QCOMPARE(screens.captureCalls, 2);
    QVERIFY(controller.isActive());
    QVERIFY(hotkeys.suspended);
    controller.cancel();
    QCOMPARE(ended.count(), 2);
    QCOMPARE(ended.at(1).at(0).toBool(), false);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    flushDeferredDeletes();
    QCOMPARE(visibleOverlayCount(), 0);
}

void TestOverlay::selectingDragKeyboardAndEscape()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);

    controller.start();
    QPointer<overlay::OverlayWindow> ov = visibleOverlay();
    QVERIFY(ov != nullptr);

    // Less than 4x4 logical pixels is not a valid selection.
    dragSelect(ov, QPointF(100, 100), QPointF(102, 102));
    QVERIFY(!ov->isAnnotating());
    QVERIFY(ov->selectionRect().isEmpty());
    QVERIFY(controller.isActive());
    QCOMPARE(ended.count(), 0);

    // Dragging in any direction produces a normalized, clamped selection.
    dragSelect(ov, QPointF(120, 90), QPointF(40, 50));
    QVERIFY(ov->isAnnotating());
    QCOMPARE(ov->selectionRect(), QRectF(40, 50, 80, 40));
    QVERIFY(controller.isActive());
    QCOMPARE(ended.count(), 0);
    QVERIFY(ov->annotation() != nullptr);
    QCOMPARE(ov->annotation()->snapshot().logicalRect, QRectF(40, 50, 80, 40));
    QCOMPARE(ov->annotation()->snapshot().basePixels.size(), QSize(80, 40));
    QCOMPARE(ov->annotation()->snapshot().logicalSize, QSizeF(80, 40));
    QCOMPARE(ov->annotation()->snapshot().scaleX, 1.0);
    QCOMPARE(ov->annotation()->snapshot().scaleY, 1.0);

    // Ctrl+A with no objects: full-screen selection.
    sendKey(ov, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(ov->selectionRect(), QRectF(0, 0, 640, 480));
    QCOMPARE(ov->annotation()->snapshot().logicalRect, QRectF(0, 0, 640, 480));
    QCOMPARE(ov->annotation()->snapshot().basePixels.size(), QSize(640, 480));
    QVERIFY(ov->isAnnotating());
    QVERIFY(controller.isActive());

    // Esc while C does not consume it cancels the session and restores hotkeys.
    sendKey(ov, Qt::Key_Escape);
    QVERIFY(!controller.isActive());
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QVERIFY(!hotkeys.suspended);
    QCOMPARE(hotkeys.suspendCalls, QList<bool>({true, false}));
    flushDeferredDeletes();
    QCOMPARE(visibleOverlayCount(), 0);
}

void TestOverlay::windowCandidateClickAndEmptyClick()
{
    // With a candidate under the pointer, a click accepts the highlighted window.
    {
        FakeHotkeys hotkeys;
        FakeScreens screens;
        FakeWindows windows;
        WindowCandidate c;
        c.hwnd = 4242;
        c.title = QStringLiteral("模拟窗口");
        c.logicalGeometry = QRectF(100, 80, 200, 150);
        windows.candidates = {c};
        FakePins pins;
        OutputController output(nullptr);
        ScreenshotSessionController controller(
                ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
        QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);

        controller.start();
        QPointer<overlay::OverlayWindow> ov = visibleOverlay();
        QVERIFY(ov != nullptr);
        QVERIFY(windows.calls > 0);
        clickAt(ov, QPointF(150, 120));
        QVERIFY(ov->isAnnotating());
        QCOMPARE(ov->selectionRect(), QRectF(100, 80, 200, 150));
        QCOMPARE(ov->annotation()->snapshot().logicalRect, QRectF(100, 80, 200, 150));
        QCOMPARE(ov->annotation()->snapshot().basePixels.size(), QSize(200, 150));
        QVERIFY(controller.isActive());

        sendKey(ov, Qt::Key_Escape);
        QVERIFY(!controller.isActive());
        QCOMPARE(ended.count(), 1);
        QCOMPARE(ended.at(0).at(0).toBool(), false);
        flushDeferredDeletes();
    }

    // No candidate: a click does not fabricate a selection; right click cancels.
    {
        FakeHotkeys hotkeys;
        FakeScreens screens;
        FakeWindows windows;
        windows.candidates.clear();
        FakePins pins;
        OutputController output(nullptr);
        ScreenshotSessionController controller(
                ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
        QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);

        controller.start();
        QPointer<overlay::OverlayWindow> ov = visibleOverlay();
        QVERIFY(ov != nullptr);
        clickAt(ov, QPointF(150, 120));
        QVERIFY(!ov->isAnnotating());
        QVERIFY(ov->selectionRect().isEmpty());
        QVERIFY(controller.isActive());
        QVERIFY(ov->toast()->isVisible());
        QVERIFY(ov->toast()->text().contains(QStringLiteral("未检测到")));
        QCOMPARE(ended.count(), 0);

        clickAt(ov, QPointF(200, 200), Qt::RightButton);
        QVERIFY(!controller.isActive());
        QCOMPARE(ended.count(), 1);
        QCOMPARE(ended.at(0).at(0).toBool(), false);
        QVERIFY(!hotkeys.suspended);
        flushDeferredDeletes();
    }
}

void TestOverlay::invalidDragShowsNonBlockingToast()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);

    controller.start();
    QPointer<overlay::OverlayWindow> ov = visibleOverlay();
    QVERIFY(ov != nullptr);
    // Moves beyond the click slop (so it is a drag, not a window click) but stays under 4x4.
    dragSelect(ov, QPointF(100, 100), QPointF(110, 102));
    QVERIFY(!ov->isAnnotating());
    QVERIFY(ov->selectionRect().isEmpty());
    QVERIFY(ov->toast()->isVisible());
    QVERIFY(ov->toast()->text().contains(QStringLiteral("4 × 4")));
    QCOMPARE(ov->toast()->focusPolicy(), Qt::NoFocus);
    QVERIFY(ov->toast()->testAttribute(Qt::WA_TransparentForMouseEvents));
    QCOMPARE(ended.count(), 0);
    QVERIFY(controller.isActive());
    controller.cancel();
    QCOMPARE(ended.count(), 1);
    flushDeferredDeletes();
}

void TestOverlay::outputFailureKeepsSessionAndRetryable()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    // OutputController with no ImageOutputService fails synchronously with a readable message.
    OutputController output(nullptr);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start();
    QPointer<overlay::OverlayWindow> ov = visibleOverlay();
    QVERIFY(ov != nullptr);
    dragSelect(ov, QPointF(100, 100), QPointF(300, 250));
    QVERIFY(ov->isAnnotating());
    QCOMPARE(ov->selectionRect(), QRectF(100, 100, 200, 150));

    // Ctrl+C: either rendering or copy fails; in both cases the session must survive with
    // an in-overlay error, annotations/selection intact, and hotkeys still suspended.
    sendKey(ov, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(controller.isActive());
    QVERIFY(ov->isAnnotating());
    QVERIFY(!ov->isOutputting());
    QCOMPARE(ended.count(), 0);
    QCOMPARE(notices.count(), 0);
    QVERIFY(ov->toast()->isVisible());
    QVERIFY(ov->toast()->isError());
    QVERIFY(!ov->toast()->text().isEmpty());
    QCOMPARE(ov->selectionRect(), QRectF(100, 100, 200, 150));
    QCOMPARE(ov->annotation()->snapshot().basePixels.size(), QSize(200, 150));
    QVERIFY(hotkeys.suspended);
    QCOMPARE(pins.createCalls, 0);

    // Retry with Enter: still allowed (not stuck in Outputting) and still fails cleanly.
    sendKey(ov, Qt::Key_Return);
    QVERIFY(controller.isActive());
    QVERIFY(!ov->isOutputting());
    QCOMPARE(ended.count(), 0);
    QVERIFY(ov->toast()->isError());

    controller.cancel();
    QCOMPARE(ended.count(), 1);
    QCOMPARE(ended.at(0).at(0).toBool(), false);
    QVERIFY(!controller.isActive());
    QVERIFY(!hotkeys.suspended);
    flushDeferredDeletes();
    QCOMPARE(visibleOverlayCount(), 0);
}

void TestOverlay::noOutputShortcutsBeforeSelection()
{
    FakeHotkeys hotkeys;
    FakeScreens screens;
    FakeWindows windows;
    FakePins pins;
    FakeClipboard clipboard;
    // The system TEMP directory can be inaccessible in sandboxed/CI runs; the build's bin
    // directory is always writable and keeps the test self-contained.
    QTemporaryDir dir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("qtshot_b_XXXXXX")));
    QVERIFY2(dir.isValid(), qPrintable(dir.errorString()));
    ImageOutputService service(&clipboard, dir.path());
    OutputController output(&service);
    ScreenshotSessionController controller(
            ScreenshotDependencies{&screens, &windows, &hotkeys, &output, &pins});
    QSignalSpy ended(&controller, &ScreenshotSessionController::sessionEnded);
    QSignalSpy notices(&controller, &ScreenshotSessionController::noticeRequested);

    controller.start();
    QPointer<overlay::OverlayWindow> ov = visibleOverlay();
    QVERIFY(ov != nullptr);
    sendKey(ov, Qt::Key_Return);
    sendKey(ov, Qt::Key_C, Qt::ControlModifier);
    sendKey(ov, Qt::Key_S, Qt::ControlModifier);
    sendKey(ov, Qt::Key_T, Qt::ControlModifier);
    QVERIFY(!ov->isAnnotating());
    QVERIFY(controller.isActive());
    QCOMPARE(ended.count(), 0);
    QCOMPARE(clipboard.writes, 0);
    QCOMPARE(pins.createCalls, 0);
    QCOMPARE(notices.count(), 0);

    // Selecting-phase Ctrl+A enters Annotating with the full target monitor.
    sendKey(ov, Qt::Key_A, Qt::ControlModifier);
    QVERIFY(ov->isAnnotating());
    QCOMPARE(ov->selectionRect(), QRectF(0, 0, 640, 480));
    controller.cancel();
    QCOMPARE(ended.count(), 1);
    flushDeferredDeletes();
}

QTEST_MAIN(TestOverlay)
#include "tst_b_overlay.moc"
