#pragma once

#include "contracts/Platform.h"
#include "platform/win/WinCaptureBackend.h"

#include <QAbstractNativeEventFilter>
#include <QMetaObject>
#include <QObject>
#include <QVector>

#include <memory>

class QScreen;

namespace qtshot {

// Windows implementation of IScreenService.
//
// monitors() returns Qt logical geometry (QScreen::geometry()) paired with the
// native physical rectangle and scale = physical / logical for every monitor.
// The list is cached; refresh() re-enumerates and emits screensChanged() when
// anything changed. refresh() is also scheduled automatically from Qt screen
// signals and from WM_DISPLAYCHANGE / WM_DPICHANGED native events, so the
// signal is delivered on the GUI thread's event loop.
//
// captureMonitor() re-validates the target monitor, captures ONLY that
// monitor's physical rectangle through the capture backend and fills a fresh
// FrozenFrame (pixels, logicalGeometry, scale, monitorId). On failure it leaves
// *frame empty (never a stale frame) and writes a Chinese error.
//
// Must be created on the GUI thread after QGuiApplication exists.
class WinScreenService final : public QObject,
                               public QAbstractNativeEventFilter,
                               public IScreenService {
    Q_OBJECT
public:
    explicit WinScreenService(QObject *parent = nullptr);
    // Test / replaceable-backend seam; takes ownership of `backend`.
    explicit WinScreenService(std::unique_ptr<ICaptureBackend> backend, QObject *parent = nullptr);
    ~WinScreenService() override;

    QVector<MonitorInfo> monitors() const override;
    MonitorInfo monitorForPoint(const QPointF &globalLogical, bool *ok = nullptr) const override;
    bool captureMonitor(const MonitorInfo &monitor, FrozenFrame *frame, QString *error) override;

    // Re-enumerates monitors; emits screensChanged() only when the monitor list
    // actually changed. Safe to call at any time on the GUI thread.
    void refresh();

    // QAbstractNativeEventFilter: watches WM_DISPLAYCHANGE / WM_DPICHANGED.
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void screensChanged();

private:
    void scheduleRefresh();
    void connectScreen(QScreen *screen);

    std::unique_ptr<ICaptureBackend> m_backend;
    QVector<MonitorInfo> m_monitors;
    QVector<QMetaObject::Connection> m_screenConnections;
    QMetaObject::Connection m_addedConnection;
    QMetaObject::Connection m_removedConnection;
    QMetaObject::Connection m_primaryConnection;
    bool m_filterInstalled = false;
    bool m_refreshQueued = false;
};

} // namespace qtshot
