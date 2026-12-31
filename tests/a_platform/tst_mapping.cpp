// Pure-logic tests for Agent A (Platform):
//  - DpiMapper physical <-> logical conversions (mixed-DPI, negative origins)
//  - WinCaptureBackend error classification
//  - AutoStartService static command/registry helpers
//  - ClipboardService::pixelsEqual
// No real desktop, registry or clipboard access is needed here.

#include "platform/win/AutoStartService.h"
#include "platform/win/ClipboardService.h"
#include "platform/win/DpiMapper.h"
#include "platform/win/WinCaptureBackend.h"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QTest>
#include <QtMath>

#include <windows.h>

using namespace qtshot;

namespace {

// 100% primary: logical (0,0,1920,1080), physical (0,0,1920,1080).
MonitorInfo primaryMonitor()
{
    MonitorInfo m;
    m.id = QStringLiteral("monitor-primary");
    m.displayName = QStringLiteral("PRIMARY");
    m.logicalGeometry = QRectF(0, 0, 1920, 1080);
    m.physicalRect = QRect(0, 0, 1920, 1080);
    m.scaleX = 1.0;
    m.scaleY = 1.0;
    m.primary = true;
    return m;
}

// 200% monitor to the right: logical (1920,0,1280,720), physical (1920,0,2560,1440).
MonitorInfo rightMonitor()
{
    MonitorInfo m;
    m.id = QStringLiteral("monitor-right");
    m.displayName = QStringLiteral("RIGHT");
    m.logicalGeometry = QRectF(1920, 0, 1280, 720);
    m.physicalRect = QRect(1920, 0, 2560, 1440);
    m.scaleX = 2.0;
    m.scaleY = 2.0;
    return m;
}

// 200% monitor to the left (negative physical AND logical origins).
MonitorInfo leftMonitor()
{
    MonitorInfo m;
    m.id = QStringLiteral("monitor-left");
    m.displayName = QStringLiteral("LEFT");
    m.logicalGeometry = QRectF(-1280, 0, 1280, 720);
    m.physicalRect = QRect(-2560, 0, 2560, 1440);
    m.scaleX = 2.0;
    m.scaleY = 2.0;
    return m;
}

// 150% monitor.
MonitorInfo fractionalMonitor()
{
    MonitorInfo m;
    m.id = QStringLiteral("monitor-150");
    m.displayName = QStringLiteral("FRACTIONAL");
    m.logicalGeometry = QRectF(0, 0, 1920, 1080);
    m.physicalRect = QRect(0, 0, 2880, 1620);
    m.scaleX = 1.5;
    m.scaleY = 1.5;
    return m;
}

} // namespace

class DpiMapperTest : public QObject {
    Q_OBJECT
private slots:
    void computeScales_data();
    void computeScales();
    void identityOnPrimary();
    void rightMonitorAt200();
    void leftMonitorWithNegativeOrigins();
    void roundTripPoints();
    void globalToLocalPixelsDoesNotClamp();
    void localPixelsToVirtualPhysical();
    void physicalRectToGlobalLogical();
    void intersectWithMonitorLogical();
    void windowRectToTargetLogical();
    void fractional150Percent();
};

void DpiMapperTest::computeScales_data()
{
    QTest::addColumn<QRect>("physical");
    QTest::addColumn<QRectF>("logical");
    QTest::addColumn<qreal>("scaleX");
    QTest::addColumn<qreal>("scaleY");

    QTest::newRow("100%") << QRect(0, 0, 1920, 1080) << QRectF(0, 0, 1920, 1080) << 1.0 << 1.0;
    QTest::newRow("125%") << QRect(0, 0, 2400, 1350) << QRectF(0, 0, 1920, 1080) << 1.25 << 1.25;
    QTest::newRow("150%") << QRect(0, 0, 2880, 1620) << QRectF(0, 0, 1920, 1080) << 1.5 << 1.5;
    QTest::newRow("200%") << QRect(1920, 0, 2560, 1440) << QRectF(1920, 0, 1280, 720) << 2.0 << 2.0;
    QTest::newRow("250%-negative-origin")
        << QRect(-3840, -100, 3840, 2160) << QRectF(-1536, 0, 1536, 864) << 2.5 << 2.5;
    QTest::newRow("empty-logical") << QRect(0, 0, 1920, 1080) << QRectF() << 1.0 << 1.0;
    QTest::newRow("empty-physical") << QRect() << QRectF(0, 0, 1920, 1080) << 1.0 << 1.0;
}

void DpiMapperTest::computeScales()
{
    QFETCH(QRect, physical);
    QFETCH(QRectF, logical);
    QFETCH(qreal, scaleX);
    QFETCH(qreal, scaleY);
    qreal sx = -1.0;
    qreal sy = -1.0;
    dpi::computeScales(physical, logical, &sx, &sy);
    QCOMPARE(sx, scaleX);
    QCOMPARE(sy, scaleY);
    // Null outputs must be tolerated.
    dpi::computeScales(physical, logical, nullptr, nullptr);
}

void DpiMapperTest::identityOnPrimary()
{
    const MonitorInfo m = primaryMonitor();
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(0, 0), m), QPointF(0, 0));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(960, 540), m), QPointF(960, 540));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(1920, 1080), m), QPointF(1920, 1080));
    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(10, 20, 100, 50), m),
             QRectF(10, 20, 100, 50));
    QCOMPARE(dpi::globalLogicalPointToMonitorLocalPixels(QPointF(10, 20), m),
             QPointF(10, 20));
}

void DpiMapperTest::rightMonitorAt200()
{
    const MonitorInfo m = rightMonitor();
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(1920, 0), m), QPointF(1920, 0));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(4480, 1440), m), QPointF(3200, 720));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(3200, 720), m), QPointF(2560, 360));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(2560, 360), m), QPointF(2240, 180));

    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(1940, 10, 200, 100), m),
             QRectF(1930, 5, 100, 50));
    // Not clipped to the monitor.
    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(1900, 0, 400, 400), m),
             QRectF(1910, 0, 200, 200));
}

void DpiMapperTest::leftMonitorWithNegativeOrigins()
{
    const MonitorInfo m = leftMonitor();
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(-2560, 0), m), QPointF(-1280, 0));
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(-1280, 720), m), QPointF(-640, 360));
    // Physical x=0 is the right edge of the left monitor -> global logical x=0.
    QCOMPARE(dpi::physicalPointToGlobalLogical(QPointF(0, 1440), m), QPointF(0, 720));

    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(-2550, 10, 200, 100), m),
             QRectF(-1275, 5, 100, 50));
    QCOMPARE(dpi::monitorLocalPixelsToVirtualPhysical(QRect(10, 10, 100, 100), m),
             QRect(-2550, 10, 100, 100));
}

void DpiMapperTest::roundTripPoints()
{
    const QVector<MonitorInfo> monitors{primaryMonitor(), rightMonitor(), leftMonitor()};
    for (const MonitorInfo &m : monitors) {
        // Global logical -> monitor-local physical -> virtual physical -> global logical.
        const QPointF logical = m.logicalGeometry.center();
        const QPointF local = dpi::globalLogicalPointToMonitorLocalPixels(logical, m);
        const QPointF physical(local.x() + m.physicalRect.x(), local.y() + m.physicalRect.y());
        const QPointF back = dpi::physicalPointToGlobalLogical(physical, m);
        QVERIFY(qAbs(back.x() - logical.x()) < 1e-9);
        QVERIFY(qAbs(back.y() - logical.y()) < 1e-9);
    }

    // The 200% monitor: global (2000,100) -> local pixels (160,200) -> global.
    const MonitorInfo r = rightMonitor();
    const QPointF local = dpi::globalLogicalPointToMonitorLocalPixels(QPointF(2000, 100), r);
    QCOMPARE(local, QPointF(160, 200));
    QCOMPARE(dpi::physicalPointToGlobalLogical(
                 QPointF(local.x() + r.physicalRect.x(), local.y() + r.physicalRect.y()), r),
             QPointF(2000, 100));
}

void DpiMapperTest::globalToLocalPixelsDoesNotClamp()
{
    const MonitorInfo r = rightMonitor();
    QCOMPARE(dpi::globalLogicalRectToMonitorLocalPixels(QRectF(1930, 10, 100, 50), r),
             QRectF(20, 20, 200, 100));
    // Partially/fully outside: mapped arithmetically, never clamped.
    QCOMPARE(dpi::globalLogicalRectToMonitorLocalPixels(QRectF(1800, 0, 100, 100), r),
             QRectF(-240, 0, 200, 200));
    QCOMPARE(dpi::globalLogicalRectToMonitorLocalPixels(QRectF(0, 0, 100, 100), r),
             QRectF(-3840, 0, 200, 200));
}

void DpiMapperTest::localPixelsToVirtualPhysical()
{
    const MonitorInfo r = rightMonitor();
    QCOMPARE(dpi::monitorLocalPixelsToVirtualPhysical(QRect(20, 10, 200, 100), r),
             QRect(1940, 10, 200, 100));
    QCOMPARE(dpi::monitorLocalPixelsToVirtualPhysical(QRect(0, 0, 2560, 1440), r),
             QRect(1920, 0, 2560, 1440));
}

void DpiMapperTest::physicalRectToGlobalLogical()
{
    const MonitorInfo r = rightMonitor();
    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(2560, 720, 1280, 720), r),
             QRectF(2240, 360, 640, 360));
}

void DpiMapperTest::intersectWithMonitorLogical()
{
    const MonitorInfo r = rightMonitor();
    // Full coverage -> the monitor rect.
    QCOMPARE(dpi::intersectWithMonitorLogical(QRectF(1920, 0, 1280, 720), r),
             QRectF(1920, 0, 1280, 720));
    QCOMPARE(dpi::intersectWithMonitorLogical(QRectF(0, 0, 10000, 10000), r),
             QRectF(1920, 0, 1280, 720));
    // Partial overlap on the left edge.
    QCOMPARE(dpi::intersectWithMonitorLogical(QRectF(1900, 0, 200, 200), r),
             QRectF(1920, 0, 180, 200));
    // Partial overlap on the right/bottom edges.
    QCOMPARE(dpi::intersectWithMonitorLogical(QRectF(3100, 700, 500, 500), r),
             QRectF(3100, 700, 100, 20));

    // No area: wrong monitor, outside, touching edge, zero width.
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(0, 0, 1920, 1080), r).isEmpty());
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(3200, 0, 100, 100), r).isEmpty());
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(3300, 0, 100, 100), r).isEmpty());
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(-100, 0, 100, 100), r).isEmpty());
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(1920, 0, 0, 10), r).isEmpty());
    QVERIFY(dpi::intersectWithMonitorLogical(QRectF(), r).isEmpty());
}

void DpiMapperTest::windowRectToTargetLogical()
{
    const MonitorInfo r = rightMonitor();
    const MonitorInfo p = primaryMonitor();

    // Window fully on the right monitor: physical (2000,100,1280,720) -> logical.
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(2000, 100, 1280, 720), r),
             QRectF(1960, 50, 640, 360));
    // Window crossing from the primary onto the right monitor: clipped at x=1920.
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(1800, 0, 400, 400), r),
             QRectF(1920, 0, 140, 200));
    // Window entirely on the primary monitor -> empty for the right target.
    QVERIFY(dpi::windowPhysicalRectToTargetLogical(QRect(0, 0, 1920, 1080), r).isEmpty());
    // Window fully off-screen to the left.
    QVERIFY(dpi::windowPhysicalRectToTargetLogical(QRect(-500, 0, 100, 100), p).isEmpty());

    // 100% primary: identity inside; clipped at top-left.
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(100, 100, 200, 200), p),
             QRectF(100, 100, 200, 200));
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(-80, -40, 160, 80), p),
             QRectF(0, 0, 80, 40));
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(1800, 1000, 400, 400), p),
             QRectF(1800, 1000, 120, 80));

    // Left (negative origin) monitor.
    const MonitorInfo l = leftMonitor();
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(-2550, 10, 200, 100), l),
             QRectF(-1275, 5, 100, 50));
}

void DpiMapperTest::fractional150Percent()
{
    const MonitorInfo m = fractionalMonitor();
    QCOMPARE(dpi::globalLogicalPointToMonitorLocalPixels(QPointF(100, 50), m),
             QPointF(150, 75));
    QCOMPARE(dpi::globalLogicalPointToMonitorLocalPixels(QPointF(0, 0), m), QPointF(0, 0));
    QCOMPARE(dpi::globalLogicalRectToMonitorLocalPixels(QRectF(100, 50, 200, 100), m),
             QRectF(150, 75, 300, 150));
    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(150, 75, 300, 150), m),
             QRectF(100, 50, 200, 100));
    QCOMPARE(dpi::physicalRectToGlobalLogical(QRect(2700, 1500, 300, 150), m),
             QRectF(1800, 1000, 200, 100));
    QCOMPARE(dpi::intersectWithMonitorLogical(QRectF(1800, 1000, 400, 400), m),
             QRectF(1800, 1000, 120, 80));
    // Physical (2700,1500,400,400) -> logical 1800,1000,266.67,266.67 -> clipped.
    QCOMPARE(dpi::windowPhysicalRectToTargetLogical(QRect(2700, 1500, 400, 400), m),
             QRectF(1800, 1000, 120, 80));
}

class CaptureErrorTest : public QObject {
    Q_OBJECT
private slots:
    void knownWin32Errors();
    void unknownWin32Error();
    void emptyRectIsRejectedWithoutDesktopAccess();
    void nullImageBufferIsRejected();
};

void CaptureErrorTest::knownWin32Errors()
{
    QVERIFY(captureErrorMessageForWin32Error(ERROR_SUCCESS).contains(QStringLiteral("屏幕截取失败")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_SUCCESS).contains(QStringLiteral("系统未返回错误码")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_ACCESS_DENIED).contains(QStringLiteral("拒绝访问")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_INVALID_HANDLE).contains(QStringLiteral("已失效")));
    QCOMPARE(captureErrorMessageForWin32Error(ERROR_NOT_ENOUGH_MEMORY),
             captureErrorMessageForWin32Error(ERROR_OUTOFMEMORY));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_NOT_ENOUGH_MEMORY).contains(QStringLiteral("内存不足")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_INVALID_PARAMETER).contains(QStringLiteral("截图区域无效")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_GEN_FAILURE).contains(QStringLiteral("目标显示器可能已断开")));
    QVERIFY(captureErrorMessageForWin32Error(ERROR_BUSY).contains(QStringLiteral("正忙")));
    // All messages are Chinese user-facing text and never a bare error code.
    QVERIFY(captureErrorMessageForWin32Error(ERROR_ACCESS_DENIED).startsWith(QStringLiteral("屏幕截取失败：")));
}

void CaptureErrorTest::unknownWin32Error()
{
    const QString message = captureErrorMessageForWin32Error(9999);
    QVERIFY(!message.isEmpty());
    QVERIFY(message.contains(QStringLiteral("屏幕截取失败")));
    QVERIFY(message.contains(QStringLiteral("9999")));
}

void CaptureErrorTest::emptyRectIsRejectedWithoutDesktopAccess()
{
    WinCaptureBackend backend;
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::green);
    QString error = QStringLiteral("stale");
    QVERIFY(!backend.capture(QRect(), &image, &error));
    QVERIFY(image.isNull());
    QVERIFY(error.contains(QStringLiteral("截图区域无效")));
    QVERIFY(!error.contains(QStringLiteral("stale")));

    error = QStringLiteral("stale");
    QVERIFY(!backend.capture(QRect(0, 0, 0, 10), &image, &error));
    QVERIFY(image.isNull());
    QVERIFY(error.contains(QStringLiteral("截图区域无效")));

    error.clear();
    QVERIFY(!backend.capture(QRect(0, 0, 10, -5), &image, &error));
    QVERIFY(image.isNull());
    QVERIFY(!error.isEmpty());
}

void CaptureErrorTest::nullImageBufferIsRejected()
{
    WinCaptureBackend backend;
    QString error = QStringLiteral("stale");
    QVERIFY(!backend.capture(QRect(0, 0, 10, 10), nullptr, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));
    // Null error pointer must not crash.
    QVERIFY(!backend.capture(QRect(), nullptr, nullptr));
}

class AutoStartHelperTest : public QObject {
    Q_OBJECT
private slots:
    void registryLocation();
    void commandForExecutable();
    void commandMatchesExecutable();
};

void AutoStartHelperTest::registryLocation()
{
    QCOMPARE(AutoStartService::runKeyPath(),
             QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run"));
    QCOMPARE(AutoStartService::runValueName(), QStringLiteral("QtShot"));
}

void AutoStartHelperTest::commandForExecutable()
{
    const QString path = QStringLiteral("C:\\Program Files\\QtShot\\qtshot.exe");
    QCOMPARE(AutoStartService::commandForExecutable(path), QStringLiteral("\"") + path + QStringLiteral("\""));
    QCOMPARE(AutoStartService::commandForExecutable(QStringLiteral("C:\\QtShot\\qtshot.exe")),
             QStringLiteral("\"C:\\QtShot\\qtshot.exe\""));
    // Empty or quote-containing paths are rejected.
    QVERIFY(AutoStartService::commandForExecutable(QString()).isEmpty());
    QVERIFY(AutoStartService::commandForExecutable(QStringLiteral("C:\\bad\"path.exe")).isEmpty());
    QVERIFY(AutoStartService::commandForExecutable(QStringLiteral("\"C:\\quoted.exe\"")).isEmpty());
    // No extra arguments are ever appended.
    const QString plain = AutoStartService::commandForExecutable(QStringLiteral("C:\\a b\\q.exe"));
    QCOMPARE(plain, QStringLiteral("\"C:\\a b\\q.exe\""));
    QVERIFY(!plain.contains(QStringLiteral("--")));
}

void AutoStartHelperTest::commandMatchesExecutable()
{
    const QString path = QStringLiteral("C:\\Program Files\\QtShot\\qtshot.exe");
    const QString command = AutoStartService::commandForExecutable(path);
    QVERIFY(AutoStartService::commandMatchesExecutable(command, path));
    // Path comparison is case-insensitive.
    QVERIFY(AutoStartService::commandMatchesExecutable(
        command.toLower(), path));
    // Different install locations do not match (stale path -> not enabled).
    QVERIFY(!AutoStartService::commandMatchesExecutable(
        QStringLiteral("\"D:\\Old\\qtshot.exe\""), path));
    // Arguments, missing/unbalanced quotes and surrounding whitespace do not match.
    QVERIFY(!AutoStartService::commandMatchesExecutable(command + QStringLiteral(" --tray"), path));
    QVERIFY(!AutoStartService::commandMatchesExecutable(path, path));
    QVERIFY(!AutoStartService::commandMatchesExecutable(QStringLiteral("\"") + path, path));
    QVERIFY(!AutoStartService::commandMatchesExecutable(command + QStringLiteral(" "), path));
    QVERIFY(!AutoStartService::commandMatchesExecutable(QString(), path));
    QVERIFY(!AutoStartService::commandMatchesExecutable(command, QString()));
}

class ClipboardPixelsEqualTest : public QObject {
    Q_OBJECT
private slots:
    void sameOpaquePixelsDifferentFormat();
    void differentSizeOrContent();
    void alphaMatters();
    void nullImages();
    void devicePixelRatioIsIgnored();
};

void ClipboardPixelsEqualTest::sameOpaquePixelsDifferentFormat()
{
    QImage a(4, 3, QImage::Format_RGB32);
    a.fill(QColor(10, 20, 30));
    a.setPixelColor(1, 1, QColor(200, 100, 50));
    QImage b = a.convertedTo(QImage::Format_ARGB32);
    QCOMPARE(b.format(), QImage::Format_ARGB32);
    QVERIFY(ClipboardService::pixelsEqual(a, b));
    // RGB32 and RGB888 (24-bit) represent the same opaque colours.
    const QImage c = a.convertedTo(QImage::Format_RGB888);
    QVERIFY(ClipboardService::pixelsEqual(a, c));
}

void ClipboardPixelsEqualTest::differentSizeOrContent()
{
    QImage a(4, 3, QImage::Format_RGB32);
    a.fill(QColor(10, 20, 30));
    QImage b = a.convertedTo(QImage::Format_ARGB32);
    QVERIFY(!ClipboardService::pixelsEqual(a, b.copy(0, 0, 3, 3)));
    b.setPixelColor(3, 2, QColor(10, 20, 31));
    QVERIFY(!ClipboardService::pixelsEqual(a, b));
    // Same size, different format, identical content -> equal.
    QImage same = a.convertedTo(QImage::Format_ARGB32);
    QVERIFY(ClipboardService::pixelsEqual(a, same));
}

void ClipboardPixelsEqualTest::alphaMatters()
{
    QImage a(2, 2, QImage::Format_ARGB32);
    a.fill(QColor(255, 0, 0, 128));
    QImage b = a.convertedTo(QImage::Format_ARGB32);
    b.fill(QColor(255, 0, 0, 254));
    QVERIFY(!ClipboardService::pixelsEqual(a, b));
    // Same semi-transparent colour in another format (RGBA8888) is equal.
    QImage c = a.convertedTo(QImage::Format_RGBA8888);
    QImage d = b.convertedTo(QImage::Format_RGBA8888);
    d.fill(QColor(255, 0, 0, 128));
    QVERIFY(ClipboardService::pixelsEqual(a, c));
    QVERIFY(ClipboardService::pixelsEqual(a, d));
}

void ClipboardPixelsEqualTest::nullImages()
{
    const QImage valid(2, 2, QImage::Format_RGB32);
    QVERIFY(!ClipboardService::pixelsEqual(QImage(), QImage()));
    QVERIFY(!ClipboardService::pixelsEqual(QImage(), valid));
    QVERIFY(!ClipboardService::pixelsEqual(valid, QImage()));
}

void ClipboardPixelsEqualTest::devicePixelRatioIsIgnored()
{
    QImage a(6, 4, QImage::Format_RGB32);
    a.fill(QColor(1, 2, 3));
    QImage b = a;
    a.setDevicePixelRatio(1.0);
    b.setDevicePixelRatio(2.0);
    QVERIFY(ClipboardService::pixelsEqual(a, b));
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    int failures = 0;
    DpiMapperTest dpi;
    failures += QTest::qExec(&dpi, argc, argv);
    CaptureErrorTest capture;
    failures += QTest::qExec(&capture, argc, argv);
    AutoStartHelperTest autostart;
    failures += QTest::qExec(&autostart, argc, argv);
    ClipboardPixelsEqualTest pixels;
    failures += QTest::qExec(&pixels, argc, argv);
    return failures == 0 ? 0 : 1;
}

#include "tst_mapping.moc"
