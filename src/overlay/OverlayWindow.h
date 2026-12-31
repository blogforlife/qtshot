#pragma once

// Full-screen (target monitor only) screenshot overlay for QtShot, owned by Agent B.
// It paints the frozen frame, dim mask, selection chrome, window candidates and magnifier;
// it hosts Agent C's AnnotationController widgets and never composites output pixels itself.

#include "contracts/Canvas.h"
#include "contracts/Platform.h"
#include "contracts/Types.h"
#include "overlay/SelectionGeometry.h"
#include "ui/common/Toast.h"

#include <QPointer>
#include <QRectF>
#include <QWidget>

class QKeyEvent;
class QMouseEvent;

namespace qtshot::overlay {

class OverlayWindow : public QWidget {
    Q_OBJECT
public:
    OverlayWindow(const FrozenFrame &frame, IWindowEnumerator *windows, QWidget *parent = nullptr);
    ~OverlayWindow() override;

    const FrozenFrame &frame() const { return m_frame; }
    QRectF screenRect() const;
    QRectF selectionRect() const { return m_selection; }
    QRectF liveSelectionRect() const;
    QPointF localToGlobal(const QPointF &local) const;
    QPointF globalToLocal(const QPointF &global) const;

    AnnotationController *annotation() const { return m_annotation.data(); }
    QWidget *canvasWidget() const;
    QWidget *toolbarWidget() const;
    ui::Toast *toast() const { return m_toast; }

    // Controller-driven state.
    void beginSelecting();
    void setAnnotationController(AnnotationController *annotation);
    void enterAnnotating(const QRectF &selection, AnnotationController *annotation);
    void applySelection(const QRectF &selection);
    void setMagnifierEnabled(bool enabled);
    void setOutputting(bool outputting);
    void setSelectionLocked(bool locked);
    void focusAnnotation();
    void prepareForClose();

    bool isOutputting() const { return m_outputting; }
    bool isSelectionLocked() const;
    bool isEditingText() const;
    bool handlesVisible() const;
    bool pointerToolActive() const;
    bool selectionAdjustAllowed() const;
    bool isAnnotating() const { return m_mode == Mode::Annotating; }

    void showToast(const QString &text, ui::Toast::Level level = ui::Toast::Level::Info,
                   int timeoutMs = 3000);
    void hideToast();

signals:
    void selectionCommitted(const QRectF &localRect);
    void selectionChangeRequested(const QRectF &localRect);
    void cancelRequested();
    void outputRequested(qtshot::OutputAction action);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Candidate {
        WindowCandidate raw;
        QRectF localRect;
    };

    enum class Mode {
        Selecting,
        Annotating,
    };

    // ----- painting -----
    void paintFrozenFrame(QPainter &p) const;
    void paintDimMask(QPainter &p, const QRectF &brightRect) const;
    void paintCandidate(QPainter &p) const;
    void paintSelectionChrome(QPainter &p) const;
    void paintMagnifier(QPainter &p) const;
    void paintSelectingHint(QPainter &p) const;
    QString labelTextFor(const QRectF &selection) const;
    QSize labelSizeFor(const QString &text) const;
    QRect labelRectFor(const QRectF &selection) const;
    QRectF magnifierRect() const;
    QSizeF magnifierSize() const;

    // ----- window candidates -----
    QVector<Candidate> collectCandidates(const QPointF &globalPointer) const;
    void refreshCandidates(const QPointF &localPointer);
    void clearCandidates();
    void cycleCandidates(int step);

    // ----- pointer / cursors -----
    void updatePointerFromGlobal(const QPointF &global, bool inside);
    void updateOverlayCursor(const QPointF &localPos, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    void setAdjustOverrideCursor(Handle handle);
    void restoreOverrideCursor();
    Qt::CursorShape cursorForHandle(Handle handle) const;
    bool pointerInsideToolbar(const QPointF &local) const;

    // ----- selection adjustment -----
    bool maybeStartSelectionAdjust(const QPointF &localPos);
    void applyResizeOrMove(const QPointF &localPos, Qt::KeyboardModifiers modifiers);
    bool finishSelectionAdjust();
    void cancelSelectionAdjust();

    // ----- annotation host -----
    QRect canvasGeometryFor(const QRectF &selection) const;
    QSize toolbarPreferredSize();
    void ensureToolbarSize();
    void placeToolbarFor(const QRectF &selection);
    void repositionCanvasFor(const QRectF &selection);
    void raiseHostWidgets();
    void updateHostVisibility();
    void onObjectCountChanged(int count);
    void onTextEditingChanged(bool editing);
    void onAnnotationActionRequested(qtshot::OutputAction action);
    void onAnnotationNotice(const QString &message);

    // ----- keyboard -----
    bool handleShortcutOverride(QKeyEvent *event);
    bool handleKeyPress(QKeyEvent *event);

    // ----- mouse helpers -----
    void handleSelectingPress(const QPointF &local);
    void handleSelectingMove(const QPointF &local);
    void handleSelectingRelease(const QPointF &local);
    bool handleToolbarMouse(QObject *watched, QEvent *event, const QPointF &global);
    bool handleCanvasMouse(QObject *watched, QEvent *event, const QPointF &global);
    void refreshCursorAfterToolbarClick();

    // ----- data -----
    FrozenFrame m_frame;
    IWindowEnumerator *m_windows = nullptr;
    QPointer<AnnotationController> m_annotation;
    QPointer<QWidget> m_canvas;
    QPointer<QWidget> m_toolbar;
    ui::Toast *m_toast = nullptr;
    QVector<QMetaObject::Connection> m_annotationConnections;

    Mode m_mode = Mode::Selecting;
    bool m_magnifierEnabled = true;
    bool m_locked = false;
    bool m_editingText = false;
    bool m_outputting = false;
    bool m_closing = false;
    bool m_filterInstalled = false;
    bool m_overrideCursorActive = false;
    bool m_toolbarUserPositioned = false;
    bool m_toolbarSizeInitialized = false;
    bool m_toolbarDragPending = false;
    bool m_toolbarDragging = false;
    QPointF m_toolbarPressGlobal;
    QPoint m_toolbarPressTopLeft;
    QPointer<QObject> m_toolbarPressedWidget;

    QRectF m_selection;
    QRectF m_preview;
    QRectF m_liveSelection;
    bool m_adjusting = false;
    Handle m_adjustHandle = Handle::None;
    QRectF m_adjustStart;
    QPointF m_adjustPressLocal;

    bool m_selectingPressActive = false;
    bool m_selectingDragging = false;
    QPointF m_selectingPress;
    QVector<Candidate> m_candidates;
    int m_hoverIndex = -1;
    bool m_tabMode = false;

    QPointF m_pointerLocal;
    bool m_mouseInside = false;
    QPointF m_lastGlobalPointer;

    // ----- static style tokens (no PixPin assets) -----
    static constexpr int kToastDefaultMs = 3000;
};

} // namespace qtshot::overlay
