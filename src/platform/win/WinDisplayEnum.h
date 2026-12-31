#pragma once

#include "contracts/Types.h"

namespace qtshot::winplatform {

// Enumerates monitors visible to Qt, pairing QScreen logical geometry with the
// Win32 physical rectangle (EnumDisplayMonitors / MONITORINFOEX). On non-Windows
// QPA platforms (e.g. offscreen tests) the Win32 data is skipped and physical
// rects are derived from QScreen::geometry() * devicePixelRatio.
//
// The result is sorted by a natural ordering of monitor ids, so its order does
// not depend on EnumDisplayMonitors callback order. Returns empty when no
// QGuiApplication exists.
QVector<MonitorInfo> enumerateMonitors();

// Exact field-by-field comparison used to decide whether screensChanged()
// should be emitted.
bool sameMonitorList(const QVector<MonitorInfo> &a, const QVector<MonitorInfo> &b);

} // namespace qtshot::winplatform
