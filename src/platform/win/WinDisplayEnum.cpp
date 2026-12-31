#include "platform/win/WinDisplayEnum.h"

#include "platform/win/DpiMapper.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QString>

#include <algorithm>

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace qtshot::winplatform {
namespace {

#ifdef Q_OS_WIN
struct NativeMonitor {
    QString deviceName;
    QRect physicalRect;
};

BOOL CALLBACK enumMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM lparam)
{
    auto *list = reinterpret_cast<QVector<NativeMonitor> *>(lparam);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        NativeMonitor entry;
        entry.deviceName = QString::fromWCharArray(info.szDevice);
        const RECT &r = info.rcMonitor;
        entry.physicalRect = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
        list->append(entry);
    }
    return TRUE;
}

QVector<NativeMonitor> enumerateNativeMonitors()
{
    QVector<NativeMonitor> monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, enumMonitorProc,
                             reinterpret_cast<LPARAM>(&monitors))) {
        monitors.clear();
    }
    return monitors;
}
#endif

// Physical-pixel rectangle derived from a logical Qt geometry. Only used when
// the native Win32 rectangle is unavailable (non-Windows QPA platforms such as
// "offscreen") or cannot be paired with a QScreen.
QRect fallbackPhysicalRect(const QRect &logical, qreal dpr)
{
    const qreal safe = dpr > 0.0 ? dpr : 1.0;
    const int left = qRound(logical.x() * safe);
    const int top = qRound(logical.y() * safe);
    const int right = qRound((logical.x() + logical.width()) * safe);
    const int bottom = qRound((logical.y() + logical.height()) * safe);
    return QRect(left, top, right - left, bottom - top);
}

bool idLess(const MonitorInfo &a, const MonitorInfo &b)
{
    const int byId = QString::compare(a.id, b.id, Qt::CaseInsensitive);
    if (byId != 0)
        return byId < 0;
    if (a.id != b.id)
        return a.id < b.id;
    if (a.physicalRect.x() != b.physicalRect.x())
        return a.physicalRect.x() < b.physicalRect.x();
    if (a.physicalRect.y() != b.physicalRect.y())
        return a.physicalRect.y() < b.physicalRect.y();
    if (a.physicalRect.width() != b.physicalRect.width())
        return a.physicalRect.width() < b.physicalRect.width();
    return a.physicalRect.height() < b.physicalRect.height();
}

} // namespace

QVector<MonitorInfo> enumerateMonitors()
{
    QVector<MonitorInfo> result;
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        return result;
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty())
        return result;

    QVector<NativeMonitor> native;
#ifdef Q_OS_WIN
    // Only ask Win32 for physical rectangles when Qt is actually driving the
    // Windows desktop. Under the "offscreen"/"minimal" test platforms there is
    // no meaningful pairing and the Qt-derived rectangles are used instead.
    const bool onWindowsQpa = QGuiApplication::platformName().startsWith(QLatin1String("windows"));
    if (onWindowsQpa)
        native = enumerateNativeMonitors();
#endif
    QVector<bool> used(native.size(), false);

    QScreen *primaryScreen = QGuiApplication::primaryScreen();
    const QList<QScreen *> allScreens = screens;
    for (int i = 0; i < allScreens.size(); ++i) {
        QScreen *screen = allScreens.at(i);
        const QRect logical = screen->geometry();
        const QRect fallback = fallbackPhysicalRect(logical, screen->devicePixelRatio());

        MonitorInfo info;
        QString name = screen->name();
        if (name.isEmpty())
            name = QStringLiteral("screen-%1").arg(i + 1);
        info.id = name;
        info.displayName = name;
        info.logicalGeometry = QRectF(logical);
        info.physicalRect = fallback;
        info.primary = (screen == primaryScreen);

        int matched = -1;
        // 1) Pair by display device name (e.g. "\\.\DISPLAY1"), case-insensitive.
        for (int n = 0; n < native.size(); ++n) {
            if (!used.at(n) && QString::compare(native.at(n).deviceName, info.id,
                                                Qt::CaseInsensitive) == 0) {
                matched = n;
                break;
            }
        }
        // 2) Fallback: best overlap with the Qt-derived physical rectangle.
        if (matched < 0 && !native.isEmpty()) {
            qint64 bestArea = 0;
            for (int n = 0; n < native.size(); ++n) {
                if (used.at(n) || native.at(n).physicalRect.isEmpty())
                    continue;
                const QRect overlap = native.at(n).physicalRect.intersected(fallback);
                const qint64 area = qint64(overlap.width()) * overlap.height();
                if (area > bestArea) {
                    bestArea = area;
                    matched = n;
                }
            }
        }
        if (matched >= 0) {
            used[matched] = true;
            info.physicalRect = native.at(matched).physicalRect;
        }

        dpi::computeScales(info.physicalRect, info.logicalGeometry, &info.scaleX, &info.scaleY);
        result.append(info);
    }

    // Stable order independent of EnumDisplayMonitors callback order.
    std::sort(result.begin(), result.end(), idLess);
    return result;
}

bool sameMonitorList(const QVector<MonitorInfo> &a, const QVector<MonitorInfo> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const MonitorInfo &x = a.at(i);
        const MonitorInfo &y = b.at(i);
        if (x.id != y.id || x.displayName != y.displayName
            || x.logicalGeometry != y.logicalGeometry
            || x.physicalRect != y.physicalRect
            || x.scaleX != y.scaleX || x.scaleY != y.scaleY
            || x.primary != y.primary) {
            return false;
        }
    }
    return true;
}

} // namespace qtshot::winplatform
