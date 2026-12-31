#include "platform/win/WinWindowEnumerator.h"

#include "platform/win/DpiMapper.h"
#include "platform/win/WinDisplayEnum.h"

#include <QCoreApplication>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QVector>

#include <string>

#include <windows.h>
#include <dwmapi.h>

namespace qtshot {
namespace {

struct WindowEnumContext {
    QPointF point;
    MonitorInfo targetMonitor;
    DWORD ownProcessId = 0;
    QVector<WindowCandidate> candidates;
};

BOOL CALLBACK enumWindowProc(HWND hwnd, LPARAM lparam)
{
    auto *context = reinterpret_cast<WindowEnumContext *>(lparam);
    if (!context)
        return TRUE;

    // Top-level enumeration is guaranteed by EnumWindows; keep the callback
    // single-purpose: filter and convert each window to target-monitor logical
    // coordinates. Because EnumWindows walks the Z order top -> bottom, the
    // order in which candidates are appended is the desired stacking order.

    if (!IsWindowVisible(hwnd))
        return TRUE;
    if (IsIconic(hwnd)) // minimized
        return TRUE;

    // Exclude windows belonging to this process (the overlay itself, etc.).
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    if (processId == context->ownProcessId)
        return TRUE;

    // Cloaked windows: UWP apps suspended in the background, windows on other
    // virtual desktops, and DWM-cloaked windows all report a non-zero value.
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))
        && cloaked != 0) {
        return TRUE;
    }

    // A non-empty title is required.
    const int titleLength = GetWindowTextLengthW(hwnd);
    if (titleLength <= 0)
        return TRUE;
    std::wstring titleBuffer(static_cast<size_t>(titleLength) + 1, L'\0');
    const int titleCopied = GetWindowTextW(hwnd, titleBuffer.data(), titleLength + 1);
    if (titleCopied <= 0)
        return TRUE;
    const QString title = QString::fromWCharArray(titleBuffer.data(), titleCopied).trimmed();
    if (title.isEmpty())
        return TRUE;

    // Extended frame bounds exclude the invisible DWM resize borders and give
    // the visible window rectangle. Fall back to GetWindowRect if DWM cannot
    // answer (e.g. DWM composition disabled).
    RECT bounds{};
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds));
    if (FAILED(hr)) {
        ::SetLastError(ERROR_SUCCESS);
        if (!GetWindowRect(hwnd, &bounds))
            return TRUE;
    }
    if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
        return TRUE;
    const QRect physicalBounds(bounds.left, bounds.top, bounds.right - bounds.left,
                               bounds.bottom - bounds.top);

    // Map physical -> global logical using the TARGET monitor's mapping, then
    // clip to the target monitor's logical rectangle. This makes coordinates
    // directly comparable with points in that monitor's overlay.
    const QRectF logicalBounds =
        dpi::windowPhysicalRectToTargetLogical(physicalBounds, context->targetMonitor);
    if (logicalBounds.isEmpty())
        return TRUE;
    if (!logicalBounds.contains(context->point))
        return TRUE;

    WindowCandidate candidate;
    candidate.hwnd = reinterpret_cast<quintptr>(hwnd);
    candidate.title = title;
    candidate.logicalGeometry = logicalBounds;
    context->candidates.append(candidate);
    return TRUE;
}

} // namespace

QVector<WindowCandidate> WinWindowEnumerator::candidatesAt(const QPointF &globalLogical,
                                                           const QString &targetMonitorId) const
{
    QVector<WindowCandidate> result;
    if (!QCoreApplication::instance())
        return result;

    const QVector<MonitorInfo> monitors = winplatform::enumerateMonitors();
    const MonitorInfo *target = nullptr;
    if (targetMonitorId.isEmpty()) {
        // Empty id means "the monitor containing the point".
        for (const MonitorInfo &monitor : monitors) {
            if (monitor.logicalGeometry.contains(globalLogical)) {
                target = &monitor;
                break;
            }
        }
    } else {
        for (const MonitorInfo &monitor : monitors) {
            if (monitor.id == targetMonitorId) {
                target = &monitor;
                break;
            }
        }
    }
    if (!target)
        return result;
    if (target->scaleX <= 0.0 || target->scaleY <= 0.0)
        return result;
    if (!target->logicalGeometry.contains(globalLogical))
        return result;

    WindowEnumContext context;
    context.point = globalLogical;
    context.targetMonitor = *target;
    context.ownProcessId = GetCurrentProcessId();
    EnumWindows(enumWindowProc, reinterpret_cast<LPARAM>(&context));
    return context.candidates;
}

} // namespace qtshot
