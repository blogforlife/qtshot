#pragma once

// Pure geometry helpers for the screenshot overlay (Agent B).
// No QWidget / platform dependency so the rules can be unit-tested offscreen.

#include "contracts/Types.h"

#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QVector>

namespace qtshot::overlay {

inline constexpr qreal kMinSelectionLogical = 4.0;
inline constexpr qreal kSelectionHandleSize = 8.0;
inline constexpr qreal kSelectionHandleHitTolerance = 2.0;
inline constexpr qreal kSelectionEdgeTolerance = 4.0;
inline constexpr qreal kClickSlopLogical = 4.0;
inline constexpr qreal kToolbarGap = 8.0;
inline constexpr qreal kScreenMargin = 8.0;

enum class Handle {
    None = 0,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
    Inside,
};

inline constexpr int kHandleCount = 8;

// Normalizes a drag between two points, clamped to the logical screen rect.
QRectF normalizedSelection(const QPointF &a, const QPointF &b, const QRectF &screen);

// Intersects with the screen rect. Returns a null rect when nothing remains.
QRectF clampSelection(const QRectF &rect, const QRectF &screen);

// Translates a selection while keeping its size and staying fully on screen.
QRectF moveSelection(const QRectF &start, const QPointF &delta, const QRectF &screen);

// Resizes from the dragged handle. Corners honor lockAspect (Shift); edges never
// change aspect. Result is clamped to screen, at least 4x4 logical pixels.
QRectF resizeSelection(const QRectF &startRect, Handle handle, const QPointF &delta,
                       const QRectF &screen, bool lockAspect);

// Eight handle rects in Handle order (TopLeft, Top, TopRight, Right, BottomRight,
// Bottom, BottomLeft, Left), shifted inside the screen when they touch an edge.
QVector<QRectF> handleRects(const QRectF &selection, const QRectF &screen,
                            qreal handleSize = kSelectionHandleSize);

Handle hitTestSelection(const QRectF &selection, const QPointF &pos, const QRectF &screen,
                        qreal handleSize = kSelectionHandleSize,
                        qreal tolerance = kSelectionHandleHitTolerance);

// Exact physical crop for a logical selection. Uses the same rounding for the size label
// and for SelectionSnapshot::basePixels. Result is at least 1x1 and never out of bounds.
QRect physicalCropRect(const QRectF &selection, const QSize &physicalSize,
                       qreal scaleX, qreal scaleY);

// Default toolbar placement: below the selection, then above, then beside it, finally
// clamped inside the screen. Never returns a rect outside the screen.
QRect toolbarRect(const QRectF &selection, const QSize &toolbarSize, const QRectF &screen,
                  qreal gap = kToolbarGap, qreal margin = kScreenMargin);

// Keeps a (possibly user-dragged) toolbar position complete and inside the screen.
QRect clampedToolbarPosition(const QPointF &desiredTopLeft, const QSize &toolbarSize,
                             const QRectF &screen, qreal margin = kScreenMargin);

// Magnifier placement: avoids the pointer, the screen edges and every avoid rect.
QRectF placeMagnifier(const QPointF &pointer, const QSizeF &size, const QRectF &screen,
                      const QVector<QRectF> &avoid, qreal offset = 20.0, qreal margin = 6.0);

// Size label near the selection (above it when possible, otherwise inside its top-left).
QRect labelRectNearSelection(const QRectF &selection, const QSize &labelSize,
                             const QRectF &screen, qreal margin = 6.0);

} // namespace qtshot::overlay
