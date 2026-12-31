#include "overlay/OverlayWindow.h"

#include "ui/common/Toast.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCursor>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTimer>
#include <QVariant>

#include <cmath>

namespace qtshot::overlay {

namespace {

const QColor kAccent(64, 158, 255);
const QColor kDimColor(0, 0, 0, 116);
const QColor kTextPrimary(246, 248, 251);

constexpr qreal kMagWidth = 132.0;
constexpr qreal kMagHeight = 130.0;
constexpr qreal kMagImageW = 124.0;
constexpr qreal kMagImageH = 90.0;
constexpr qreal kMagZoom = 8.0;
constexpr qreal kToolbarDragThreshold = 5.0;

int roundedInt(qreal value)
{
    return static_cast<int>(std::llround(value));
}

QFont labelFont(const QFont &base)
{
    QFont f = base;
    f.setPixelSize(12);
    f.setBold(true);
    return f;
}

QFont smallFont(const QFont &base, bool bold = false)
{
    QFont f = base;
    f.setPixelSize(11);
    f.setBold(bold);
    return f;
}

bool sameCandidates(const QVector<WindowCandidate> &a, const QVector<WindowCandidate> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        if (a.at(i).hwnd != b.at(i).hwnd || a.at(i).logicalGeometry != b.at(i).logicalGeometry)
            return false;
    }
    return true;
}

} // namespace

OverlayWindow::OverlayWindow(const FrozenFrame &frame, IWindowEnumerator *windows, QWidget *parent)
    : QWidget(parent)
    , m_frame(frame)
    , m_windows(windows)
{
    setObjectName(QStringLiteral("qtshotOverlay"));
    setWindowTitle(QStringLiteral("QtShot 截图"));
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::CrossCursor);

    const QRect geo(roundedInt(m_frame.logicalGeometry.x()),
                    roundedInt(m_frame.logicalGeometry.y()),
                    qMax(1, roundedInt(m_frame.logicalGeometry.width())),
                    qMax(1, roundedInt(m_frame.logicalGeometry.height())));
    setGeometry(geo);

    m_pointerLocal = screenRect().center();
    m_lastGlobalPointer = localToGlobal(m_pointerLocal);

    m_toast = new ui::Toast(this);

    if (QCoreApplication::instance()) {
        QCoreApplication::instance()->installEventFilter(this);
        m_filterInstalled = true;
    }
}

OverlayWindow::~OverlayWindow()
{
    if (m_filterInstalled && QCoreApplication::instance()) {
        QCoreApplication::instance()->removeEventFilter(this);
        m_filterInstalled = false;
    }
    restoreOverrideCursor();
    if (m_toast)
        m_toast->hideToast();
}

QRectF OverlayWindow::screenRect() const
{
    return QRectF(0.0, 0.0, qMax(1.0, m_frame.logicalGeometry.width()),
                  qMax(1.0, m_frame.logicalGeometry.height()));
}

QRectF OverlayWindow::liveSelectionRect() const
{
    if (m_mode == Mode::Selecting)
        return m_selectingDragging ? m_preview : QRectF();
    return m_adjusting ? m_liveSelection : m_selection;
}

QPointF OverlayWindow::localToGlobal(const QPointF &local) const
{
    return m_frame.logicalGeometry.topLeft() + local;
}

QPointF OverlayWindow::globalToLocal(const QPointF &global) const
{
    return global - m_frame.logicalGeometry.topLeft();
}

QWidget *OverlayWindow::canvasWidget() const
{
    return m_canvas.data();
}

QWidget *OverlayWindow::toolbarWidget() const
{
    return m_toolbar.data();
}

bool OverlayWindow::isSelectionLocked() const
{
    return m_locked || (m_annotation && m_annotation->objectCount() > 0);
}

bool OverlayWindow::isEditingText() const
{
    return m_editingText || (m_annotation && m_annotation->isEditingText());
}

bool OverlayWindow::pointerToolActive() const
{
    if (!m_annotation)
        return true;

    auto propIsPointer = [](const QVariant &v, bool *okOut) -> bool {
        *okOut = false;
        if (!v.isValid())
            return false;
        bool okInt = false;
        const int i = v.toInt(&okInt);
        if (okInt) {
            *okOut = true;
            return i == static_cast<int>(AnnotationTool::Pointer);
        }
        const QString s = v.toString().trimmed();
        if (!s.isEmpty()) {
            *okOut = true;
            if (s.compare(QStringLiteral("Pointer"), Qt::CaseInsensitive) == 0
                || s.compare(QStringLiteral("0"), Qt::CaseInsensitive) == 0)
                return true;
            return s.contains(QStringLiteral("Pointer"), Qt::CaseInsensitive);
        }
        return false;
    };

    bool ok = false;
    QVariant v = m_annotation->property("currentTool");
    if (!v.isValid())
        v = m_annotation->property("tool");
    bool isPointer = propIsPointer(v, &ok);
    if (ok)
        return isPointer;

    if (m_canvas) {
        v = m_canvas->property("currentTool");
        if (!v.isValid())
            v = m_canvas->property("tool");
        isPointer = propIsPointer(v, &ok);
        if (ok)
            return isPointer;
        // Fallback agreement with C: Pointer tool uses an arrow-like cursor, drawing
        // tools use a cross/beam cursor. B never modifies the canvas cursor.
        const Qt::CursorShape shape = m_canvas->cursor().shape();
        return shape == Qt::ArrowCursor || shape == Qt::UpArrowCursor
                || shape == Qt::PointingHandCursor || shape == Qt::SizeAllCursor;
    }
    return true;
}

bool OverlayWindow::handlesVisible() const
{
    return m_mode == Mode::Annotating && m_annotation && !m_outputting && !m_closing
            && !isSelectionLocked() && !isEditingText() && pointerToolActive()
            && m_selection.width() >= kMinSelectionLogical
            && m_selection.height() >= kMinSelectionLogical;
}

bool OverlayWindow::selectionAdjustAllowed() const
{
    return m_mode == Mode::Annotating && m_annotation && !m_outputting && !m_closing
            && !isSelectionLocked() && !isEditingText() && pointerToolActive()
            && m_selection.width() >= kMinSelectionLogical
            && m_selection.height() >= kMinSelectionLogical;
}

void OverlayWindow::setMagnifierEnabled(bool enabled)
{
    if (m_magnifierEnabled == enabled)
        return;
    m_magnifierEnabled = enabled;
    update();
}

void OverlayWindow::beginSelecting()
{
    m_mode = Mode::Selecting;
    m_selection = QRectF();
    m_liveSelection = QRectF();
    m_preview = QRectF();
    m_selectingPressActive = false;
    m_selectingDragging = false;
    m_adjusting = false;
    m_adjustHandle = Handle::None;
    restoreOverrideCursor();
    m_locked = false;
    m_editingText = false;
    m_outputting = false;
    m_closing = false;
    m_toolbarUserPositioned = false;
    m_toolbarDragPending = false;
    m_toolbarDragging = false;
    m_tabMode = false;
    clearCandidates();
    hideToast();
    setCursor(Qt::CrossCursor);

    QPointF local = globalToLocal(QCursor::pos());
    if (!screenRect().contains(local))
        local = screenRect().center();
    m_pointerLocal = local;
    m_lastGlobalPointer = localToGlobal(local);
    m_mouseInside = true;
    refreshCandidates(m_pointerLocal);
    update();
}

void OverlayWindow::setAnnotationController(AnnotationController *annotation)
{
    for (const QMetaObject::Connection &c : m_annotationConnections)
        QObject::disconnect(c);
    m_annotationConnections.clear();

    if (m_annotation && m_annotation != annotation) {
        if (m_canvas)
            m_canvas->hide();
        if (m_toolbar)
            m_toolbar->hide();
    }

    m_annotation = annotation;
    m_canvas = nullptr;
    m_toolbar = nullptr;
    if (!annotation)
        return;

    m_canvas = annotation->canvasWidget();
    m_toolbar = annotation->toolbarWidget();
    if (m_canvas) {
        m_canvas->setParent(this);
        m_canvas->hide();
    }
    if (m_toolbar) {
        m_toolbar->setParent(this);
        m_toolbar->hide();
    }
    m_toolbarSizeInitialized = false;
    m_toolbarUserPositioned = false;
    m_locked = annotation->objectCount() > 0;
    m_editingText = annotation->isEditingText();

    m_annotationConnections.append(connect(annotation, &AnnotationController::objectCountChanged,
                                           this, &OverlayWindow::onObjectCountChanged));
    m_annotationConnections.append(connect(annotation, &AnnotationController::textEditingChanged,
                                           this, &OverlayWindow::onTextEditingChanged));
    m_annotationConnections.append(connect(annotation, &AnnotationController::actionRequested,
                                           this, &OverlayWindow::onAnnotationActionRequested));
    m_annotationConnections.append(connect(annotation, &AnnotationController::notice,
                                           this, &OverlayWindow::onAnnotationNotice));
}

void OverlayWindow::enterAnnotating(const QRectF &selection, AnnotationController *annotation)
{
    if (m_closing)
        return;
    if (m_annotation != annotation)
        setAnnotationController(annotation);
    m_mode = Mode::Annotating;
    m_selection = clampSelection(selection, screenRect());
    if (m_selection.isEmpty())
        return;
    m_liveSelection = m_selection;
    m_preview = QRectF();
    m_selectingPressActive = false;
    m_selectingDragging = false;
    m_tabMode = false;
    clearCandidates();
    m_adjusting = false;
    m_adjustHandle = Handle::None;
    restoreOverrideCursor();
    m_outputting = false;
    m_locked = m_annotation && m_annotation->objectCount() > 0;
    m_editingText = m_annotation && m_annotation->isEditingText();
    m_toolbarUserPositioned = false;
    m_toolbarSizeInitialized = false;
    m_toolbarDragPending = false;
    m_toolbarDragging = false;
    hideToast();

    repositionCanvasFor(m_selection);
    placeToolbarFor(m_selection);
    raiseHostWidgets();
    updateHostVisibility();
    update();
    focusAnnotation();
    updateOverlayCursor(m_pointerLocal);
}

void OverlayWindow::applySelection(const QRectF &selection)
{
    if (m_closing || m_mode != Mode::Annotating)
        return;
    const QRectF clamped = clampSelection(selection, screenRect());
    if (clamped.width() < kMinSelectionLogical || clamped.height() < kMinSelectionLogical)
        return;
    m_selection = clamped;
    m_liveSelection = clamped;
    repositionCanvasFor(m_selection);
    placeToolbarFor(m_selection);
    raiseHostWidgets();
    update();
    updateOverlayCursor(m_pointerLocal);
}

void OverlayWindow::setOutputting(bool outputting)
{
    if (m_closing || m_outputting == outputting)
        return;
    m_outputting = outputting;
    if (outputting) {
        if (m_adjusting)
            cancelSelectionAdjust();
        m_toolbarDragPending = false;
        m_toolbarDragging = false;
        m_toolbarPressedWidget = nullptr;
        hideToast();
    }
    updateHostVisibility();
    if (!outputting) {
        updateOverlayCursor(m_pointerLocal);
        raiseHostWidgets();
    }
    update();
}

void OverlayWindow::setSelectionLocked(bool locked)
{
    if (locked && m_adjusting)
        cancelSelectionAdjust();
    m_locked = locked;
    updateHostVisibility();
    updateOverlayCursor(m_pointerLocal);
    update();
}

void OverlayWindow::focusAnnotation()
{
    if (m_closing || m_outputting)
        return;
    raiseHostWidgets();
    if (m_canvas && m_canvas->isVisible() && m_canvas->isEnabled()
        && m_canvas->focusPolicy() != Qt::NoFocus) {
        m_canvas->setFocus(Qt::OtherFocusReason);
    } else if (m_toolbar && m_toolbar->isVisible() && m_toolbar->isEnabled()
               && m_toolbar->focusPolicy() != Qt::NoFocus) {
        m_toolbar->setFocus(Qt::OtherFocusReason);
    } else {
        setFocus(Qt::OtherFocusReason);
    }
    updateOverlayCursor(m_pointerLocal);
}

void OverlayWindow::prepareForClose()
{
    if (m_closing)
        return;
    m_closing = true;
    m_adjusting = false;
    m_adjustHandle = Handle::None;
    m_selectingPressActive = false;
    m_selectingDragging = false;
    m_toolbarDragPending = false;
    m_toolbarDragging = false;
    m_toolbarPressedWidget = nullptr;
    restoreOverrideCursor();
    if (m_toast)
        m_toast->hideToast();
    for (const QMetaObject::Connection &c : m_annotationConnections)
        QObject::disconnect(c);
    m_annotationConnections.clear();
    m_annotation = nullptr;
    m_canvas = nullptr;
    m_toolbar = nullptr;
    if (m_filterInstalled && QCoreApplication::instance()) {
        QCoreApplication::instance()->removeEventFilter(this);
        m_filterInstalled = false;
    }
}

void OverlayWindow::showToast(const QString &text, ui::Toast::Level level, int timeoutMs)
{
    if (m_closing || !m_toast)
        return;
    m_toast->showMessage(text, level, timeoutMs);
    m_toast->raise();
    update();
}

void OverlayWindow::hideToast()
{
    if (m_toast)
        m_toast->hideToast();
}

void OverlayWindow::onObjectCountChanged(int count)
{
    const bool locked = count > 0;
    if (locked && m_adjusting)
        cancelSelectionAdjust();
    m_locked = locked;
    updateHostVisibility();
    updateOverlayCursor(m_pointerLocal);
    update();
}

void OverlayWindow::onTextEditingChanged(bool editing)
{
    m_editingText = editing;
    if (editing && m_adjusting)
        cancelSelectionAdjust();
    update();
    if (!editing)
        updateOverlayCursor(m_pointerLocal);
}

void OverlayWindow::onAnnotationActionRequested(qtshot::OutputAction action)
{
    if (m_closing || m_outputting)
        return;
    switch (action) {
    case OutputAction::Cancel:
        emit cancelRequested();
        return;
    case OutputAction::Undo:
        if (m_annotation)
            m_annotation->undo();
        update();
        return;
    case OutputAction::Redo:
        if (m_annotation)
            m_annotation->redo();
        update();
        return;
    case OutputAction::Copy:
    case OutputAction::Save:
    case OutputAction::QuickSave:
    case OutputAction::Pin:
        emit outputRequested(action);
        return;
    }
}

void OverlayWindow::onAnnotationNotice(const QString &message)
{
    if (m_closing || m_outputting)
        return;
    showToast(message, ui::Toast::Level::Info, kToastDefaultMs);
}

// ---------------------------------------------------------------------------
// Window candidates
// ---------------------------------------------------------------------------

QVector<OverlayWindow::Candidate> OverlayWindow::collectCandidates(const QPointF &globalPointer) const
{
    QVector<Candidate> result;
    if (!m_windows)
        return result;
    const QVector<WindowCandidate> raw = m_windows->candidatesAt(globalPointer, m_frame.monitorId);
    if (raw.isEmpty())
        return result;
    const QRectF screen = screenRect();
    const QPointF origin = m_frame.logicalGeometry.topLeft();
    result.reserve(raw.size());
    for (const WindowCandidate &c : raw) {
        if (c.logicalGeometry.width() <= 0.0 || c.logicalGeometry.height() <= 0.0)
            continue;
        const QRectF local = c.logicalGeometry.translated(-origin).intersected(screen);
        if (local.width() < 1.0 || local.height() < 1.0)
            continue;
        result.append(Candidate{c, local});
    }
    return result;
}

void OverlayWindow::refreshCandidates(const QPointF &localPointer)
{
    if (m_selectingDragging)
        return;
    bool changed = false;
    if (m_windows) {
        const QVector<WindowCandidate> raw = m_windows->candidatesAt(localToGlobal(localPointer),
                                                                      m_frame.monitorId);
        const QRectF screen = screenRect();
        const QPointF origin = m_frame.logicalGeometry.topLeft();
        QVector<Candidate> fresh;
        fresh.reserve(raw.size());
        for (const WindowCandidate &c : raw) {
            if (c.logicalGeometry.width() <= 0.0 || c.logicalGeometry.height() <= 0.0)
                continue;
            const QRectF local = c.logicalGeometry.translated(-origin).intersected(screen);
            if (local.width() < 1.0 || local.height() < 1.0)
                continue;
            fresh.append(Candidate{c, local});
        }
        changed = fresh.size() != m_candidates.size();
        if (!changed) {
            for (int i = 0; i < fresh.size(); ++i) {
                if (fresh.at(i).raw.hwnd != m_candidates.at(i).raw.hwnd
                    || fresh.at(i).localRect != m_candidates.at(i).localRect) {
                    changed = true;
                    break;
                }
            }
        }
        m_candidates = fresh;
        const int newHover = m_candidates.isEmpty() ? -1 : 0;
        if (m_hoverIndex != newHover || m_tabMode)
            changed = true;
        m_hoverIndex = newHover;
        m_tabMode = false;
    } else {
        changed = !m_candidates.isEmpty() || m_hoverIndex != -1 || m_tabMode;
        m_candidates.clear();
        m_hoverIndex = -1;
        m_tabMode = false;
    }
    if (changed)
        update();
}

void OverlayWindow::clearCandidates()
{
    m_candidates.clear();
    m_hoverIndex = -1;
    m_tabMode = false;
}

void OverlayWindow::cycleCandidates(int step)
{
    if (!m_windows)
        return;
    const QVector<Candidate> fresh = collectCandidates(localToGlobal(m_pointerLocal));
    if (fresh.isEmpty()) {
        if (!m_candidates.isEmpty() || m_hoverIndex != -1) {
            clearCandidates();
            update();
        }
        return;
    }
    const bool sameSize = fresh.size() == m_candidates.size();
    m_candidates = fresh;
    if (!sameSize || !m_tabMode || m_hoverIndex < 0 || m_hoverIndex >= m_candidates.size())
        m_hoverIndex = 0;
    const int n = m_candidates.size();
    m_hoverIndex = ((m_hoverIndex + step) % n + n) % n;
    m_tabMode = true;
    update();
}

// ---------------------------------------------------------------------------
// Pointer and cursors
// ---------------------------------------------------------------------------

void OverlayWindow::updatePointerFromGlobal(const QPointF &global, bool inside)
{
    m_lastGlobalPointer = global;
    m_pointerLocal = globalToLocal(global);
    m_mouseInside = inside;
}

Qt::CursorShape OverlayWindow::cursorForHandle(Handle handle) const
{
    switch (handle) {
    case Handle::TopLeft:
    case Handle::BottomRight:
        return Qt::SizeFDiagCursor;
    case Handle::TopRight:
    case Handle::BottomLeft:
        return Qt::SizeBDiagCursor;
    case Handle::Left:
    case Handle::Right:
        return Qt::SizeHorCursor;
    case Handle::Top:
    case Handle::Bottom:
        return Qt::SizeVerCursor;
    case Handle::Inside:
        return Qt::SizeAllCursor;
    case Handle::None:
        break;
    }
    return Qt::ArrowCursor;
}

void OverlayWindow::updateOverlayCursor(const QPointF &localPos, Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers);
    if (m_closing)
        return;
    if (m_outputting) {
        if (cursor().shape() != Qt::ArrowCursor)
            setCursor(Qt::ArrowCursor);
        return;
    }
    if (m_mode == Mode::Selecting) {
        if (cursor().shape() != Qt::CrossCursor)
            setCursor(Qt::CrossCursor);
        return;
    }
    if (selectionAdjustAllowed()) {
        const Handle hit = hitTestSelection(m_selection, localPos, screenRect());
        const Qt::CursorShape shape = cursorForHandle(hit);
        if (cursor().shape() != shape)
            setCursor(shape);
    } else if (cursor().shape() != Qt::ArrowCursor) {
        setCursor(Qt::ArrowCursor);
    }
}

void OverlayWindow::setAdjustOverrideCursor(Handle handle)
{
    if (!QCoreApplication::instance())
        return;
    const QCursor cursor(cursorForHandle(handle));
    if (m_overrideCursorActive)
        QApplication::changeOverrideCursor(cursor);
    else {
        QApplication::setOverrideCursor(cursor);
        m_overrideCursorActive = true;
    }
}

void OverlayWindow::restoreOverrideCursor()
{
    if (!m_overrideCursorActive)
        return;
    if (QCoreApplication::instance())
        QApplication::restoreOverrideCursor();
    m_overrideCursorActive = false;
}

bool OverlayWindow::pointerInsideToolbar(const QPointF &local) const
{
    return m_toolbar && m_toolbar->isVisible()
            && QRectF(m_toolbar->geometry()).contains(local);
}

// ---------------------------------------------------------------------------
// Annotation host widgets
// ---------------------------------------------------------------------------

QRect OverlayWindow::canvasGeometryFor(const QRectF &selection) const
{
    return QRect(roundedInt(selection.x()), roundedInt(selection.y()),
                 qMax(1, roundedInt(selection.width())),
                 qMax(1, roundedInt(selection.height())));
}

void OverlayWindow::ensureToolbarSize()
{
    if (!m_toolbar || m_toolbarSizeInitialized)
        return;
    m_toolbarSizeInitialized = true;
    QSize hint = m_toolbar->sizeHint();
    if (!hint.isValid() || hint.width() <= 0 || hint.height() <= 0)
        hint = m_toolbar->size();
    const QSize minHint = m_toolbar->minimumSizeHint();
    if (minHint.isValid() && !minHint.isEmpty())
        hint = hint.expandedTo(minHint);
    const QRectF screen = screenRect();
    const int maxW = qMax(80, roundedInt(screen.width() - 2.0 * kScreenMargin));
    const int maxH = qMax(32, roundedInt(screen.height() - 2.0 * kScreenMargin));
    hint.setWidth(qMin(qMax(hint.width(), 1), maxW));
    hint.setHeight(qMin(qMax(hint.height(), 1), maxH));
    if (m_toolbar->size() != hint)
        m_toolbar->resize(hint);
}

QSize OverlayWindow::toolbarPreferredSize()
{
    ensureToolbarSize();
    if (!m_toolbar)
        return QSize();
    QSize s = m_toolbar->size();
    if (s.isEmpty())
        s = m_toolbar->sizeHint();
    return s;
}

void OverlayWindow::placeToolbarFor(const QRectF &selection)
{
    if (!m_toolbar || selection.isEmpty())
        return;
    ensureToolbarSize();
    QSize ts = m_toolbar->size();
    if (ts.isEmpty())
        ts = QSize(420, 44);
    QRect target;
    if (m_toolbarUserPositioned)
        target = clampedToolbarPosition(m_toolbar->pos(), ts, screenRect());
    else
        target = toolbarRect(selection, ts, screenRect());
    if (m_toolbar->geometry() != target)
        m_toolbar->setGeometry(target);
    if (!m_toolbar->isVisible())
        m_toolbar->show();
    m_toolbar->raise();
}

void OverlayWindow::repositionCanvasFor(const QRectF &selection)
{
    if (!m_canvas)
        return;
    if (m_canvas->parentWidget() != this)
        m_canvas->setParent(this);
    const QRect geo = canvasGeometryFor(selection);
    if (m_canvas->geometry() != geo)
        m_canvas->setGeometry(geo);
    if (!m_canvas->isVisible())
        m_canvas->show();
    m_canvas->raise();
}

void OverlayWindow::raiseHostWidgets()
{
    if (m_canvas && m_canvas->isVisible())
        m_canvas->raise();
    if (m_toolbar && m_toolbar->isVisible())
        m_toolbar->raise();
    if (m_toast && m_toast->isVisible())
        m_toast->raise();
}

void OverlayWindow::updateHostVisibility()
{
    const bool enabled = !m_outputting && !m_closing;
    if (m_canvas && m_canvas->isEnabled() != enabled)
        m_canvas->setEnabled(enabled);
    if (m_toolbar && m_toolbar->isEnabled() != enabled)
        m_toolbar->setEnabled(enabled);
}

void OverlayWindow::refreshCursorAfterToolbarClick()
{
    QTimer::singleShot(0, this, [this] {
        if (m_closing)
            return;
        updateHostVisibility();
        updateOverlayCursor(m_pointerLocal);
        update();
    });
}

// ---------------------------------------------------------------------------
// Selection adjustment
// ---------------------------------------------------------------------------

bool OverlayWindow::maybeStartSelectionAdjust(const QPointF &localPos)
{
    if (!selectionAdjustAllowed() || m_selection.isEmpty())
        return false;
    const Handle hit = hitTestSelection(m_selection, localPos, screenRect());
    if (hit == Handle::None)
        return false;
    m_adjusting = true;
    m_adjustHandle = hit;
    m_adjustStart = m_selection;
    m_adjustPressLocal = localPos;
    m_liveSelection = m_selection;
    hideToast();
    setAdjustOverrideCursor(hit);
    update();
    return true;
}

void OverlayWindow::applyResizeOrMove(const QPointF &localPos, Qt::KeyboardModifiers modifiers)
{
    if (!m_adjusting)
        return;
    const QPointF delta = localPos - m_adjustPressLocal;
    QRectF next;
    if (m_adjustHandle == Handle::Inside)
        next = moveSelection(m_adjustStart, delta, screenRect());
    else
        next = resizeSelection(m_adjustStart, m_adjustHandle, delta, screenRect(),
                               modifiers.testFlag(Qt::ShiftModifier));
    next = clampSelection(next, screenRect());
    if (next.width() < kMinSelectionLogical || next.height() < kMinSelectionLogical)
        return;
    if (next == m_liveSelection)
        return;
    m_liveSelection = next;

    if (m_toolbar && !m_toolbarUserPositioned) {
        ensureToolbarSize();
        const QSize ts = m_toolbar->size();
        if (!ts.isEmpty()) {
            const QRect tr = toolbarRect(m_liveSelection, ts, screenRect());
            if (m_toolbar->geometry() != tr)
                m_toolbar->setGeometry(tr);
        }
    }
    update();
}

bool OverlayWindow::finishSelectionAdjust()
{
    if (!m_adjusting)
        return false;
    const QRectF finalRect = m_liveSelection;
    m_adjusting = false;
    m_adjustHandle = Handle::None;
    restoreOverrideCursor();
    m_liveSelection = m_selection;
    bool emitted = false;
    if (finalRect.width() >= kMinSelectionLogical && finalRect.height() >= kMinSelectionLogical
        && finalRect != m_selection) {
        emitted = true;
        emit selectionChangeRequested(finalRect);
    }
    if (!emitted || m_selection != finalRect) {
        m_liveSelection = m_selection;
        placeToolbarFor(m_selection);
    }
    updateOverlayCursor(m_pointerLocal);
    update();
    return true;
}

void OverlayWindow::cancelSelectionAdjust()
{
    if (!m_adjusting)
        return;
    m_adjusting = false;
    m_adjustHandle = Handle::None;
    restoreOverrideCursor();
    m_liveSelection = m_selection;
    placeToolbarFor(m_selection);
    update();
}

// ---------------------------------------------------------------------------
// Selecting mouse interaction
// ---------------------------------------------------------------------------

void OverlayWindow::handleSelectingPress(const QPointF &local)
{
    if (m_selectingPressActive)
        return;
    m_selectingPressActive = true;
    m_selectingDragging = false;
    m_selectingPress = local;
    m_preview = QRectF();
    hideToast();
    if (!m_tabMode)
        refreshCandidates(local);
    update();
}

void OverlayWindow::handleSelectingMove(const QPointF &local)
{
    if (!m_selectingPressActive)
        return;
    const qreal moved = QLineF(m_selectingPress, local).length();
    if (!m_selectingDragging) {
        if (moved <= kClickSlopLogical)
            return;
        m_selectingDragging = true;
        m_tabMode = false;
        hideToast();
    }
    m_preview = normalizedSelection(m_selectingPress, local, screenRect());
    update();
}

void OverlayWindow::handleSelectingRelease(const QPointF &local)
{
    if (!m_selectingPressActive)
        return;
    m_selectingPressActive = false;
    const qreal moved = QLineF(m_selectingPress, local).length();

    if (m_selectingDragging) {
        m_selectingDragging = false;
        const QRectF rect = normalizedSelection(m_selectingPress, local, screenRect());
        m_preview = QRectF();
        if (rect.width() >= kMinSelectionLogical && rect.height() >= kMinSelectionLogical) {
            clearCandidates();
            emit selectionCommitted(rect);
        } else {
            update();
            showToast(QStringLiteral("选区至少需要 4 × 4 像素，请重新拖拽框选。"),
                      ui::Toast::Level::Info, 2500);
        }
        return;
    }

    if (moved <= kClickSlopLogical + 1e-6) {
        if (m_hoverIndex >= 0 && m_hoverIndex < m_candidates.size()) {
            const QRectF rect = clampSelection(m_candidates.at(m_hoverIndex).localRect,
                                               screenRect());
            if (rect.width() >= kMinSelectionLogical && rect.height() >= kMinSelectionLogical) {
                clearCandidates();
                m_preview = QRectF();
                emit selectionCommitted(rect);
                return;
            }
            m_preview = QRectF();
            update();
            showToast(QStringLiteral("该窗口区域太小，请按住鼠标拖拽框选。"),
                      ui::Toast::Level::Info, 2500);
            return;
        }
        m_preview = QRectF();
        update();
        showToast(QStringLiteral("未检测到可点击的窗口，请按住鼠标拖拽框选。"),
                  ui::Toast::Level::Info, 2500);
        return;
    }

    // Moved beyond the click slop without an intermediate move event (or no drag flag yet).
    const QRectF rect = normalizedSelection(m_selectingPress, local, screenRect());
    m_preview = QRectF();
    if (rect.width() >= kMinSelectionLogical && rect.height() >= kMinSelectionLogical) {
        clearCandidates();
        emit selectionCommitted(rect);
        return;
    }
    update();
    showToast(QStringLiteral("选区至少需要 4 × 4 像素，请重新拖拽框选。"),
              ui::Toast::Level::Info, 2500);
}

// ---------------------------------------------------------------------------
// Mouse events on the overlay itself
// ---------------------------------------------------------------------------

void OverlayWindow::mousePressEvent(QMouseEvent *event)
{
    if (m_closing || m_outputting) {
        event->accept();
        return;
    }
    const QPointF local = globalToLocal(event->globalPosition());
    updatePointerFromGlobal(event->globalPosition(), true);
    if (m_mode == Mode::Selecting) {
        if (event->button() == Qt::RightButton) {
            event->accept();
            emit cancelRequested();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            handleSelectingPress(local);
            event->accept();
            return;
        }
        event->accept();
        return;
    }

    // Annotating.
    if (event->button() == Qt::LeftButton && !m_adjusting && selectionAdjustAllowed()) {
        if (maybeStartSelectionAdjust(local)) {
            event->accept();
            return;
        }
    }
    event->accept();
}

void OverlayWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (m_closing)
        return;
    const QPointF local = globalToLocal(event->globalPosition());
    updatePointerFromGlobal(event->globalPosition(), true);
    if (m_outputting) {
        event->accept();
        return;
    }
    if (m_mode == Mode::Selecting) {
        if (m_selectingPressActive) {
            handleSelectingMove(local);
        } else {
            refreshCandidates(local);
            update();
        }
        event->accept();
        return;
    }

    if (m_adjusting) {
        applyResizeOrMove(local, event->modifiers());
        event->accept();
        return;
    }
    updateOverlayCursor(local, event->modifiers());
    if (m_magnifierEnabled && m_mouseInside)
        update();
    event->accept();
}

void OverlayWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_closing)
        return;
    const QPointF local = globalToLocal(event->globalPosition());
    if (m_mode == Mode::Selecting) {
        if (event->button() == Qt::LeftButton)
            handleSelectingRelease(local);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_adjusting) {
        finishSelectionAdjust();
        event->accept();
        return;
    }
    event->accept();
}

void OverlayWindow::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_closing || m_outputting) {
        event->accept();
        return;
    }
    const QPointF local = globalToLocal(event->globalPosition());
    updatePointerFromGlobal(event->globalPosition(), true);
    if (event->button() == Qt::LeftButton) {
        if (m_mode == Mode::Selecting) {
            handleSelectingPress(local);
            event->accept();
            return;
        }
        if (selectionAdjustAllowed() && !m_adjusting) {
            maybeStartSelectionAdjust(local);
            event->accept();
            return;
        }
    }
    event->accept();
}

void OverlayWindow::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    const QRectF globalRect(mapToGlobal(QPoint(0, 0)), QSizeF(size()));
    if (!globalRect.contains(QCursor::pos())) {
        m_mouseInside = false;
        update();
    }
}

void OverlayWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_toast && m_toast->isVisible())
        m_toast->reposition();
    update();
}

void OverlayWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    raise();
    activateWindow();
    setFocus(Qt::ActiveWindowFocusReason);
    QTimer::singleShot(0, this, [this] {
        if (m_closing || !isVisible())
            return;
        raise();
        activateWindow();
        if (m_mode == Mode::Selecting) {
            setFocus(Qt::ActiveWindowFocusReason);
        } else if (m_canvas && m_canvas->hasFocus()) {
            // keep C's focus (text editing / canvas shortcuts)
        } else if (m_toolbar && m_toolbar->hasFocus()) {
            // keep toolbar focus
        } else {
            focusAnnotation();
        }
    });
}

// ---------------------------------------------------------------------------
// Application-level event filter for keys, canvas mouse routing and toolbar drag
// ---------------------------------------------------------------------------

bool OverlayWindow::handleToolbarMouse(QObject *watched, QEvent *event, const QPointF &global)
{
    if (m_outputting)
        return false;
    const QEvent::Type type = event->type();
    QMouseEvent *me = static_cast<QMouseEvent *>(event);

    if (type == QEvent::MouseButtonPress && me->button() == Qt::LeftButton) {
        m_toolbarDragPending = true;
        m_toolbarDragging = false;
        m_toolbarPressGlobal = global;
        m_toolbarPressTopLeft = m_toolbar ? m_toolbar->pos() : QPoint();
        m_toolbarPressedWidget = watched;
        return false;
    }

    if (type == QEvent::MouseMove) {
        if (!m_toolbarDragPending || !m_toolbar || !(me->buttons() & Qt::LeftButton))
            return false;
        const QPointF delta = global - m_toolbarPressGlobal;
        if (!m_toolbarDragging) {
            if (QLineF(m_toolbarPressGlobal, global).length() <= kToolbarDragThreshold)
                return false;
            m_toolbarDragging = true;
            m_toolbarUserPositioned = true;
            hideToast();
            // Release the visual "down" state of a button that started the drag so it
            // does not stay stuck or fire a click after the drag.
            for (QObject *o = m_toolbarPressedWidget.data(); o && o != m_toolbar; o = o->parent()) {
                if (QAbstractButton *button = qobject_cast<QAbstractButton *>(o)) {
                    button->setDown(false);
                    break;
                }
            }
            m_toolbar->raise();
        }
        const QPointF desired = QPointF(m_toolbarPressTopLeft) + delta;
        const QRect target = clampedToolbarPosition(desired, m_toolbar->size(), screenRect());
        if (m_toolbar->geometry() != target)
            m_toolbar->setGeometry(target);
        update();
        return true;
    }

    if (type == QEvent::MouseButtonRelease && me->button() == Qt::LeftButton) {
        const bool wasDragging = m_toolbarDragging;
        m_toolbarDragPending = false;
        m_toolbarDragging = false;
        m_toolbarPressedWidget = nullptr;
        if (wasDragging)
            return true;
        refreshCursorAfterToolbarClick();
        return false;
    }

    if (type == QEvent::MouseButtonRelease) {
        m_toolbarDragPending = false;
        m_toolbarDragging = false;
        m_toolbarPressedWidget = nullptr;
        return false;
    }

    return false;
}

bool OverlayWindow::handleCanvasMouse(QObject *watched, QEvent *event, const QPointF &global)
{
    Q_UNUSED(watched);
    if (m_outputting || m_mode != Mode::Annotating || m_closing)
        return false;
    const QEvent::Type type = event->type();
    QMouseEvent *me = static_cast<QMouseEvent *>(event);
    const QPointF local = globalToLocal(global);

    if (m_adjusting) {
        if (type == QEvent::MouseMove) {
            applyResizeOrMove(local, me->modifiers());
            return true;
        }
        if (type == QEvent::MouseButtonRelease && me->button() == Qt::LeftButton) {
            finishSelectionAdjust();
            return true;
        }
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick)
            return true;
        return false;
    }

    if (!selectionAdjustAllowed())
        return false;

    if (type == QEvent::MouseButtonPress && me->button() == Qt::LeftButton) {
        if (maybeStartSelectionAdjust(local))
            return true;
        return false;
    }
    if (type == QEvent::MouseButtonDblClick && me->button() == Qt::LeftButton) {
        if (hitTestSelection(m_selection, local, screenRect()) != Handle::None) {
            maybeStartSelectionAdjust(local);
            return true;
        }
    }
    if (type == QEvent::MouseMove && m_magnifierEnabled)
        update();
    return false;
}

bool OverlayWindow::handleShortcutOverride(QKeyEvent *event)
{
    if (m_closing)
        return false;
    const int key = event->key();
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool shift = mods.testFlag(Qt::ShiftModifier);
    const bool alt = mods.testFlag(Qt::AltModifier);
    const bool meta = mods.testFlag(Qt::MetaModifier);

    if (m_outputting) {
        event->accept();
        return true;
    }

    if (m_mode == Mode::Selecting) {
        if (key == Qt::Key_Escape || key == Qt::Key_Tab || key == Qt::Key_Backtab
            || (key == Qt::Key_A && ctrl && !shift && !alt && !meta)) {
            event->accept();
            return true;
        }
        return false;
    }

    if (!m_annotation)
        return false;
    const bool editing = isEditingText();
    if (key == Qt::Key_Escape) {
        event->accept();
        return true;
    }
    if (editing)
        return false;

    if (key == Qt::Key_A && ctrl && !alt && !meta) {
        if (m_annotation->objectCount() == 0) {
            event->accept();
            return true;
        }
        return false;
    }
    if (alt || meta)
        return false;
    if ((key == Qt::Key_Return || key == Qt::Key_Enter) && !ctrl && !shift) {
        event->accept();
        return true;
    }
    if (key == Qt::Key_C && ctrl && !shift) {
        event->accept();
        return true;
    }
    if (key == Qt::Key_S && ctrl) {
        event->accept();
        return true;
    }
    if (key == Qt::Key_T && ctrl && !shift) {
        event->accept();
        return true;
    }
    if ((key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up
         || key == Qt::Key_Down) && !ctrl && m_annotation->objectCount() == 0) {
        event->accept();
        return true;
    }
    return false;
}

bool OverlayWindow::handleKeyPress(QKeyEvent *event)
{
    if (m_closing)
        return false;
    const int key = event->key();
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool shift = mods.testFlag(Qt::ShiftModifier);
    const bool alt = mods.testFlag(Qt::AltModifier);
    const bool meta = mods.testFlag(Qt::MetaModifier);

    if (m_outputting) {
        event->accept();
        return true;
    }

    if (m_mode == Mode::Selecting) {
        if (key == Qt::Key_Escape) {
            event->accept();
            emit cancelRequested();
            return true;
        }
        if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            cycleCandidates((key == Qt::Key_Backtab || shift) ? -1 : 1);
            event->accept();
            return true;
        }
        if (key == Qt::Key_A && ctrl && !shift && !alt && !meta) {
            const QRectF full = screenRect();
            if (full.width() >= kMinSelectionLogical && full.height() >= kMinSelectionLogical) {
                m_selectingPressActive = false;
                m_selectingDragging = false;
                m_preview = QRectF();
                clearCandidates();
                emit selectionCommitted(full);
            }
            event->accept();
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            // No confirmed selection yet: Enter must never output an old/empty frame.
            event->accept();
            return true;
        }
        return false;
    }

    // Annotating.
    if (key == Qt::Key_Escape) {
        event->accept();
        if (m_annotation && m_annotation->handleEscape())
            return true;
        emit cancelRequested();
        return true;
    }
    if (!m_annotation)
        return false;
    if (isEditingText())
        return false;

    if (key == Qt::Key_A && ctrl && !alt && !meta) {
        if (m_annotation->objectCount() == 0) {
            if (!shift) {
                hideToast();
                emit selectionChangeRequested(screenRect());
            }
            event->accept();
            return true;
        }
        return false;
    }

    if (!alt && !meta) {
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && !ctrl && !shift) {
            event->accept();
            emit outputRequested(OutputAction::Copy);
            return true;
        }
        if (key == Qt::Key_C && ctrl && !shift) {
            event->accept();
            emit outputRequested(OutputAction::Copy);
            return true;
        }
        if (key == Qt::Key_S && ctrl && shift) {
            event->accept();
            emit outputRequested(OutputAction::QuickSave);
            return true;
        }
        if (key == Qt::Key_S && ctrl && !shift) {
            event->accept();
            emit outputRequested(OutputAction::Save);
            return true;
        }
        if (key == Qt::Key_T && ctrl && !shift) {
            event->accept();
            emit outputRequested(OutputAction::Pin);
            return true;
        }
    }

    if ((key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up
         || key == Qt::Key_Down) && !ctrl && !alt && !meta) {
        if (m_annotation->objectCount() > 0)
            return false; // locked: arrow keys belong to Agent C
        if (m_adjusting) {
            event->accept();
            return true;
        }
        const qreal step = shift ? 10.0 : 1.0;
        QPointF delta;
        switch (key) {
        case Qt::Key_Left:
            delta.setX(-step);
            break;
        case Qt::Key_Right:
            delta.setX(step);
            break;
        case Qt::Key_Up:
            delta.setY(-step);
            break;
        default:
            delta.setY(step);
            break;
        }
        const QRectF moved = moveSelection(m_selection, delta, screenRect());
        if (!moved.isEmpty() && moved != m_selection) {
            hideToast();
            emit selectionChangeRequested(moved);
        }
        event->accept();
        return true;
    }
    return false;
}

void OverlayWindow::keyPressEvent(QKeyEvent *event)
{
    if (!handleKeyPress(event))
        QWidget::keyPressEvent(event);
}

bool OverlayWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (m_closing)
        return false;
    QWidget *w = qobject_cast<QWidget *>(watched);
    if (!w)
        return QWidget::eventFilter(watched, event);
    const bool isSelf = (w == this);
    if (!isSelf && !isAncestorOf(w))
        return QWidget::eventFilter(watched, event);

    const QEvent::Type type = event->type();
    if (type == QEvent::ShortcutOverride)
        return handleShortcutOverride(static_cast<QKeyEvent *>(event));
    if (type == QEvent::KeyPress) {
        const bool handled = handleKeyPress(static_cast<QKeyEvent *>(event));
        if (!handled && m_mode == Mode::Annotating) {
            // Let C handle the key first, then refresh host chrome/cursor (tool change).
            QTimer::singleShot(0, this, [this] {
                if (m_closing)
                    return;
                updateHostVisibility();
                updateOverlayCursor(m_pointerLocal);
                update();
            });
        }
        return handled;
    }
    if (type == QEvent::KeyRelease) {
        if (m_toolbar && (w == m_toolbar || m_toolbar->isAncestorOf(w)))
            refreshCursorAfterToolbarClick();
        return false;
    }
    if (type == QEvent::Leave) {
        const QRectF globalRect(mapToGlobal(QPoint(0, 0)), QSizeF(size()));
        if (!globalRect.contains(QCursor::pos())) {
            m_mouseInside = false;
            update();
        }
        return false;
    }
    if (type == QEvent::Resize && m_toolbar && w == m_toolbar) {
        QTimer::singleShot(0, this, [this] {
            if (m_closing || !m_toolbar)
                return;
            const QRectF sel = (m_mode == Mode::Annotating && m_adjusting) ? m_liveSelection
                                                                           : m_selection;
            if (!sel.isEmpty())
                placeToolbarFor(sel);
        });
        return false;
    }

    const bool isMouseEvent = type == QEvent::MouseMove || type == QEvent::MouseButtonPress
            || type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick;
    if (!isMouseEvent)
        return QWidget::eventFilter(watched, event);

    QMouseEvent *me = static_cast<QMouseEvent *>(event);
    updatePointerFromGlobal(me->globalPosition(), true);
    if (isSelf)
        return QWidget::eventFilter(watched, event);

    if (m_toolbar && (w == m_toolbar || m_toolbar->isAncestorOf(w)))
        return handleToolbarMouse(watched, event, me->globalPosition());
    if (m_canvas && (w == m_canvas || m_canvas->isAncestorOf(w)))
        return handleCanvasMouse(watched, event, me->globalPosition());

    if (type == QEvent::MouseMove && m_magnifierEnabled)
        update();
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

QString OverlayWindow::labelTextFor(const QRectF &selection) const
{
    const QSize crop = physicalCropRect(selection, m_frame.pixels.size(),
                                        m_frame.scaleX, m_frame.scaleY).size();
    return QStringLiteral("%1 × %2").arg(qMax(0, crop.width())).arg(qMax(0, crop.height()));
}

QSize OverlayWindow::labelSizeFor(const QString &text) const
{
    const QFontMetrics fm(labelFont(font()));
    return QSize(fm.horizontalAdvance(text) + 16, fm.height() + 8);
}

QRect OverlayWindow::labelRectFor(const QRectF &selection) const
{
    if (selection.isEmpty())
        return QRect();
    return labelRectNearSelection(selection, labelSizeFor(labelTextFor(selection)), screenRect());
}

QSizeF OverlayWindow::magnifierSize() const
{
    return QSizeF(kMagWidth, kMagHeight);
}

QRectF OverlayWindow::magnifierRect() const
{
    if (m_frame.pixels.isNull() || m_frame.pixels.width() <= 0 || m_frame.pixels.height() <= 0)
        return QRectF();
    const QRectF screen = screenRect();
    QVector<QRectF> avoid;

    QRectF active;
    if (m_mode == Mode::Selecting) {
        if (m_selectingDragging && !m_preview.isEmpty())
            active = m_preview;
    } else {
        active = m_adjusting ? m_liveSelection : m_selection;
        if (m_annotation && m_annotation->objectCount() == 0 && pointerToolActive()
            && !isEditingText()) {
            for (const QRectF &h : handleRects(active, screen)) {
                avoid.append(h.adjusted(-4.0, -4.0, 4.0, 4.0));
            }
        }
    }
    if (!active.isEmpty()) {
        const QRect lr = labelRectFor(active);
        if (!lr.isEmpty())
            avoid.append(QRectF(lr).adjusted(-3.0, -3.0, 3.0, 3.0));
    }
    if (m_mode == Mode::Annotating && m_toolbar && m_toolbar->isVisible())
        avoid.append(QRectF(m_toolbar->geometry()).adjusted(-4.0, -4.0, 4.0, 4.0));
    if (m_toast && m_toast->isVisible())
        avoid.append(QRectF(m_toast->geometry()).adjusted(-4.0, -4.0, 4.0, 4.0));

    return placeMagnifier(m_pointerLocal, magnifierSize(), screen, avoid, 20.0, 6.0);
}

void OverlayWindow::paintFrozenFrame(QPainter &p) const
{
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.setRenderHint(QPainter::Antialiasing, false);
    const QRectF screen = screenRect();
    p.fillRect(screen, Qt::black);
    if (!m_frame.pixels.isNull())
        p.drawImage(screen, m_frame.pixels);
    p.restore();
}

void OverlayWindow::paintDimMask(QPainter &p, const QRectF &brightRect) const
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    const QRectF screen = screenRect();
    path.addRect(screen);
    if (!brightRect.isEmpty()) {
        const QRectF b = brightRect.intersected(screen);
        if (!b.isEmpty())
            path.addRect(b);
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillPath(path, kDimColor);
    p.restore();
}

void OverlayWindow::paintCandidate(QPainter &p) const
{
    if (m_mode != Mode::Selecting || m_selectingDragging)
        return;
    if (m_hoverIndex < 0 || m_hoverIndex >= m_candidates.size())
        return;
    const Candidate &c = m_candidates.at(m_hoverIndex);
    const QRectF r = clampSelection(c.localRect, screenRect());
    if (r.isEmpty())
        return;

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(r, QColor(64, 158, 255, 34));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 120), 3.0));
    p.drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));
    p.setPen(QPen(kAccent, 1.8));
    p.drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));

    const QString title = c.raw.title.trimmed();
    if (!title.isEmpty() && r.width() >= 80.0) {
        QFont f = font();
        f.setPixelSize(12);
        const QFontMetrics fm(f);
        const int maxTextW = qMax(40, qMin(360, roundedInt(r.width()) - 28));
        const QString elided = fm.elidedText(title, Qt::ElideRight, maxTextW);
        const int tw = fm.horizontalAdvance(elided) + 20;
        const int th = fm.height() + 10;
        QRectF chip(r.left() + 6.0, r.top() + 6.0, tw, th);
        if (chip.right() > screenRect().right() - 6.0)
            chip.moveRight(screenRect().right() - 6.0);
        if (chip.bottom() > screenRect().bottom() - 6.0)
            chip.moveBottom(screenRect().bottom() - 6.0);
        p.setPen(QPen(QColor(255, 255, 255, 40), 1.0));
        p.setBrush(QColor(18, 20, 25, 214));
        p.drawRoundedRect(chip, 5.0, 5.0);
        p.setFont(f);
        p.setPen(QColor(238, 242, 248));
        p.drawText(chip, Qt::AlignCenter, elided);
    }
    p.restore();
}

void OverlayWindow::paintSelectionChrome(QPainter &p) const
{
    QRectF sel;
    if (m_mode == Mode::Selecting)
        sel = m_preview;
    else
        sel = m_adjusting ? m_liveSelection : m_selection;
    if (sel.isEmpty())
        return;
    const QRectF screen = screenRect();
    sel = clampSelection(sel, screen);
    if (sel.isEmpty())
        return;

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF borderRect = sel.adjusted(-0.5, -0.5, 0.5, 0.5);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 135), 3.0));
    p.drawRect(borderRect);
    p.setPen(QPen(kAccent, 1.6));
    p.drawRect(borderRect);

    if (m_mode == Mode::Annotating && handlesVisible()) {
        const QVector<QRectF> hs = handleRects(sel, screen, kSelectionHandleSize);
        for (const QRectF &h : hs) {
            const QRectF r = h.adjusted(0.5, 0.5, -0.5, -0.5);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 70));
            p.drawRoundedRect(r.translated(0.0, 0.8), 2.0, 2.0);
            p.setPen(QPen(kAccent, 1.4));
            p.setBrush(QColor(255, 255, 255));
            p.drawRoundedRect(r, 1.6, 1.6);
        }
    }

    // Physical pixel size label (matches SelectionSnapshot crop / output pixels).
    const QString label = labelTextFor(sel);
    const QSize ls = labelSizeFor(label);
    const QRect lr = labelRectNearSelection(sel, ls, screen);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 22, 27, 226));
    p.drawRoundedRect(QRectF(lr), 5.0, 5.0);
    p.setFont(labelFont(font()));
    p.setPen(kTextPrimary);
    p.drawText(lr, Qt::AlignCenter, label);

    if (m_mode == Mode::Annotating && isSelectionLocked() && !m_adjusting) {
        const QString lockText = QStringLiteral("选区已锁定");
        const QFont lf = smallFont(font(), true);
        const QFontMetrics lfm(lf);
        const int w = lfm.horizontalAdvance(lockText) + 34;
        const int h = lfm.height() + 10;
        QRectF chip(sel.right() - w - 8.0, sel.top() + 8.0, w, h);
        const qreal maxChipX = qMax(screen.left() + 6.0, screen.right() - w - 6.0);
        const qreal maxChipY = qMax(screen.top() + 6.0, screen.bottom() - h - 6.0);
        chip.moveLeft(qBound(screen.left() + 6.0, chip.left(), maxChipX));
        chip.moveTop(qBound(screen.top() + 6.0, chip.top(), maxChipY));
        p.setPen(QPen(QColor(255, 255, 255, 45), 1.0));
        p.setBrush(QColor(20, 22, 27, 208));
        p.drawRoundedRect(chip, 6.0, 6.0);

        // Vector lock glyph.
        const QPointF iconOrigin(chip.left() + 8.0, chip.center().y() - 6.0);
        p.setPen(QPen(QColor(255, 214, 130), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(iconOrigin.x() + 2.5, iconOrigin.y() + 0.5, 7.0, 8.0), 0, 180 * 16);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 214, 130));
        p.drawRoundedRect(QRectF(iconOrigin.x() + 1.2, iconOrigin.y() + 5.0, 9.6, 7.0), 1.6, 1.6);

        p.setFont(lf);
        p.setPen(QColor(255, 228, 176));
        p.drawText(chip.adjusted(24.0, 0.0, -6.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft, lockText);
    }
    p.restore();
}

void OverlayWindow::paintMagnifier(QPainter &p) const
{
    const QRectF r = magnifierRect();
    if (r.isEmpty())
        return;
    const QImage &img = m_frame.pixels;
    if (img.isNull() || img.width() <= 0 || img.height() <= 0)
        return;
    const int W = img.width();
    const int H = img.height();
    const qreal sx = m_frame.scaleX;
    const qreal sy = m_frame.scaleY;
    const int px = qBound(0, int(std::floor(m_pointerLocal.x() * sx)), W - 1);
    const int py = qBound(0, int(std::floor(m_pointerLocal.y() * sy)), H - 1);
    const QColor color = img.pixelColor(px, py);

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(255, 255, 255, 60), 1.0));
    p.setBrush(QColor(22, 24, 29, 246));
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);

    const QRectF imgRect(r.left() + 4.0, r.top() + 4.0, kMagImageW, kMagImageH);
    const int srcW = qBound(1, roundedInt(kMagImageW * sx / kMagZoom), W);
    const int srcH = qBound(1, roundedInt(kMagImageH * sy / kMagZoom), H);
    const int srcL = qBound(0, px - srcW / 2, W - srcW);
    const int srcT = qBound(0, py - srcH / 2, H - srcH);
    const QRectF src(srcL, srcT, srcW, srcH);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(imgRect, 4.0, 4.0);
    p.setClipPath(clip);
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(imgRect, img, src);
    p.restore();

    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal cellW = imgRect.width() / static_cast<qreal>(srcW);
    const qreal cellH = imgRect.height() / static_cast<qreal>(srcH);
    const QRectF cell(imgRect.left() + (px - srcL) * cellW,
                      imgRect.top() + (py - srcT) * cellH, cellW, cellH);
    p.setBrush(QColor(64, 158, 255, 34));
    p.setPen(QPen(kAccent, 1.4));
    p.drawRect(cell);

    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(255, 255, 255, 44), 1.0));
    p.drawRoundedRect(imgRect.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

    const qreal infoTop = imgRect.bottom() + 4.0;
    const QRectF swatch(r.left() + 8.0, infoTop + 1.0, 11.0, 11.0);
    p.setPen(QPen(QColor(255, 255, 255, 100), 1.0));
    p.setBrush(color);
    p.drawRoundedRect(swatch, 2.5, 2.5);

    p.setFont(smallFont(font(), true));
    p.setPen(kTextPrimary);
    const QRectF hexRect(swatch.right() + 6.0, infoTop - 1.0,
                         r.right() - swatch.right() - 12.0, 14.0);
    p.drawText(hexRect, Qt::AlignLeft | Qt::AlignVCenter, color.name(QColor::HexRgb).toUpper());

    p.setFont(smallFont(font(), false));
    p.setPen(QColor(190, 201, 216));
    const QRectF posRect(r.left() + 8.0, infoTop + 12.0, r.width() - 16.0, 14.0);
    p.drawText(posRect, Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("X %1   Y %2 px").arg(px).arg(py));
    p.restore();
}

void OverlayWindow::paintSelectingHint(QPainter &p) const
{
    if (m_mode != Mode::Selecting || m_selectingDragging)
        return;
    const QString hint = QStringLiteral("拖拽框选区域  ·  单击选择窗口  ·  Tab 切换窗口  ·  Esc 取消");
    QFont f = font();
    f.setPixelSize(12);
    const QFontMetrics fm(f);
    const int w = fm.horizontalAdvance(hint) + 28;
    const int h = fm.height() + 14;
    const QRectF screen = screenRect();
    QRectF r((screen.width() - w) / 2.0, screen.bottom() - h - 20.0, w, h);
    if (r.left() < 8.0)
        r.moveLeft(8.0);
    if (r.right() > screen.right() - 8.0)
        r.moveRight(screen.right() - 8.0);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(255, 255, 255, 36), 1.0));
    p.setBrush(QColor(20, 22, 27, 190));
    p.drawRoundedRect(r, 16.0, 16.0);
    p.setFont(f);
    p.setPen(QColor(232, 236, 242));
    p.drawText(r, Qt::AlignCenter, hint);
    p.restore();
}

void OverlayWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    paintFrozenFrame(p);

    QRectF active;
    bool hasSelection = false;
    if (m_mode == Mode::Selecting) {
        if (m_selectingDragging && !m_preview.isEmpty()) {
            active = m_preview;
            hasSelection = true;
        }
    } else {
        active = m_adjusting ? m_liveSelection : m_selection;
        hasSelection = !active.isEmpty();
    }
    paintDimMask(p, hasSelection ? active : QRectF());
    if (m_mode == Mode::Selecting)
        paintCandidate(p);
    if (hasSelection)
        paintSelectionChrome(p);
    if (m_mode == Mode::Selecting)
        paintSelectingHint(p);

    bool showMagnifier = false;
    if (m_magnifierEnabled && m_mouseInside && !m_outputting) {
        if (m_mode == Mode::Selecting)
            showMagnifier = true;
        else if (m_mode == Mode::Annotating && selectionAdjustAllowed()
                 && !pointerInsideToolbar(m_pointerLocal))
            showMagnifier = true;
    }
    if (showMagnifier)
        paintMagnifier(p);
}

} // namespace qtshot::overlay
