#pragma once

// Test doubles for Agent B's offscreen state-machine tests. They implement only the
// frozen contracts in src/contracts; no real screen, clipboard, file or pin is touched.

#include "contracts/Canvas.h"
#include "contracts/Pin.h"
#include "contracts/Platform.h"
#include "contracts/Types.h"

#include <QImage>
#include <QList>
#include <QString>
#include <QVector>

namespace qtshot::btest {

inline QImage makeTestFrameImage(int width, int height)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::black);
    for (int y = 0; y < height; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const int r = (x * 255) / qMax(1, width - 1);
            const int g = (y * 255) / qMax(1, height - 1);
            const int b = ((x + y) % 64) * 3;
            line[x] = qRgba(r, g, b, 255);
        }
    }
    return image;
}

inline MonitorInfo makeTestMonitor(const QRectF &logical = QRectF(0, 0, 640, 480),
                                   qreal scaleX = 1.0, qreal scaleY = 1.0)
{
    MonitorInfo m;
    m.id = QStringLiteral("MON-B-TEST");
    m.displayName = QStringLiteral("模拟显示器");
    m.logicalGeometry = logical;
    m.scaleX = scaleX;
    m.scaleY = scaleY;
    m.physicalRect = QRect(0, 0, qRound(logical.width() * scaleX),
                           qRound(logical.height() * scaleY));
    m.primary = true;
    return m;
}

class FakeHotkeys final : public IGlobalHotkeyService {
public:
    bool suspended = false;
    QList<bool> suspendCalls;

    bool setHotkeys(const QKeySequence &, const QKeySequence &, const QKeySequence &,
                    QString *) override
    {
        return true;
    }
    void setSuspended(bool value) override
    {
        suspended = value;
        suspendCalls.append(value);
    }
    bool isSuspended() const override { return suspended; }
};

class FakeScreens final : public IScreenService {
public:
    MonitorInfo monitor = makeTestMonitor();
    QImage image;
    bool captureResult = true;
    QString captureError = QStringLiteral("模拟捕获失败");
    bool pointOk = true;
    int captureCalls = 0;
    mutable int monitorForPointCalls = 0;

    FakeScreens()
    {
        image = makeTestFrameImage(640, 480);
    }

    QVector<MonitorInfo> monitors() const override { return {monitor}; }

    MonitorInfo monitorForPoint(const QPointF &, bool *ok) const override
    {
        ++monitorForPointCalls;
        if (ok)
            *ok = pointOk;
        return monitor;
    }

    bool captureMonitor(const MonitorInfo &, FrozenFrame *frame, QString *error) override
    {
        ++captureCalls;
        if (!captureResult) {
            if (error)
                *error = captureError;
            return false;
        }
        if (frame) {
            frame->pixels = image;
            frame->logicalGeometry = monitor.logicalGeometry;
            frame->scaleX = monitor.scaleX;
            frame->scaleY = monitor.scaleY;
            frame->monitorId = monitor.id;
        }
        return true;
    }
};

class FakeWindows final : public IWindowEnumerator {
public:
    QVector<WindowCandidate> candidates;
    mutable QString lastMonitorId;
    mutable QPointF lastPointer;
    mutable int calls = 0;

    QVector<WindowCandidate> candidatesAt(const QPointF &globalLogical,
                                          const QString &targetMonitorId) const override
    {
        ++calls;
        lastPointer = globalLogical;
        lastMonitorId = targetMonitorId;
        return candidates;
    }
};

class FakePins final : public IPinService {
public:
    bool result = true;
    QString error = QStringLiteral("已达到 50 张活动贴图上限");
    int createCalls = 0;
    QVector<PinCreateRequest> requests;

    bool createPin(const PinCreateRequest &request, QString *errorOut) override
    {
        ++createCalls;
        requests.append(request);
        if (!result) {
            if (errorOut)
                *errorOut = error;
            return false;
        }
        return true;
    }
    bool createPinFromClipboard(const QPointF &, QString *) override { return false; }
    bool restoreLastClosed(QString *) override { return false; }
    bool canRestore() const override { return false; }
    int activeCount() const override { return result ? createCalls : 0; }
    int historyCount() const override { return 0; }
    void clearHistory() override {}
    void prepareForShutdown() override {}
    void restoreAtStartup() override {}
};

class FakeClipboard final : public IClipboardService {
public:
    QImage stored;
    bool has = false;
    int writes = 0;
    int reads = 0;

    bool hasImage() const override { return has; }
    bool readImage(QImage *out, QString *) override
    {
        ++reads;
        if (!has || !out)
            return false;
        *out = stored;
        return true;
    }
    bool writeImage(const QImage &image, QString *) override
    {
        ++writes;
        stored = image;
        has = !image.isNull();
        return has;
    }
};

} // namespace qtshot::btest
