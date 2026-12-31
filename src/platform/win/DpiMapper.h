#pragma once

#include "contracts/Types.h"

namespace qtshot::dpi {

// Single source of truth for logical <-> physical conversions on one monitor.
//
// Qt logical coordinates are per-monitor: a monitor's logical origin does not
// have to equal physicalOrigin / scale (mixed-DPI virtual desktops). All helpers
// therefore anchor on the monitor's own logicalGeometry / physicalRect/scale.

// scale = physical / logical (1.0 when either extent is empty).
void computeScales(const QRect &physicalRect, const QRectF &logicalGeometry,
                   qreal *scaleX, qreal *scaleY);

// Native physical virtual-screen point on `monitor` -> global Qt logical point.
QPointF physicalPointToGlobalLogical(const QPointF &physicalPoint, const MonitorInfo &monitor);

// Native physical virtual-screen rect (e.g. DWMWA_EXTENDED_FRAME_BOUNDS) ->
// global Qt logical rect (NOT clipped to the monitor).
QRectF physicalRectToGlobalLogical(const QRect &physicalRect, const MonitorInfo &monitor);

// Global Qt logical point/rect -> physical pixels local to `monitor`
// (origin 0,0 = monitor top-left; NOT clamped to the monitor).
QPointF globalLogicalPointToMonitorLocalPixels(const QPointF &globalLogical,
                                               const MonitorInfo &monitor);
QRectF globalLogicalRectToMonitorLocalPixels(const QRectF &globalLogical,
                                             const MonitorInfo &monitor);

// Physical pixels local to `monitor` -> virtual-screen physical coordinates.
QRect monitorLocalPixelsToVirtualPhysical(const QRect &localPixels, const MonitorInfo &monitor);

// Intersects a global logical rect with the monitor's logical geometry; returns
// an empty rect when there is no intersection.
QRectF intersectWithMonitorLogical(const QRectF &globalLogical, const MonitorInfo &monitor);

// Maps a top-level window's native physical bounds into `target`'s global
// logical space and clips to the target monitor. Empty when the window has no
// area on the target monitor.
QRectF windowPhysicalRectToTargetLogical(const QRect &windowPhysical,
                                         const MonitorInfo &targetMonitor);

} // namespace qtshot::dpi
