#include "platform/win/WinScreenService.h"

#include "platform/win/DpiMapper.h"
#include "platform/win/WinDisplayEnum.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QScreen>
#include <QTimer>

#include <utility>

#include <windows.h>

namespace qtshot {
namespace {

QString monitorLabel(const MonitorInfo &monitor)
{
    if (!monitor.displayName.isEmpty())
        return monitor.displayName;
    if (!monitor.id.isEmpty())
        return monitor.id;
    return QStringLiteral("未知显示器");
}

const MonitorInfo *findMonitorById(const QVector<MonitorInfo> &list, const QString &id)
{
    for (const MonitorInfo &monitor : list) {
        if (monitor.id == id)
            return &monitor;
    }
    return nullptr;
}

} // namespace

WinScreenService::WinScreenService(QObject *parent)
    : WinScreenService(std::make_unique<WinCaptureBackend>(), parent)
{
}

WinScreenService::WinScreenService(std::unique_ptr<ICaptureBackend> backend, QObject *parent)
    : QObject(parent), m_backend(backend ? std::move(backend) : std::make_unique<WinCaptureBackend>())
{
    m_monitors = winplatform::enumerateMonitors();

    if (QCoreApplication::instance()) {
        QCoreApplication::instance()->installNativeEventFilter(this);
        m_filterInstalled = true;
    }

    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        m_addedConnection = connect(app, &QGuiApplication::screenAdded, this,
                                    [this](QScreen *screen) {
                                        connectScreen(screen);
                                        scheduleRefresh();
                                    });
        m_removedConnection = connect(app, &QGuiApplication::screenRemoved, this,
                                      [this](QScreen *) { scheduleRefresh(); });
        m_primaryConnection = connect(app, &QGuiApplication::primaryScreenChanged, this,
                                      [this](QScreen *) { scheduleRefresh(); });
        const QList<QScreen *> screens = QGuiApplication::screens();
        for (QScreen *screen : screens)
            connectScreen(screen);
    }
}

WinScreenService::~WinScreenService()
{
    if (m_filterInstalled) {
        if (QCoreApplication::instance())
            QCoreApplication::instance()->removeNativeEventFilter(this);
        m_filterInstalled = false;
    }
}

void WinScreenService::connectScreen(QScreen *screen)
{
    if (!screen)
        return;
    auto queue = [this]() { scheduleRefresh(); };
    m_screenConnections
        << connect(screen, &QScreen::geometryChanged, this, queue)
        << connect(screen, &QScreen::logicalDotsPerInchChanged, this, queue)
        << connect(screen, &QScreen::physicalDotsPerInchChanged, this, queue)
        << connect(screen, &QScreen::virtualGeometryChanged, this, queue);
}

void WinScreenService::scheduleRefresh()
{
    if (m_refreshQueued)
        return;
    m_refreshQueued = true;
    // Coalesce bursts of DPI / geometry signals into one re-enumeration.
    QTimer::singleShot(0, this, [this]() {
        m_refreshQueued = false;
        refresh();
    });
}

QVector<MonitorInfo> WinScreenService::monitors() const
{
    return m_monitors;
}

MonitorInfo WinScreenService::monitorForPoint(const QPointF &globalLogical, bool *ok) const
{
    if (ok)
        *ok = false;
    for (const MonitorInfo &monitor : m_monitors) {
        if (monitor.logicalGeometry.contains(globalLogical)) {
            if (ok)
                *ok = true;
            return monitor;
        }
    }
    return MonitorInfo();
}

void WinScreenService::refresh()
{
    QVector<MonitorInfo> updated = winplatform::enumerateMonitors();
    if (winplatform::sameMonitorList(m_monitors, updated))
        return;
    m_monitors = std::move(updated);
    emit screensChanged();
}

bool WinScreenService::nativeEventFilter(const QByteArray &eventType, void *message,
                                         qintptr *result)
{
    Q_UNUSED(result);
    if (eventType != QByteArrayLiteral("windows_generic_MSG")
        && eventType != QByteArrayLiteral("windows_dispatcher_MSG")) {
        return false;
    }
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg && (msg->message == WM_DISPLAYCHANGE || msg->message == WM_DPICHANGED))
        scheduleRefresh();
    return false;
}

bool WinScreenService::captureMonitor(const MonitorInfo &monitor, FrozenFrame *frame, QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();

    if (!frame) {
        *err = QStringLiteral("内部错误：未提供截图结果缓冲区。");
        return false;
    }
    // Never leave a previous frame behind on failure.
    *frame = FrozenFrame();

    if (!m_backend) {
        *err = QStringLiteral("屏幕截取失败：未配置截图后端。");
        return false;
    }

    const MonitorInfo *target = findMonitorById(m_monitors, monitor.id);
    if (!target) {
        // The display list may have changed before the change notification was
        // processed; re-enumerate silently so a fresh target is still usable.
        m_monitors = winplatform::enumerateMonitors();
        target = findMonitorById(m_monitors, monitor.id);
    }
    if (!target) {
        const QString name = monitor.id.isEmpty() ? QStringLiteral("未知显示器")
                                                   : QStringLiteral("“%1”").arg(monitor.id);
        *err = QStringLiteral("截取失败：目标显示器%1已断开或不存在，请刷新后重试。").arg(name);
        return false;
    }
    if (target->physicalRect.isEmpty() || target->physicalRect.width() <= 0
        || target->physicalRect.height() <= 0) {
        *err = QStringLiteral("截取失败：显示器“%1”的物理尺寸无效。").arg(monitorLabel(*target));
        return false;
    }

    QImage pixels;
    QString backendError;
    const bool captured = m_backend->capture(target->physicalRect, &pixels, &backendError);
    if (!captured) {
        const QString detail = backendError.trimmed().isEmpty()
                                   ? QStringLiteral("未知的截取错误。")
                                   : backendError.trimmed();
        *err = QStringLiteral("截取显示器“%1”失败：%2").arg(monitorLabel(*target), detail);
        return false;
    }
    if (pixels.isNull() || pixels.width() != target->physicalRect.width()
        || pixels.height() != target->physicalRect.height()) {
        *err = QStringLiteral("截取显示器“%1”失败：返回的图像尺寸（%2×%3）与目标显示器物理尺寸（%4×%5）不一致。")
                   .arg(monitorLabel(*target))
                   .arg(pixels.isNull() ? 0 : pixels.width())
                   .arg(pixels.isNull() ? 0 : pixels.height())
                   .arg(target->physicalRect.width())
                   .arg(target->physicalRect.height());
        return false;
    }
    if (pixels.format() != QImage::Format_RGB32) {
        QImage converted = pixels.convertToFormat(QImage::Format_RGB32);
        if (converted.isNull() || converted.size() != pixels.size()) {
            *err = QStringLiteral("截取显示器“%1”失败：无法将图像转换为不透明的 RGB32 格式。")
                       .arg(monitorLabel(*target));
            return false;
        }
        pixels = converted;
    }
    pixels.setDevicePixelRatio(1.0);

    frame->pixels = pixels;
    frame->logicalGeometry = target->logicalGeometry;
    frame->scaleX = target->scaleX;
    frame->scaleY = target->scaleY;
    frame->monitorId = target->id;
    err->clear();
    return true;
}

} // namespace qtshot
