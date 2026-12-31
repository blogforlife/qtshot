#include "overlay/SelectionGeometry.h"

#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qtshot::overlay {

namespace {

QRectF normalizedRect(const QPointF &a, const QPointF &b)
{
    const qreal x1 = std::min(a.x(), b.x());
    const qreal x2 = std::max(a.x(), b.x());
    const qreal y1 = std::min(a.y(), b.y());
    const qreal y2 = std::max(a.y(), b.y());
    return QRectF(QPointF(x1, y1), QPointF(x2, y2));
}

int roundedInt(qreal value)
{
    return static_cast<int>(std::llround(value));
}

} // namespace

QRectF normalizedSelection(const QPointF &a, const QPointF &b, const QRectF &screen)
{
    const QPointF pa(qBound(screen.left(), a.x(), screen.right()),
                     qBound(screen.top(), a.y(), screen.bottom()));
    const QPointF pb(qBound(screen.left(), b.x(), screen.right()),
                     qBound(screen.top(), b.y(), screen.bottom()));
    return normalizedRect(pa, pb);
}

QRectF clampSelection(const QRectF &rect, const QRectF &screen)
{
    if (rect.isEmpty() || screen.isEmpty())
        return QRectF();
    QRectF r = rect.normalized().intersected(screen);
    if (r.width() <= 0.0 || r.height() <= 0.0)
        return QRectF();
    return r;
}

QRectF moveSelection(const QRectF &start, const QPointF &delta, const QRectF &screen)
{
    if (start.isEmpty() || screen.isEmpty())
        return start;
    const QRectF r = start.normalized();
    const qreal maxX = std::max(screen.left(), screen.right() - r.width());
    const qreal maxY = std::max(screen.top(), screen.bottom() - r.height());
    const qreal x = qBound(screen.left(), r.x() + delta.x(), maxX);
    const qreal y = qBound(screen.top(), r.y() + delta.y(), maxY);
    return QRectF(x, y, r.width(), r.height());
}

QRectF resizeSelection(const QRectF &startRect, Handle handle, const QPointF &delta,
                       const QRectF &screen, bool lockAspect)
{
    const QRectF start = startRect.normalized();
    if (start.isEmpty() || screen.isEmpty() || handle == Handle::None || handle == Handle::Inside)
        return start;

    const qreal minS = kMinSelectionLogical;
    const bool left = handle == Handle::TopLeft || handle == Handle::Left
            || handle == Handle::BottomLeft;
    const bool right = handle == Handle::TopRight || handle == Handle::Right
            || handle == Handle::BottomRight;
    const bool top = handle == Handle::TopLeft || handle == Handle::Top
            || handle == Handle::TopRight;
    const bool bottom = handle == Handle::BottomLeft || handle == Handle::Bottom
            || handle == Handle::BottomRight;
    const bool corner = (left || right) && (top || bottom);

    if (lockAspect && corner) {
        // Anchor the opposite corner and scale both axes from the original aspect ratio.
        const qreal anchorX = right ? start.left() : start.right();
        const qreal anchorY = bottom ? start.top() : start.bottom();
        const qreal signX = right ? 1.0 : -1.0;
        const qreal signY = bottom ? 1.0 : -1.0;
        const qreal maxW = std::max(minS, right ? screen.right() - anchorX : anchorX - screen.left());
        const qreal maxH = std::max(minS, bottom ? screen.bottom() - anchorY : anchorY - screen.top());
        const qreal aspect = start.width() / start.height();

        const qreal rawW = start.width() + signX * delta.x();
        const qreal rawH = start.height() + signY * delta.y();
        qreal w = qBound(minS, rawW, maxW);
        qreal h = qBound(minS, rawH, maxH);
        if (w / h > aspect)
            w = h * aspect;
        else
            h = w / aspect;
        if (w < minS) {
            w = minS;
            h = w / aspect;
        }
        if (h < minS) {
            h = minS;
            w = h * aspect;
        }
        if (w > maxW) {
            w = maxW;
            h = w / aspect;
        }
        if (h > maxH) {
            h = maxH;
            w = h / aspect;
        }
        // Minimum size wins over the ratio only when the screen/aspect makes it impossible.
        w = qBound(minS, w, maxW);
        h = qBound(minS, h, maxH);
        const qreal x = right ? anchorX : anchorX - w;
        const qreal y = bottom ? anchorY : anchorY - h;
        return QRectF(x, y, w, h);
    }

    qreal newL = start.left();
    qreal newT = start.top();
    qreal newR = start.right();
    qreal newB = start.bottom();
    if (left)
        newL = qBound(screen.left(), start.left() + delta.x(), start.right() - minS);
    if (right)
        newR = qBound(start.left() + minS, start.right() + delta.x(), screen.right());
    if (top)
        newT = qBound(screen.top(), start.top() + delta.y(), start.bottom() - minS);
    if (bottom)
        newB = qBound(start.top() + minS, start.bottom() + delta.y(), screen.bottom());
    return QRectF(newL, newT, std::max(0.0, newR - newL), std::max(0.0, newB - newT));
}

QVector<QRectF> handleRects(const QRectF &selection, const QRectF &screen, qreal handleSize)
{
    QVector<QRectF> rects;
    if (selection.isEmpty() || screen.isEmpty() || handleSize <= 0.0)
        return rects;

    const QRectF sel = selection.normalized();
    const qreal cx = sel.center().x();
    const qreal cy = sel.center().y();
    const QPointF centers[kHandleCount] = {
        {sel.left(), sel.top()},
        {cx, sel.top()},
        {sel.right(), sel.top()},
        {sel.right(), cy},
        {sel.right(), sel.bottom()},
        {cx, sel.bottom()},
        {sel.left(), sel.bottom()},
        {sel.left(), cy},
    };
    rects.reserve(kHandleCount);
    const qreal maxX = std::max(screen.left(), screen.right() - handleSize);
    const qreal maxY = std::max(screen.top(), screen.bottom() - handleSize);
    for (const QPointF &c : centers) {
        const qreal x = qBound(screen.left(), c.x() - handleSize / 2.0, maxX);
        const qreal y = qBound(screen.top(), c.y() - handleSize / 2.0, maxY);
        rects.append(QRectF(x, y, handleSize, handleSize));
    }
    return rects;
}

Handle hitTestSelection(const QRectF &selection, const QPointF &pos, const QRectF &screen,
                        qreal handleSize, qreal tolerance)
{
    if (selection.isEmpty() || screen.isEmpty())
        return Handle::None;
    const QRectF sel = selection.normalized();
    const QVector<QRectF> handles = handleRects(sel, screen, handleSize);
    if (handles.size() == kHandleCount) {
        int best = -1;
        qreal bestDistance = std::numeric_limits<qreal>::max();
        for (int i = 0; i < kHandleCount; ++i) {
            const QRectF hit = handles.at(i).adjusted(-tolerance, -tolerance, tolerance, tolerance);
            if (!hit.contains(pos))
                continue;
            const QPointF c = handles.at(i).center();
            const qreal distance = std::abs(c.x() - pos.x()) + std::abs(c.y() - pos.y());
            if (distance < bestDistance - 1e-9) {
                bestDistance = distance;
                best = i;
            }
        }
        if (best >= 0)
            return static_cast<Handle>(static_cast<int>(Handle::TopLeft) + best);
    }

    // Dragging an edge anywhere along the border works in addition to the midpoint handles.
    const qreal tol = kSelectionEdgeTolerance;
    const QRectF outer = sel.adjusted(-tol, -tol, tol, tol);
    if (!outer.contains(pos))
        return Handle::None;
    const qreal px = qBound(sel.left(), pos.x(), sel.right());
    const qreal py = qBound(sel.top(), pos.y(), sel.bottom());
    const bool nearL = px - sel.left() <= tol;
    const bool nearR = sel.right() - px <= tol;
    const bool nearT = py - sel.top() <= tol;
    const bool nearB = sel.bottom() - py <= tol;
    if (nearL && nearT)
        return Handle::TopLeft;
    if (nearR && nearT)
        return Handle::TopRight;
    if (nearL && nearB)
        return Handle::BottomLeft;
    if (nearR && nearB)
        return Handle::BottomRight;
    if (nearL)
        return Handle::Left;
    if (nearR)
        return Handle::Right;
    if (nearT)
        return Handle::Top;
    if (nearB)
        return Handle::Bottom;
    if (sel.contains(pos))
        return Handle::Inside;
    return Handle::None;
}

QRect physicalCropRect(const QRectF &selection, const QSize &physicalSize,
                       qreal scaleX, qreal scaleY)
{
    const int w = physicalSize.width();
    const int h = physicalSize.height();
    if (w <= 0 || h <= 0 || selection.isEmpty() || scaleX <= 0.0 || scaleY <= 0.0)
        return QRect();
    const QRectF sel = selection.normalized();
    const int rawL = roundedInt(sel.left() * scaleX);
    const int rawT = roundedInt(sel.top() * scaleY);
    const int rawR = roundedInt(sel.right() * scaleX);
    const int rawB = roundedInt(sel.bottom() * scaleY);
    const int l = qBound(0, rawL, w - 1);
    const int t = qBound(0, rawT, h - 1);
    const int r = qBound(l + 1, rawR, w);
    const int b = qBound(t + 1, rawB, h);
    return QRect(l, t, r - l, b - t);
}

QRect clampedToolbarPosition(const QPointF &desiredTopLeft, const QSize &toolbarSize,
                             const QRectF &screen, qreal margin)
{
    const int W = roundedInt(screen.width());
    const int H = roundedInt(screen.height());
    const int m = roundedInt(margin);
    const int maxX = std::max(m, W - toolbarSize.width() - m);
    const int maxY = std::max(m, H - toolbarSize.height() - m);
    const int x = qBound(m, roundedInt(desiredTopLeft.x()), maxX);
    const int y = qBound(m, roundedInt(desiredTopLeft.y()), maxY);
    return QRect(x, y, toolbarSize.width(), toolbarSize.height());
}

QRect toolbarRect(const QRectF &selection, const QSize &toolbarSize, const QRectF &screen,
                  qreal gap, qreal margin)
{
    if (toolbarSize.isEmpty() || screen.isEmpty())
        return QRect();
    const int W = roundedInt(screen.width());
    const int H = roundedInt(screen.height());
    const int m = roundedInt(margin);
    const int tw = toolbarSize.width();
    const int th = toolbarSize.height();
    const int maxX = std::max(m, W - tw - m);
    const int maxY = std::max(m, H - th - m);
    const int centeredX = qBound(m, roundedInt(selection.center().x() - tw / 2.0), maxX);
    const int centeredY = qBound(m, roundedInt(selection.center().y() - th / 2.0), maxY);

    // Preferred: directly below, fully visible.
    const int belowY = roundedInt(selection.bottom() + gap);
    if (belowY <= maxY && belowY >= m)
        return QRect(centeredX, belowY, tw, th);

    // Then above.
    const int aboveY = roundedInt(selection.top() - gap - th);
    if (aboveY >= m && aboveY <= maxY)
        return QRect(centeredX, aboveY, tw, th);

    // Then to the right / left when there is room.
    const int rightX = roundedInt(selection.right() + gap);
    if (rightX <= maxX && rightX >= m)
        return QRect(rightX, centeredY, tw, th);
    const int leftX = roundedInt(selection.left() - gap - tw);
    if (leftX >= m && leftX <= maxX)
        return QRect(leftX, centeredY, tw, th);

    // Last resort (e.g. full-screen selection): keep the whole toolbar on screen.
    const int fallbackY = qBound(m, belowY, maxY);
    return QRect(centeredX, fallbackY, tw, th);
}

QRectF placeMagnifier(const QPointF &pointer, const QSizeF &size, const QRectF &screen,
                      const QVector<QRectF> &avoid, qreal offset, qreal margin)
{
    if (size.isEmpty() || screen.isEmpty())
        return QRectF();
    const qreal minX = screen.left() + margin;
    const qreal minY = screen.top() + margin;
    const qreal maxX = screen.right() - margin - size.width();
    const qreal maxY = screen.bottom() - margin - size.height();
    if (maxX < minX || maxY < minY) {
        // Screen smaller than the magnifier: clamp to the top-left corner as best effort.
        return QRectF(screen.left(), screen.top(),
                      std::min(size.width(), screen.width()),
                      std::min(size.height(), screen.height()));
    }

    const qreal rightX = pointer.x() + offset;
    const qreal leftX = pointer.x() - offset - size.width();
    const qreal belowY = pointer.y() + offset;
    const qreal aboveY = pointer.y() - offset - size.height();
    const QVector<QPointF> candidates = {
        {rightX, belowY},
        {leftX, belowY},
        {rightX, aboveY},
        {leftX, aboveY},
        {pointer.x() - size.width() / 2.0, belowY},
        {pointer.x() - size.width() / 2.0, aboveY},
    };

    QVector<QRectF> forbidden = avoid;
    forbidden.append(QRectF(pointer.x() - 10.0, pointer.y() - 10.0, 20.0, 20.0));

    QRectF best;
    qreal bestPenalty = std::numeric_limits<qreal>::max();
    for (const QPointF &raw : candidates) {
        const qreal cx = qBound(minX, raw.x(), maxX);
        const qreal cy = qBound(minY, raw.y(), maxY);
        const QRectF rect(cx, cy, size.width(), size.height());
        qreal penalty = 0.0;
        // Prefer a placement that was not pushed against the screen edge.
        if (std::abs(cx - raw.x()) > 0.5)
            penalty += 40.0;
        if (std::abs(cy - raw.y()) > 0.5)
            penalty += 40.0;
        for (const QRectF &blocked : forbidden) {
            const QRectF overlap = rect.intersected(blocked);
            if (overlap.isValid() && !overlap.isEmpty())
                penalty += 1000.0 + overlap.width() * overlap.height();
        }
        if (penalty < 1e-9)
            return rect;
        if (penalty < bestPenalty) {
            bestPenalty = penalty;
            best = rect;
        }
    }
    return best;
}

QRect labelRectNearSelection(const QRectF &selection, const QSize &labelSize,
                             const QRectF &screen, qreal margin)
{
    if (labelSize.isEmpty() || screen.isEmpty())
        return QRect();
    const int W = roundedInt(screen.width());
    const int H = roundedInt(screen.height());
    const int m = roundedInt(margin);
    const int lw = labelSize.width();
    const int lh = labelSize.height();
    const int maxX = std::max(m, W - lw - m);
    const int maxY = std::max(m, H - lh - m);
    const int x = qBound(m, roundedInt(selection.left()), maxX);
    const int aboveY = roundedInt(selection.top()) - lh - 4;
    if (aboveY >= m)
        return QRect(x, aboveY, lw, lh);
    const int insideX = qBound(m, roundedInt(selection.left()) + 6, maxX);
    const int insideY = qBound(m, roundedInt(selection.top()) + 6, maxY);
    return QRect(insideX, insideY, lw, lh);
}

} // namespace qtshot::overlay
