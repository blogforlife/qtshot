#pragma once

#include "contracts/Platform.h"

namespace qtshot {

// Enumerates eligible top-level windows at a global logical point on the target
// monitor, topmost first (EnumWindows Z order).
//
// Filters: invisible, minimized (IsIconic), DWM-cloaked, empty/whitespace
// title, and any window owned by this process. Bounds come from
// DWMWA_EXTENDED_FRAME_BOUNDS (fallback GetWindowRect), are mapped from native
// physical pixels to the target monitor's global logical coordinates and are
// clipped to the target monitor's logical rectangle.
//
// targetMonitorId empty means "the monitor containing globalLogical". An
// unknown monitor id yields an empty list (no guessing). This class does not
// use UI Automation or element-level hit testing.
//
// Must be called on the GUI thread after QGuiApplication exists.
class WinWindowEnumerator final : public IWindowEnumerator {
public:
    WinWindowEnumerator() = default;
    ~WinWindowEnumerator() override = default;

    QVector<WindowCandidate> candidatesAt(const QPointF &globalLogical,
                                          const QString &targetMonitorId) const override;
};

} // namespace qtshot
