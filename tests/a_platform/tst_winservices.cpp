// Service-level tests for Agent A (Platform) using in-memory fakes:
//  - ClipboardService with a fake ClipboardBackend: success, error, read-back
//    verification and fallback messages. Never touches the real clipboard.
//  - WinScreenService with a fake ICaptureBackend: monitor invariants, unknown
//    monitor, success, backend failure, size mismatch, format conversion.
//  - WinWindowEnumerator: unknown monitor id yields no candidates; returned
//    candidates are valid and clipped to the target monitor.
//
// Tests that need at least one real monitor QSKIP explicitly on platforms
// without monitors (e.g. the "offscreen" QPA used by CTest).

#include "platform/win/ClipboardService.h"
#include "platform/win/WinScreenService.h"
#include "platform/win/WinWindowEnumerator.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSignalSpy>
#include <QTest>
#include <QVector>

#include <memory>
#include <utility>

#include <windows.h>

using namespace qtshot;

namespace {

class FakeClipboardBackend : public ClipboardBackend {
public:
    QImage stored;
    QString readError;
    QString writeError;
    bool imageAvailable = false;
    bool failRead = false;
    bool failWrite = false;
    bool corruptReadback = false;
    bool suppressErrors = false; // leave backend error empty to test service fallbacks
    mutable int hasImageCalls = 0;
    int readCalls = 0;
    int writeCalls = 0;
    QImage lastWritten;

    bool hasImage() const override
    {
        ++hasImageCalls;
        return imageAvailable;
    }

    bool readImage(QImage *out, QString *error) override
    {
        ++readCalls;
        if (out)
            *out = QImage();
        if (error)
            error->clear();
        if (failRead || !imageAvailable) {
            if (error && !suppressErrors) {
                *error = readError.isEmpty() ? QStringLiteral("剪贴板中没有图片。") : readError;
            }
            return false;
        }
        if (corruptReadback) {
            QImage junk(3, 2, QImage::Format_RGB32);
            junk.fill(QColor(1, 2, 3));
            if (out)
                *out = junk;
            return true;
        }
        if (out)
            *out = stored;
        return true;
    }

    bool writeImage(const QImage &image, QString *error) override
    {
        ++writeCalls;
        lastWritten = image;
        if (error)
            error->clear();
        if (failWrite) {
            if (error && !suppressErrors) {
                *error = writeError.isEmpty() ? QStringLiteral("剪贴板写入失败。") : writeError;
            }
            return false;
        }
        stored = image;
        imageAvailable = true;
        // corruptReadback / failRead are intentionally left untouched so a test
        // can make the read-back fail after a successful write.
        return true;
    }
};

class FakeCaptureBackend : public ICaptureBackend {
public:
    QRect lastRect;
    int calls = 0;
    bool fail = false;
    QSize sizeOverride; // invalid = use the requested physical size
    QImage::Format format = QImage::Format_RGB32;
    QString failureText = QStringLiteral("后端故意失败。");

    bool capture(const QRect &physicalRect, QImage *image, QString *error) override
    {
        ++calls;
        lastRect = physicalRect;
        if (image)
            *image = QImage();
        if (error)
            error->clear();
        if (fail) {
            if (error)
                *error = failureText;
            return false;
        }
        const QSize size = sizeOverride.isValid() ? sizeOverride : physicalRect.size();
        if (size.width() <= 0 || size.height() <= 0) {
            if (error)
                *error = QStringLiteral("无效的截图尺寸。");
            return false;
        }
        QImage img(size, format);
        img.fill(QColor(10, 20, 30));
        if (image)
            *image = img;
        return true;
    }
};

QImage patternedImage(int width, int height, QImage::Format format, qreal dpr = 1.0)
{
    QImage image(width, height, format);
    image.fill(QColor(10, 20, 30, 255));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x)
            image.setPixelColor(x, y, QColor((x * 20) % 256, (y * 30) % 256, 128, 255));
    }
    image.setDevicePixelRatio(dpr);
    return image;
}

} // namespace

class WinServicesTest : public QObject {
    Q_OBJECT
private slots:
    // ---- ClipboardService (fake backend) ----
    void clipboardHasImageReflectsBackend();
    void clipboardReadNoImage();
    void clipboardReadSuccessPreservesImage();
    void clipboardReadBackendFailure();
    void clipboardReadFallbackMessage();
    void clipboardReadNullBuffer();
    void clipboardWriteSuccessRoundTrips();
    void clipboardWriteEmptyImageRejected();
    void clipboardWriteBackendFailure();
    void clipboardWriteFallbackMessage();
    void clipboardWriteReadbackFailure();
    void clipboardWriteReadbackMismatch();
    void clipboardNullBackendFailsGracefully();

    // ---- WinScreenService (fake capture backend) ----
    void monitorInvariants();
    void monitorForPoint();
    void captureUnknownMonitorRejected();
    void captureSuccessFillsFrame();
    void captureFailureResetsFrame();
    void captureSizeMismatchRejected();
    void captureConvertsToRgb32();
    void captureNullFrameRejected();
    void refreshWithoutChangeDoesNotEmit();
    void displayChangeNativeEventIsPassedThrough();

    // ---- WinWindowEnumerator ----
    void enumeratorUnknownMonitorIsEmpty();
    void enumeratorCandidatesAreValidAndClipped();
};

// ---------------------------------------------------------------- Clipboard

void WinServicesTest::clipboardHasImageReflectsBackend()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->imageAvailable = false;
    QVERIFY(!service.hasImage());
    QCOMPARE(raw->hasImageCalls, 1);
    // hasImage() never reads data (and therefore never touches text).
    QCOMPARE(raw->readCalls, 0);
    QCOMPARE(raw->writeCalls, 0);

    raw->imageAvailable = true;
    QVERIFY(service.hasImage());
    QCOMPARE(raw->hasImageCalls, 2);
    QCOMPARE(raw->readCalls, 0);
}

void WinServicesTest::clipboardReadNoImage()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    // Text-only clipboard: no image, and the backend is never asked for data.
    raw->imageAvailable = false;
    QImage out = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.readImage(&out, &error));
    QVERIFY(out.isNull());
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));
    QCOMPARE(raw->readCalls, 1);
    QCOMPARE(raw->writeCalls, 0);

    // Backend explicitly reports a corrupted/empty image.
    raw->imageAvailable = true;
    raw->failRead = true;
    raw->readError = QStringLiteral("剪贴板中的图片无法读取（数据为空或已损坏）。");
    out = patternedImage(4, 4, QImage::Format_RGB32);
    error = QStringLiteral("stale");
    QVERIFY(!service.readImage(&out, &error));
    QVERIFY(out.isNull());
    QCOMPARE(error, QStringLiteral("剪贴板中的图片无法读取（数据为空或已损坏）。"));
}

void WinServicesTest::clipboardReadSuccessPreservesImage()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->imageAvailable = true;
    raw->stored = patternedImage(7, 5, QImage::Format_ARGB32_Premultiplied, 2.0);
    QImage out = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(service.readImage(&out, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(out.size(), QSize(7, 5));
    QCOMPARE(out.format(), QImage::Format_ARGB32_Premultiplied);
    QCOMPARE(out.devicePixelRatio(), 2.0);
    QVERIFY(ClipboardService::pixelsEqual(out, raw->stored));
    QCOMPARE(raw->readCalls, 1);
    QCOMPARE(raw->writeCalls, 0);
}

void WinServicesTest::clipboardReadBackendFailure()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->imageAvailable = true;
    raw->failRead = true;
    raw->readError = QStringLiteral("读取时剪贴板被其他程序占用。");
    QImage out = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.readImage(&out, &error));
    QVERIFY(out.isNull());
    QCOMPARE(error, QStringLiteral("读取时剪贴板被其他程序占用。"));
}

void WinServicesTest::clipboardReadFallbackMessage()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->imageAvailable = true;
    raw->failRead = true;
    raw->suppressErrors = true; // backend leaves error empty
    QImage out = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.readImage(&out, &error));
    QVERIFY(out.isNull());
    QCOMPARE(error, QStringLiteral("读取剪贴板图片失败。"));
}

void WinServicesTest::clipboardReadNullBuffer()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->imageAvailable = true;
    raw->stored = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.readImage(nullptr, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));
    QCOMPARE(raw->readCalls, 0);
    // Null error pointer must not crash.
    QVERIFY(!service.readImage(nullptr, nullptr));
}

void WinServicesTest::clipboardWriteSuccessRoundTrips()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    const QImage image = patternedImage(6, 4, QImage::Format_RGB32, 1.5);
    QString error = QStringLiteral("stale");
    QVERIFY(service.writeImage(image, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(raw->writeCalls, 1);
    QCOMPARE(raw->readCalls, 1); // read-back verification
    QVERIFY(raw->imageAvailable);
    // The image is handed over unchanged (DPR preserved), and the caller's copy
    // is not mutated.
    QCOMPARE(raw->lastWritten.devicePixelRatio(), 1.5);
    QCOMPARE(raw->lastWritten.size(), QSize(6, 4));
    QCOMPARE(image.devicePixelRatio(), 1.5);
    QCOMPARE(image.size(), QSize(6, 4));
    QVERIFY(ClipboardService::pixelsEqual(raw->stored, image));

    // Backend may normalize the format and drop the DPR: still equal pixels.
    raw->stored = raw->stored.convertToFormat(QImage::Format_ARGB32);
    raw->stored.setDevicePixelRatio(1.0);
    error = QStringLiteral("stale");
    QVERIFY(service.writeImage(image, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(raw->writeCalls, 2);
    QCOMPARE(raw->lastWritten.devicePixelRatio(), 1.5);
}

void WinServicesTest::clipboardWriteEmptyImageRejected()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    QString error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(QImage(), &error));
    QCOMPARE(error, QStringLiteral("无法写入剪贴板：图像为空。"));
    QCOMPARE(raw->writeCalls, 0);
    QCOMPARE(raw->readCalls, 0);
}

void WinServicesTest::clipboardWriteBackendFailure()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->failWrite = true;
    raw->writeError = QStringLiteral("剪贴板被锁定。");
    const QImage image = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(image, &error));
    QCOMPARE(error, QStringLiteral("写入剪贴板失败：剪贴板被锁定。"));
    QCOMPARE(raw->writeCalls, 1);
    QCOMPARE(raw->readCalls, 0);
}

void WinServicesTest::clipboardWriteFallbackMessage()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->failWrite = true;
    raw->suppressErrors = true;
    const QImage image = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(image, &error));
    QCOMPARE(error, QStringLiteral("写入剪贴板失败：剪贴板可能被其他程序占用，请重试。"));
    QCOMPARE(raw->writeCalls, 1);
    QCOMPARE(raw->readCalls, 0);
}

void WinServicesTest::clipboardWriteReadbackFailure()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->failRead = true; // write succeeds, read-back fails
    raw->readError = QStringLiteral("回读时剪贴板被占用。");
    const QImage image = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(image, &error));
    QCOMPARE(error, QStringLiteral("写入剪贴板后回读校验失败：回读时剪贴板被占用。"));
    QCOMPARE(raw->writeCalls, 1);
    QCOMPARE(raw->readCalls, 1);

    raw->failRead = true;
    raw->suppressErrors = true;
    error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(image, &error));
    QCOMPARE(error, QStringLiteral("写入剪贴板后回读校验失败：无法读取刚写入的图片。"));
    QCOMPARE(raw->writeCalls, 2);
}

void WinServicesTest::clipboardWriteReadbackMismatch()
{
    auto owned = std::make_unique<FakeClipboardBackend>();
    FakeClipboardBackend *raw = owned.get();
    ClipboardService service(std::move(owned));

    raw->corruptReadback = true; // read-back returns a different 3x2 image
    const QImage image = patternedImage(6, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(image, &error));
    QVERIFY(error.contains(QStringLiteral("回读的图片与写入内容不一致")));
    QVERIFY(error.contains(QStringLiteral("剪贴板可能被其他程序同时修改")));
    QCOMPARE(raw->writeCalls, 1);
    QCOMPARE(raw->readCalls, 1);
    QVERIFY(raw->imageAvailable); // the fake still holds the written image
}

void WinServicesTest::clipboardNullBackendFailsGracefully()
{
    ClipboardService service(nullptr);
    QImage out = patternedImage(4, 4, QImage::Format_RGB32);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.hasImage());
    QVERIFY(!service.readImage(&out, &error));
    QVERIFY(out.isNull());
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));

    error = QStringLiteral("stale");
    QVERIFY(!service.writeImage(patternedImage(2, 2, QImage::Format_RGB32), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));
}

// ------------------------------------------------------------- ScreenService

void WinServicesTest::monitorInvariants()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    // monitors() returns the cached list.
    QCOMPARE(service.monitors().size(), monitors.size());

    QSet<QString> ids;
    for (const MonitorInfo &m : monitors) {
        QVERIFY2(!m.id.isEmpty(), "monitor id must not be empty");
        QVERIFY2(!ids.contains(m.id), "monitor ids must be unique");
        ids.insert(m.id);
        QVERIFY(m.logicalGeometry.width() > 0 && m.logicalGeometry.height() > 0);
        QVERIFY(m.physicalRect.width() > 0 && m.physicalRect.height() > 0);
        QVERIFY(m.scaleX > 0 && m.scaleY > 0);
        // scale = physical / logical (per monitor).
        QVERIFY(qAbs(m.scaleX - m.physicalRect.width() / m.logicalGeometry.width()) < 1e-6);
        QVERIFY(qAbs(m.scaleY - m.physicalRect.height() / m.logicalGeometry.height()) < 1e-6);
    }
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
}

void WinServicesTest::monitorForPoint()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");

    for (const MonitorInfo &m : monitors) {
        bool ok = false;
        const MonitorInfo hit = service.monitorForPoint(m.logicalGeometry.center(), &ok);
        QVERIFY(ok);
        QCOMPARE(hit.id, m.id);
        QCOMPARE(hit.physicalRect, m.physicalRect);
        QCOMPARE(hit.logicalGeometry, m.logicalGeometry);
    }
    bool ok = true;
    service.monitorForPoint(QPointF(-1000000, -1000000), &ok);
    QVERIFY(!ok);
    // Null ok pointer must not crash.
    service.monitorForPoint(QPointF(-1000000, -1000000), nullptr);
}

void WinServicesTest::captureUnknownMonitorRejected()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));

    MonitorInfo unknown;
    unknown.id = QStringLiteral("qtshot-test-unknown-monitor");
    unknown.displayName = QStringLiteral("UNKNOWN");
    unknown.logicalGeometry = QRectF(0, 0, 10, 10);
    unknown.physicalRect = QRect(0, 0, 10, 10);
    unknown.scaleX = 1.0;
    unknown.scaleY = 1.0;

    FrozenFrame frame;
    frame.pixels = patternedImage(4, 4, QImage::Format_RGB32);
    frame.logicalGeometry = QRectF(1, 2, 3, 4);
    frame.scaleX = 3.0;
    frame.scaleY = 4.0;
    frame.monitorId = QStringLiteral("old-monitor");

    QString error = QStringLiteral("stale");
    QVERIFY(!service.captureMonitor(unknown, &frame, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("显示器")));
    QVERIFY(!error.contains(QStringLiteral("stale")));
    // A failed capture must never leave the previous frame behind.
    QVERIFY(frame.pixels.isNull());
    QVERIFY(frame.monitorId.isEmpty());
    QVERIFY(frame.logicalGeometry.isEmpty());
    QCOMPARE(frame.scaleX, 1.0);
    QCOMPARE(frame.scaleY, 1.0);
    QCOMPARE(raw->calls, 0);
}

void WinServicesTest::captureSuccessFillsFrame()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
    const MonitorInfo target = monitors.first();

    FrozenFrame frame;
    frame.pixels = patternedImage(4, 4, QImage::Format_RGB32);
    frame.logicalGeometry = QRectF(1, 2, 3, 4);
    frame.scaleX = 3.0;
    frame.scaleY = 4.0;
    frame.monitorId = QStringLiteral("old-monitor");

    QString error = QStringLiteral("stale");
    QVERIFY2(service.captureMonitor(target, &frame, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(raw->calls, 1);
    QCOMPARE(raw->lastRect, target.physicalRect);
    QVERIFY(!frame.pixels.isNull());
    QCOMPARE(frame.pixels.format(), QImage::Format_RGB32);
    QCOMPARE(frame.pixels.size(), target.physicalRect.size());
    QCOMPARE(frame.logicalGeometry, target.logicalGeometry);
    QCOMPARE(frame.scaleX, target.scaleX);
    QCOMPARE(frame.scaleY, target.scaleY);
    QCOMPARE(frame.monitorId, target.id);
    // Opaque pixels delivered by the fake (Color(10,20,30)).
    const QColor c = frame.pixels.pixelColor(frame.pixels.width() / 2, frame.pixels.height() / 2);
    QCOMPARE(c, QColor(10, 20, 30));
}

void WinServicesTest::captureFailureResetsFrame()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
    const MonitorInfo target = monitors.first();

    raw->fail = true;
    FrozenFrame frame;
    frame.pixels = patternedImage(4, 4, QImage::Format_RGB32);
    frame.monitorId = QStringLiteral("old-monitor");
    frame.logicalGeometry = QRectF(1, 2, 3, 4);
    frame.scaleX = 3.0;
    frame.scaleY = 4.0;
    QString error = QStringLiteral("stale");
    QVERIFY(!service.captureMonitor(target, &frame, &error));
    QVERIFY(error.contains(QStringLiteral("截取显示器")));
    QVERIFY(error.contains(QStringLiteral("后端故意失败")));
    QVERIFY(frame.pixels.isNull());
    QVERIFY(frame.monitorId.isEmpty());
    QVERIFY(frame.logicalGeometry.isEmpty());
    QCOMPARE(frame.scaleX, 1.0);
    QCOMPARE(frame.scaleY, 1.0);
    QCOMPARE(raw->calls, 1);

    // The backend recovers: a fresh call succeeds and fills a complete frame.
    raw->fail = false;
    error = QStringLiteral("stale");
    QVERIFY2(service.captureMonitor(target, &frame, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(raw->calls, 2);
    QVERIFY(!frame.pixels.isNull());
    QCOMPARE(frame.monitorId, target.id);
    QCOMPARE(frame.logicalGeometry, target.logicalGeometry);
}

void WinServicesTest::captureSizeMismatchRejected()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
    const MonitorInfo target = monitors.first();

    raw->sizeOverride = QSize(target.physicalRect.width() + 1, target.physicalRect.height());
    FrozenFrame frame;
    frame.pixels = patternedImage(4, 4, QImage::Format_RGB32);
    frame.monitorId = QStringLiteral("old-monitor");
    frame.logicalGeometry = QRectF(1, 2, 3, 4);
    QString error = QStringLiteral("stale");
    QVERIFY(!service.captureMonitor(target, &frame, &error));
    QVERIFY(error.contains(QStringLiteral("尺寸")));
    QVERIFY(error.contains(QStringLiteral("不一致")));
    QVERIFY(frame.pixels.isNull());
    QVERIFY(frame.monitorId.isEmpty());
    QCOMPARE(raw->calls, 1);
}

void WinServicesTest::captureConvertsToRgb32()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
    const MonitorInfo target = monitors.first();

    raw->format = QImage::Format_ARGB32;
    FrozenFrame frame;
    QString error = QStringLiteral("stale");
    QVERIFY2(service.captureMonitor(target, &frame, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(frame.pixels.format(), QImage::Format_RGB32);
    QCOMPARE(frame.pixels.size(), target.physicalRect.size());
    QCOMPARE(frame.pixels.pixelColor(0, 0), QColor(10, 20, 30));
}

void WinServicesTest::captureNullFrameRejected()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    FakeCaptureBackend *raw = owned.get();
    WinScreenService service(std::move(owned));

    MonitorInfo any;
    any.id = QStringLiteral("qtshot-test-unknown-monitor");
    QString error = QStringLiteral("stale");
    QVERIFY(!service.captureMonitor(any, nullptr, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("stale")));
    QVERIFY(!service.captureMonitor(any, nullptr, nullptr)); // must not crash
    QCOMPARE(raw->calls, 0);
}

void WinServicesTest::refreshWithoutChangeDoesNotEmit()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    WinScreenService service(std::move(owned));
    QSignalSpy spy(&service, &WinScreenService::screensChanged);
    QVERIFY(spy.isValid());
    // Re-enumerating an unchanged desktop must not emit screensChanged().
    service.refresh();
    QCOMPARE(spy.count(), 0);
    service.refresh();
    QCOMPARE(spy.count(), 0);
}

void WinServicesTest::displayChangeNativeEventIsPassedThrough()
{
    auto owned = std::make_unique<FakeCaptureBackend>();
    WinScreenService service(std::move(owned));
    QSignalSpy spy(&service, &WinScreenService::screensChanged);

    MSG msg{};
    msg.message = WM_DISPLAYCHANGE;
    qintptr result = 0;
    // Watched message, but never consumed (return false).
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("windows_dispatcher_MSG"), &msg, &result));
    // Foreign event types are ignored.
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("xcb_generic_event_t"), &msg, &result));
    // An unrelated message is passed through.
    msg.message = WM_APP;
    QVERIFY(!service.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
    QCoreApplication::processEvents(); // let any queued refresh run
    QCOMPARE(spy.count(), 0);           // nothing changed on this desktop
}

// ------------------------------------------------------------- Enumerator

void WinServicesTest::enumeratorUnknownMonitorIsEmpty()
{
    WinWindowEnumerator enumerator;
    QVERIFY(enumerator.candidatesAt(QPointF(0, 0),
                                    QStringLiteral("qtshot-test-unknown-monitor")).isEmpty());
    QVERIFY(enumerator.candidatesAt(QPointF(-1000000, -1000000),
                                    QStringLiteral("qtshot-test-unknown-monitor")).isEmpty());
}

void WinServicesTest::enumeratorCandidatesAreValidAndClipped()
{
    WinScreenService service;
    const QVector<MonitorInfo> monitors = service.monitors();
    if (monitors.isEmpty())
        QSKIP("当前平台没有可用显示器（如 offscreen 测试环境）");
    const MonitorInfo target = monitors.first();
    WinWindowEnumerator enumerator;

    for (const QString &requestedId :
         QVector<QString>{target.id, QString()}) { // explicit id, then "containing point"
        const QVector<WindowCandidate> candidates =
            enumerator.candidatesAt(target.logicalGeometry.center(), requestedId);
        for (const WindowCandidate &c : candidates) {
            QVERIFY(c.hwnd != 0);
            QVERIFY(!c.title.trimmed().isEmpty());
            QVERIFY(!c.logicalGeometry.isEmpty());
            QVERIFY(c.logicalGeometry.width() > 0 && c.logicalGeometry.height() > 0);
            // Mapped into global logical coordinates and clipped to the target.
            QVERIFY2(target.logicalGeometry.contains(c.logicalGeometry),
                     "candidate must lie inside the target monitor's logical rect");
        }
    }
}

QTEST_MAIN(WinServicesTest)
#include "tst_winservices.moc"
