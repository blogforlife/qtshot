#include "AnnotationTypes.h"

#include <QLineF>

#include <algorithm>
#include <cmath>

namespace qtshot {
namespace {

constexpr qreal kPi = 3.14159265358979323846;

qreal clampValue(qreal value, qreal low, qreal high)
{
    return std::max(low, std::min(value, high));
}

} // namespace

bool AnnotationObject::isOcclusion() const
{
    return kind == Kind::Mosaic || kind == Kind::Blur || kind == Kind::Solid;
}

AnnotationObject::Kind AnnotationObject::kindForTool(AnnotationTool tool)
{
    switch (tool) {
    case AnnotationTool::Rect:
        return Kind::Rect;
    case AnnotationTool::Ellipse:
        return Kind::Ellipse;
    case AnnotationTool::Arrow:
        return Kind::Arrow;
    case AnnotationTool::Text:
        return Kind::Text;
    case AnnotationTool::Number:
        return Kind::Number;
    case AnnotationTool::Mosaic:
        return Kind::Mosaic;
    case AnnotationTool::Blur:
        return Kind::Blur;
    case AnnotationTool::Solid:
        return Kind::Solid;
    case AnnotationTool::Pointer:
        break;
    }
    return Kind::Rect;
}

bool AnnotationObject::isOcclusionTool(AnnotationTool tool)
{
    return tool == AnnotationTool::Mosaic || tool == AnnotationTool::Blur || tool == AnnotationTool::Solid;
}

bool AnnotationObject::isShapeTool(AnnotationTool tool)
{
    return tool == AnnotationTool::Rect || tool == AnnotationTool::Ellipse || tool == AnnotationTool::Arrow
           || tool == AnnotationTool::Mosaic || tool == AnnotationTool::Blur || tool == AnnotationTool::Solid;
}

QPointF clampPointToCanvas(const QPointF &point, const QSizeF &canvasSize)
{
    return QPointF(clampValue(point.x(), 0.0, std::max(0.0, canvasSize.width())),
                   clampValue(point.y(), 0.0, std::max(0.0, canvasSize.height())));
}

QRectF objectRect(const AnnotationObject &obj)
{
    if (obj.kind == AnnotationObject::Kind::Arrow)
        return QRectF(obj.start, obj.end).normalized();
    return obj.rect.normalized();
}

QRectF objectVisualBounds(const AnnotationObject &obj)
{
    const QRectF r = objectRect(obj);
    if (obj.kind == AnnotationObject::Kind::Arrow) {
        const qreal pad = obj.lineWidth / 2.0 + 2.0;
        return r.adjusted(-pad, -pad, pad, pad);
    }
    if (obj.kind == AnnotationObject::Kind::Text || obj.kind == AnnotationObject::Kind::Number)
        return r.adjusted(-2.0, -2.0, 2.0, 2.0);
    if (obj.isOcclusion())
        return r;
    const qreal pad = obj.lineWidth / 2.0 + 1.0;
    return r.adjusted(-pad, -pad, pad, pad);
}

bool objectHasResizeHandles(const AnnotationObject &obj)
{
    switch (obj.kind) {
    case AnnotationObject::Kind::Rect:
    case AnnotationObject::Kind::Ellipse:
    case AnnotationObject::Kind::Arrow:
    case AnnotationObject::Kind::Mosaic:
    case AnnotationObject::Kind::Blur:
    case AnnotationObject::Kind::Solid:
        return true;
    default:
        return false;
    }
}

QVector<QPair<Handle, QPointF>> objectHandles(const AnnotationObject &obj)
{
    QVector<QPair<Handle, QPointF>> result;
    if (obj.kind == AnnotationObject::Kind::Arrow) {
        result.append({ Handle::ArrowStart, obj.start });
        result.append({ Handle::ArrowEnd, obj.end });
        return result;
    }
    if (!objectHasResizeHandles(obj))
        return result;
    const QRectF r = obj.rect.normalized();
    const qreal cx = r.center().x();
    const qreal cy = r.center().y();
    result.append({ Handle::TopLeft, r.topLeft() });
    result.append({ Handle::Top, QPointF(cx, r.top()) });
    result.append({ Handle::TopRight, r.topRight() });
    result.append({ Handle::Right, QPointF(r.right(), cy) });
    result.append({ Handle::BottomRight, r.bottomRight() });
    result.append({ Handle::Bottom, QPointF(cx, r.bottom()) });
    result.append({ Handle::BottomLeft, r.bottomLeft() });
    result.append({ Handle::Left, QPointF(r.left(), cy) });
    return result;
}

QPointF handlePoint(const AnnotationObject &obj, Handle handle)
{
    if (obj.kind == AnnotationObject::Kind::Arrow)
        return handle == Handle::ArrowStart ? obj.start : obj.end;
    const QRectF r = obj.rect.normalized();
    switch (handle) {
    case Handle::TopLeft:
        return r.topLeft();
    case Handle::Top:
        return QPointF(r.center().x(), r.top());
    case Handle::TopRight:
        return r.topRight();
    case Handle::Right:
        return QPointF(r.right(), r.center().y());
    case Handle::BottomRight:
        return r.bottomRight();
    case Handle::Bottom:
        return QPointF(r.center().x(), r.bottom());
    case Handle::BottomLeft:
        return r.bottomLeft();
    case Handle::Left:
        return QPointF(r.left(), r.center().y());
    default:
        return r.center();
    }
}

bool objectHitTest(const AnnotationObject &obj, const QPointF &pos, qreal tolerance)
{
    switch (obj.kind) {
    case AnnotationObject::Kind::Arrow: {
        const QPointF d = obj.end - obj.start;
        const qreal len2 = QPointF::dotProduct(d, d);
        qreal t = 0.0;
        if (len2 > 1e-9)
            t = clampValue(QPointF::dotProduct(pos - obj.start, d) / len2, 0.0, 1.0);
        const QPointF proj = obj.start + d * t;
        return QLineF(proj, pos).length() <= tolerance + obj.lineWidth / 2.0;
    }
    case AnnotationObject::Kind::Ellipse: {
        const QRectF r = obj.rect.normalized();
        const qreal rx = r.width() / 2.0 + tolerance;
        const qreal ry = r.height() / 2.0 + tolerance;
        if (rx <= 0.0 || ry <= 0.0)
            return false;
        const qreal dx = (pos.x() - r.center().x()) / rx;
        const qreal dy = (pos.y() - r.center().y()) / ry;
        return dx * dx + dy * dy <= 1.0;
    }
    default:
        return objectRect(obj).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(pos);
    }
}

Handle objectHandleAt(const AnnotationObject &obj, const QPointF &pos, qreal tolerance)
{
    if (!objectHasResizeHandles(obj))
        return Handle::None;
    Handle best = Handle::None;
    qreal bestDistance = tolerance;
    const auto handles = objectHandles(obj);
    for (const auto &entry : handles) {
        const qreal distance = QLineF(entry.second, pos).length();
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = entry.first;
        }
    }
    return best;
}

void syncArrowRect(AnnotationObject &obj)
{
    obj.rect = QRectF(obj.start, obj.end).normalized();
}

bool sameGeometry(const AnnotationObject &a, const AnnotationObject &b)
{
    return a.rect == b.rect && a.start == b.start && a.end == b.end;
}

bool applyHandleDrag(AnnotationObject &obj, Handle handle, const QPointF &pointer, const QPointF &dragOrigin,
                     const QSizeF &canvasSize, bool shift)
{
    Q_UNUSED(dragOrigin)
    constexpr qreal minSize = 8.0;
    const qreal W = std::max(0.0, canvasSize.width());
    const qreal H = std::max(0.0, canvasSize.height());

    if (handle == Handle::None)
        return false;

    if (obj.kind == AnnotationObject::Kind::Arrow) {
        if (handle != Handle::ArrowStart && handle != Handle::ArrowEnd)
            return false;
        const QPointF other = handle == Handle::ArrowStart ? obj.end : obj.start;
        QPointF target = clampPointToCanvas(pointer, canvasSize);
        if (shift) {
            const qreal step = kPi / 12.0; // 15 degrees
            qreal angle = std::atan2(target.y() - other.y(), target.x() - other.x());
            angle = std::round(angle / step) * step;
            const qreal length = std::hypot(target.x() - other.x(), target.y() - other.y());
            target = clampPointToCanvas(other + QPointF(std::cos(angle), std::sin(angle)) * length, canvasSize);
        }
        if (QLineF(other, target).length() < minSize) {
            QPointF d = target - other;
            const qreal len = std::hypot(d.x(), d.y());
            if (len < 1e-6)
                return false;
            const QPointF candidate = clampPointToCanvas(other + d / len * minSize, canvasSize);
            if (QLineF(other, candidate).length() + 1e-6 < minSize)
                return false;
            target = candidate;
        }
        if (handle == Handle::ArrowStart) {
            if (obj.start == target)
                return false;
            obj.start = target;
        } else {
            if (obj.end == target)
                return false;
            obj.end = target;
        }
        syncArrowRect(obj);
        return true;
    }

    if (!objectHasResizeHandles(obj))
        return false;

    const QRectF r = obj.rect.normalized();
    qreal l = r.left();
    qreal t = r.top();
    qreal rr = r.right();
    qreal b = r.bottom();

    const bool left = handle == Handle::TopLeft || handle == Handle::Left || handle == Handle::BottomLeft;
    const bool right = handle == Handle::TopRight || handle == Handle::Right || handle == Handle::BottomRight;
    const bool top = handle == Handle::TopLeft || handle == Handle::Top || handle == Handle::TopRight;
    const bool bottom = handle == Handle::BottomLeft || handle == Handle::Bottom || handle == Handle::BottomRight;
    if (!((left || right) && (top || bottom)) && !left && !right && !top && !bottom)
        return false;

    QPointF p = pointer;

    if ((left || right) && (top || bottom) && shift) {
        // Corner handle: keep the opposite corner fixed and lock a square anchored there.
        const QPointF anchor(right ? l : rr, bottom ? t : b);
        const qreal sx = left ? -1.0 : 1.0;
        const qreal sy = top ? -1.0 : 1.0;
        const qreal dx = p.x() - anchor.x();
        const qreal dy = p.y() - anchor.y();
        const qreal maxW = sx < 0 ? anchor.x() : (W - anchor.x());
        const qreal maxH = sy < 0 ? anchor.y() : (H - anchor.y());
        if (maxW < minSize || maxH < minSize)
            return false;
        const qreal side = clampValue(std::max(std::abs(dx), std::abs(dy)), minSize, std::min(maxW, maxH));
        p = QPointF(anchor.x() + sx * side, anchor.y() + sy * side);
    }

    if (left) {
        if (rr - minSize < 0.0)
            return false;
        l = clampValue(p.x(), 0.0, rr - minSize);
    } else if (right) {
        if (l + minSize > W)
            return false;
        rr = clampValue(p.x(), l + minSize, W);
    }
    if (top) {
        if (b - minSize < 0.0)
            return false;
        t = clampValue(p.y(), 0.0, b - minSize);
    } else if (bottom) {
        if (t + minSize > H)
            return false;
        b = clampValue(p.y(), t + minSize, H);
    }

    if (rr - l < minSize - 1e-9 || b - t < minSize - 1e-9)
        return false;
    const QRectF next(l, t, rr - l, b - t);
    if (next == obj.rect)
        return false;
    obj.rect = next;
    return true;
}

bool moveObject(AnnotationObject &obj, const QPointF &delta, const QSizeF &canvasSize)
{
    const qreal W = std::max(0.0, canvasSize.width());
    const qreal H = std::max(0.0, canvasSize.height());

    if (obj.kind == AnnotationObject::Kind::Arrow) {
        const qreal minX = std::min(obj.start.x(), obj.end.x());
        const qreal maxX = std::max(obj.start.x(), obj.end.x());
        const qreal minY = std::min(obj.start.y(), obj.end.y());
        const qreal maxY = std::max(obj.start.y(), obj.end.y());
        qreal dx = 0.0;
        qreal dy = 0.0;
        if (maxX - minX <= W + 1e-9)
            dx = clampValue(delta.x(), -minX, W - maxX);
        if (maxY - minY <= H + 1e-9)
            dy = clampValue(delta.y(), -minY, H - maxY);
        if (dx == 0.0 && dy == 0.0)
            return false;
        obj.start += QPointF(dx, dy);
        obj.end += QPointF(dx, dy);
        syncArrowRect(obj);
        return true;
    }

    const QRectF r = obj.rect.normalized();
    qreal dx = 0.0;
    qreal dy = 0.0;
    if (r.width() <= W + 1e-9)
        dx = clampValue(delta.x(), -r.left(), W - r.right());
    if (r.height() <= H + 1e-9)
        dy = clampValue(delta.y(), -r.top(), H - r.bottom());
    if (dx == 0.0 && dy == 0.0)
        return false;
    obj.rect = r.translated(dx, dy);
    return true;
}

AnnotationObject makeProtoObject(int id, AnnotationTool tool, const QPointF &start, const StyleDefaults &defaults)
{
    AnnotationObject obj;
    obj.id = id;
    obj.kind = AnnotationObject::kindForTool(tool);
    obj.color = tool == AnnotationTool::Solid ? defaults.solidColor : defaults.color;
    if (!obj.color.isValid())
        obj.color = tool == AnnotationTool::Solid ? QColor(0, 0, 0) : QColor(255, 59, 48);
    obj.lineWidth = defaults.lineWidth;
    obj.fontSize = defaults.fontSize;
    obj.numberDiameter = defaults.numberDiameter;
    obj.mosaicBlock = defaults.mosaicBlock > 0 ? defaults.mosaicBlock : 16;
    obj.blurRadius = defaults.blurRadius > 0 ? defaults.blurRadius : 16;
    obj.start = start;
    obj.end = start;
    obj.rect = QRectF(start, QSizeF(0.0, 0.0));
    obj.textWrapWidth = 0.0;
    return obj;
}

QRect physicalRegionForLogicalRect(const QRectF &logicalRect, qreal scaleX, qreal scaleY, const QSize &pixelSize)
{
    const qreal sx = scaleX > 0.0 ? scaleX : 1.0;
    const qreal sy = scaleY > 0.0 ? scaleY : 1.0;
    const QRectF r = logicalRect.normalized();
    const int x0 = qBound(0, static_cast<int>(std::floor(r.left() * sx)), pixelSize.width());
    const int y0 = qBound(0, static_cast<int>(std::floor(r.top() * sy)), pixelSize.height());
    const int x1 = qBound(0, static_cast<int>(std::ceil(r.right() * sx)), pixelSize.width());
    const int y1 = qBound(0, static_cast<int>(std::ceil(r.bottom() * sy)), pixelSize.height());
    if (x1 <= x0 || y1 <= y0)
        return QRect();
    return QRect(x0, y0, x1 - x0, y1 - y0);
}

} // namespace qtshot
