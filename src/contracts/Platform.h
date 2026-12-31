#pragma once

#include "Types.h"

namespace qtshot {

// Abstract platform boundaries. Concrete Windows classes implement these and own
// their QObject signals (WinScreenService::screensChanged, GlobalHotkeyService::activated).
class IScreenService {
public:
    virtual ~IScreenService() = default;
    virtual QVector<MonitorInfo> monitors() const = 0;
    virtual MonitorInfo monitorForPoint(const QPointF &globalLogical, bool *ok = nullptr) const = 0;
    virtual bool captureMonitor(const MonitorInfo &monitor, FrozenFrame *frame, QString *error) = 0;
};

class IWindowEnumerator {
public:
    virtual ~IWindowEnumerator() = default;
    // Returns eligible top-level windows at globalLogical that intersect targetMonitorId,
    // ordered from topmost to bottommost in Z order. Empty when no candidate exists.
    virtual QVector<WindowCandidate> candidatesAt(const QPointF &globalLogical,
                                                  const QString &targetMonitorId) const = 0;
};

class IClipboardService {
public:
    virtual ~IClipboardService() = default;
    virtual bool hasImage() const = 0;
    virtual bool readImage(QImage *out, QString *error) = 0;
    virtual bool writeImage(const QImage &image, QString *error) = 0;
};

class IGlobalHotkeyService {
public:
    virtual ~IGlobalHotkeyService() = default;
    // All-or-nothing rebind: on failure, previously registered shortcuts stay active.
    virtual bool setHotkeys(const QKeySequence &screenshot,
                            const QKeySequence &pinClipboard,
                            const QKeySequence &restoreLastPin,
                            QString *error) = 0;
    virtual void setSuspended(bool suspended) = 0;
    virtual bool isSuspended() const = 0;
};

class IAutoStartService {
public:
    virtual ~IAutoStartService() = default;
    virtual bool setEnabled(bool enabled, QString *error) = 0;
    virtual bool isEnabled(QString *error = nullptr) const = 0;
};

} // namespace qtshot
