#include "platform/win/DpiMapper.h"

namespace qtshot::dpi {
namespace {

inline qreal validScale(qreal scale)
{
    return scale > 0.0 ? scale : 1.0;
}

} // namespace

void computeScales(const QRect &physicalRect, const QRectF &logicalGeometry,
                   qreal *scaleX, qreal *scaleY)
{
    const qreal sx = (physicalRect.width() > 0 && logicalGeometry.width() > 0.0)
                         ? static_cast<qreal>(physicalRect.width()) / logicalGeometry.width()
                         : 1.0;
    const qreal sy = (physicalRect.height() > 0 && logicalGeometry.height() > 0.0)
                         ? static_cast<qreal>(physicalRect.height()) / logicalGeometry.height()
                         : 1.0;
    if (scaleX)
        *scaleX = sx;
    if (scaleY)
        *scaleY = sy;
}

QPointF physicalPointToGlobalLogical(const QPointF &physicalPoint, const MonitorInfo &monitor)
{
    const qreal sx = validScale(monitor.scaleX);
    const qreal sy = validScale(monitor.scaleY);
    return QPointF(monitor.logicalGeometry.x()
                       + (physicalPoint.x() - monitor.physicalRect.x()) / sx,
                   monitor.logicalGeometry.y()
                       + (physicalPoint.y() - monitor.physicalRect.y()) / sy);
}

QRectF physicalRectToGlobalLogical(const QRect &physicalRect, const MonitorInfo &monitor)
{
    if (physicalRect.isEmpty())
        return QRectF();
    const QPointF topLeft = physicalPointToGlobalLogical(
        QPointF(physicalRect.x(), physicalRect.y()), monitor);
    const QPointF bottomRight = physicalPointToGlobalLogical(
        QPointF(physicalRect.x() + physicalRect.width(),
                physicalRect.y() + physicalRect.height()),
        monitor);
    return QRectF(topLeft, bottomRight).normalized();
}

QPointF globalLogicalPointToMonitorLocalPixels(const QPointF &globalLogical,
                                               const MonitorInfo &monitor)
{
    const qreal sx = validScale(monitor.scaleX);
    const qreal sy = validScale(monitor.scaleY);
    return QPointF((globalLogical.x() - monitor.logicalGeometry.x()) * sx,
                   (globalLogical.y() - monitor.logicalGeometry.y()) * sy);
}

QRectF globalLogicalRectToMonitorLocalPixels(const QRectF &globalLogical,
                                             const MonitorInfo &monitor)
{
    if (globalLogical.isEmpty())
        return QRectF();
    const QPointF topLeft = globalLogicalPointToMonitorLocalPixels(globalLogical.topLeft(), monitor);
    const QPointF bottomRight = globalLogicalPointToMonitorLocalPixels(
        globalLogical.bottomRight(), monitor);
    return QRectF(topLeft, bottomRight).normalized();
}

QRect monitorLocalPixelsToVirtualPhysical(const QRect &localPixels, const MonitorInfo &monitor)
{
    if (localPixels.isEmpty())
        return QRect();
    return QRect(monitor.physicalRect.x() + localPixels.x(),
                 monitor.physicalRect.y() + localPixels.y(),
                 localPixels.width(), localPixels.height());
}

QRectF intersectWithMonitorLogical(const QRectF &globalLogical, const MonitorInfo &monitor)
{
    const QRectF clipped = globalLogical.intersected(monitor.logicalGeometry);
    if (clipped.width() <= 0.0 || clipped.height() <= 0.0)
        return QRectF();
    return clipped;
}

QRectF windowPhysicalRectToTargetLogical(const QRect &windowPhysical,
                                         const MonitorInfo &targetMonitor)
{
    return intersectWithMonitorLogical(physicalRectToGlobalLogical(windowPhysical, targetMonitor),
                                       targetMonitor);
}

} // namespace qtshot::dpi
