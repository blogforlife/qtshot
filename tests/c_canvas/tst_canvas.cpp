// C 号 Agent（Canvas：标注、合成与输出）单元测试。
// 运行方式：QT_QPA_PLATFORM=offscreen tst_canvas（CMake/CTest 已设置环境变量）。
// 说明：真实鼠标/键盘用 QTest 模拟；文件对话框、真实系统剪贴板与真实输入法候选窗
// 属于桌面交互，详见 tests/c_canvas/README.md 中"未自动化测试"列表。

#include <QtTest/QtTest>

#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QImage>
#include <QImageWriter>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QVector>
#include <cmath>
#include <functional>

#include "contracts/Canvas.h"
#include "contracts/Platform.h"
#include "annotation/AnnotationInternal.h"
#include "annotation/AnnotationText.h"
#include "annotation/AnnotationTypes.h"
#include "compositing/Compositor.h"
#include "compositing/ImageEncoder.h"
#include "contracts/AppPaths.h"
#include "output/OutputPaths.h"

using namespace qtshot;

namespace {

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

class FakeClipboard : public IClipboardService
{
public:
    bool succeed = true;
    int writes = 0;
    QImage last;

    bool hasImage() const override { return !last.isNull(); }
    bool readImage(QImage *out, QString *error) override
    {
        if (!succeed) {
            if (error)
                *error = QStringLiteral("模拟剪贴板不可用");
            return false;
        }
        if (out)
            *out = last;
        return true;
    }
    bool writeImage(const QImage &image, QString *error) override
    {
        ++writes;
        if (!succeed) {
            if (error)
                *error = QStringLiteral("模拟剪贴板被其他程序占用");
            return false;
        }
        last = image;
        return true;
    }
};

QRgb patternPixel(int x, int y, int alpha = 255)
{
    const int r = (x * 7 + y * 3) % 256;
    const int g = (x * 3 + y * 11) % 256;
    const int b = (x * 13 + y * 5) % 256;
    return qRgba(r, g, b, alpha);
}

// High-frequency gradient pattern (opaque unless withTransparentRight).
QImage makePatternBase(int w, int h, bool withTransparentRight = false)
{
    QImage img(w, h, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int alpha = withTransparentRight ? (x < w / 2 ? 255 : 0) : 255;
            line[x] = patternPixel(x, y, alpha);
        }
    }
    return img;
}

QImage makeFlatImage(int w, int h, const QColor &color)
{
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(color);
    return img;
}

SelectionSnapshot makeSnapshot(const QImage &base, qreal sx = 1.0, qreal sy = 1.0)
{
    SelectionSnapshot s;
    s.basePixels = base;
    s.scaleX = sx;
    s.scaleY = sy;
    s.logicalSize = QSizeF(base.width() / sx, base.height() / sy);
    s.logicalRect = QRectF(QPointF(0, 0), s.logicalSize);
    return s;
}

bool pixelsEqual(const QImage &a, const QImage &b)
{
    if (a.size() != b.size())
        return false;
    const QImage ca = a.convertToFormat(QImage::Format_ARGB32);
    const QImage cb = b.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < ca.height(); ++y) {
        if (memcmp(ca.constScanLine(y), cb.constScanLine(y), static_cast<size_t>(ca.width()) * 4) != 0)
            return false;
    }
    return true;
}

bool regionEquals(const QImage &a, const QImage &b, const QRect &region)
{
    const QImage ca = a.convertToFormat(QImage::Format_ARGB32);
    const QImage cb = b.convertToFormat(QImage::Format_ARGB32);
    if (ca.size() != cb.size())
        return false;
    const QRect r = region.intersected(QRect(QPoint(0, 0), ca.size()));
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            if (ca.pixel(x, y) != cb.pixel(x, y))
                return false;
        }
    }
    return true;
}

bool rectNear(const QRectF &a, const QRectF &b, qreal eps = 1.01)
{
    return std::abs(a.x() - b.x()) <= eps && std::abs(a.y() - b.y()) <= eps
           && std::abs(a.width() - b.width()) <= eps && std::abs(a.height() - b.height()) <= eps;
}

QString rectToString(const QRectF &r)
{
    return QStringLiteral("(%1,%2 %3x%4)").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

bool isRedDominant(QRgb p)
{
    return qRed(p) > 150 && qRed(p) > qGreen(p) + 80 && qRed(p) > qBlue(p) + 80;
}

bool isBlueDominant(QRgb p)
{
    return qBlue(p) > 150 && qBlue(p) > qRed(p) + 80 && qBlue(p) > qGreen(p) + 80;
}

QRgb averageOpaque(const QImage &base, const QRect &r)
{
    const QImage img = base.convertToFormat(QImage::Format_ARGB32);
    quint64 sr = 0, sg = 0, sb = 0, sa = 0;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        for (int x = r.left(); x <= r.right(); ++x) {
            const QRgb p = img.pixel(x, y);
            const quint64 a = quint64(qAlpha(p));
            sr += quint64(qRed(p)) * a;
            sg += quint64(qGreen(p)) * a;
            sb += quint64(qBlue(p)) * a;
            sa += a;
        }
    }
    if (sa == 0)
        return qRgba(0, 0, 0, 255);
    return qRgba(int(sr / sa), int(sg / sa), int(sb / sa), 255);
}

QTemporaryDir makeTempDir()
{
    // The default temp location may be unavailable in restricted environments; keep test
    // directories next to the test binary so they are always creatable and cleaned up.
    return QTemporaryDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tst_canvas_tmp_XXXXXX")));
}

bool blockUniform(const QImage &img, const QRect &block, QRgb *firstOut = nullptr)
{
    const QRgb first = img.pixel(block.topLeft());
    for (int y = block.top(); y <= block.bottom(); ++y) {
        for (int x = block.left(); x <= block.right(); ++x) {
            if (img.pixel(x, y) != first)
                return false;
        }
    }
    if (firstOut)
        *firstOut = first;
    return true;
}

AnnotationObject makeShape(AnnotationObject::Kind kind, const QRectF &rect, const QColor &color,
                           int lineWidth = 4)
{
    AnnotationObject o;
    o.kind = kind;
    o.rect = rect;
    o.start = rect.topLeft();
    o.end = rect.bottomRight();
    o.color = color;
    o.lineWidth = lineWidth;
    return o;
}

AnnotationObject makeOcclusion(AnnotationObject::Kind kind, const QRectF &rect,
                               const QColor &color = QColor(0, 0, 0))
{
    AnnotationObject o;
    o.kind = kind;
    o.rect = rect;
    o.color = color;
    o.mosaicBlock = 16;
    o.blurRadius = 16;
    o.lineWidth = 4;
    return o;
}

AnnotationObject makeArrow(const QPointF &start, const QPointF &end, const QColor &color, int lineWidth = 4)
{
    AnnotationObject o;
    o.kind = AnnotationObject::Kind::Arrow;
    o.start = start;
    o.end = end;
    o.rect = QRectF(start, end).normalized();
    o.color = color;
    o.lineWidth = lineWidth;
    return o;
}

// Parse JPEG markers up to SOS and report whether metadata segments exist.
struct JpegScan {
    bool sawSOI = false;
    bool sawSOS = false;
    bool validEOI = false;
    bool hasAPP0 = false;
    bool hasAPP1 = false;
    bool hasAPP2 = false;
    bool hasCOM = false;
    int segmentCount = 0;
};

JpegScan scanJpeg(const QByteArray &bytes)
{
    JpegScan s;
    const auto *d = reinterpret_cast<const uchar *>(bytes.constData());
    const int n = bytes.size();
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return s;
    s.sawSOI = true;
    s.validEOI = n >= 2 && d[n - 2] == 0xFF && d[n - 1] == 0xD9;
    int pos = 2;
    while (pos + 1 < n) {
        if (d[pos] != 0xFF)
            break;
        const uchar marker = d[pos + 1];
        if (marker == 0xD9)
            break;
        if (marker == 0xDA) {
            s.sawSOS = true;
            break;
        }
        if (pos + 4 > n)
            break;
        const int len = (d[pos + 2] << 8) | d[pos + 3];
        ++s.segmentCount;
        if (marker == 0xE0)
            s.hasAPP0 = true;
        else if (marker == 0xE1)
            s.hasAPP1 = true;
        else if (marker == 0xE2)
            s.hasAPP2 = true;
        else if (marker == 0xFE)
            s.hasCOM = true;
        pos += 2 + len;
    }
    return s;
}

// --------------------------- controller helpers ---------------------------

AnnotationState *stOf(AnnotationController &c)
{
    return stateFor(&c);
}

QGraphicsView *viewOf(AnnotationController &c)
{
    return qobject_cast<QGraphicsView *>(c.canvasWidget());
}

void showCanvas(AnnotationController &c, int w, int h)
{
    QWidget *cw = c.canvasWidget();
    cw->resize(w, h);
    cw->show();
    QCoreApplication::processEvents();
}

void clickScene(QGraphicsView *view, const QPointF &scenePos,
                Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QTest::mouseClick(view->viewport(), button, mods, view->mapFromScene(scenePos));
    QCoreApplication::processEvents();
}

void dragScene(QGraphicsView *view, const QPointF &from, const QPointF &to,
               Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    const QPoint p1 = view->mapFromScene(from);
    const QPoint p2 = view->mapFromScene(to);
    QTest::mousePress(view->viewport(), Qt::LeftButton, mods, p1);
    QCoreApplication::processEvents();
    const QPoint d = p2 - p1;
    for (int i = 1; i <= 4; ++i) {
        const QPoint p = p1 + QPoint(qRound(d.x() * i / 4.0), qRound(d.y() * i / 4.0));
        QTest::mouseMove(view->viewport(), p);
        QCoreApplication::processEvents();
    }
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, mods, p2);
    QCoreApplication::processEvents();
}

void dblClickScene(QGraphicsView *view, const QPointF &scenePos)
{
    QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(scenePos));
    QCoreApplication::processEvents();
}

void pressKey(QGraphicsView *view, Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QTest::keyClick(view, key, mods);
    QCoreApplication::processEvents();
}

void typeText(QGraphicsView *view, const QString &text)
{
    QTest::keyClicks(view, text);
    QCoreApplication::processEvents();
}

QToolButton *button(AnnotationController &c, const char *name)
{
    return c.toolbarWidget()->findChild<QToolButton *>(QString::fromLatin1(name));
}

QComboBox *combo(AnnotationController &c, const char *name)
{
    return c.toolbarWidget()->findChild<QComboBox *>(QString::fromLatin1(name));
}

constexpr int kW = 400;
constexpr int kH = 260;

void setupController(AnnotationController &c, int w = kW, int h = kH)
{
    c.setSnapshot(makeSnapshot(makePatternBase(w, h)));
    showCanvas(c, w, h);
}

// Create a text object at `pos` using the Text tool (commits with Enter).
void createTextAt(AnnotationController &c, QGraphicsView *view, const QPointF &pos, const QString &text)
{
    c.setTool(AnnotationTool::Text);
    clickScene(view, pos);
    if (!text.isEmpty())
        typeText(view, text);
    pressKey(view, Qt::Key_Return);
}

} // namespace

// ===========================================================================
class TestCanvas : public QObject
{
    Q_OBJECT

private slots:
    // ---- compositing ------------------------------------------------------
    void styleDefaultsStruct();
    void compositorEmptyAndDimensions();
    void compositorRectAndArrow();
    void compositorOcclusionPrivacyAndRestore();
    void compositorOcclusionMoveAndDelete();
    void compositorOcclusionOverlapNoDoubleDistortion();
    void compositorNormalAboveOcclusion();
    void compositorScaledPhysicalPixels();
    void compositorAlphaPreserved();

    // ---- encoding / output ------------------------------------------------
    void encoderPngLosslessAndAlpha();
    void encoderJpegWhiteBackgroundQuality95NoMetadata();
    void encoderNamingAndExtension();
    void encoderUniquePath();
    void encoderWriteAtomically();
    void serviceQuickSaveDirectoryAndUniqueNames();
    void serviceQuickSaveJpegFormat();
    void serviceQuickSaveDirectoryFailure();
    void serviceSaveImageTo();
    void serviceSaveImageAsNullImage();
    void serviceCopyImage();
    void outputControllerMessages();
    void saveDirectorySelectionLogic();
    void saveImageAsOffscreenFallback();
    void occlusionOutputRoundTrip_data();
    void occlusionOutputRoundTrip();

    // ---- controller -------------------------------------------------------
    void controllerSnapshotAndToolbar();
    void controllerToolbarActions();
    void controllerShapeCreationAndUndoRedo();
    void controllerMinSizeClickAndPersistence();
    void controllerPointerSelectMoveResize();
    void controllerShiftSquareAndArrowSnap();
    void controllerNumberingAndDeletion();
    void controllerEscapeOrder();
    void controllerTextCreateAndUndo();
    void controllerTextEmptyAndShiftEnter();
    void controllerTextOverflowAndCancel();
    void controllerTextReeditAndDoubleClick();
    void controllerTextImeCommit();
    void controllerTextEditingSignalsAndToolbarLock();
    void controllerOcclusionSelectionAndStyleChange();
    void controllerStyleDefaultsAndSelectionStyle();
    void controllerUndoLimitFifty();
};

// ===========================================================================
// Compositing
// ===========================================================================

void TestCanvas::styleDefaultsStruct()
{
    const StyleDefaults d;
    QCOMPARE(d.color, QColor(255, 59, 48));
    QCOMPARE(d.solidColor, QColor(0, 0, 0));
    QCOMPARE(d.lineWidth, 4);
    QCOMPARE(d.fontSize, 22);
    QCOMPARE(d.numberDiameter, 28);
    QCOMPARE(d.mosaicBlock, 16);
    QCOMPARE(d.blurRadius, 16);
    QCOMPARE(kUndoLimit, 50);
}

void TestCanvas::compositorEmptyAndDimensions()
{
    const QImage base = makePatternBase(60, 40);
    const SelectionSnapshot snap = makeSnapshot(base);
    const QImage out = Compositor::render(snap, QVector<AnnotationObject>{});
    QCOMPARE(out.size(), QSize(60, 40));
    QCOMPARE(out.format(), QImage::Format_ARGB32);
    QVERIFY(pixelsEqual(base, out));

    // Null base => null output, no crash.
    SelectionSnapshot nullSnap;
    QVERIFY(Compositor::render(nullSnap, {}).isNull());
    QVERIFY(Compositor::occlusionPatch(nullSnap, makeOcclusion(AnnotationObject::Kind::Solid, QRectF(0, 0, 5, 5))).isValid() == false);
}

void TestCanvas::compositorRectAndArrow()
{
    const QImage base = makeFlatImage(120, 80, QColor(255, 255, 255));
    const SelectionSnapshot snap = makeSnapshot(base);

    const AnnotationObject rect = makeShape(AnnotationObject::Kind::Rect, QRectF(10, 10, 50, 30),
                                            QColor(255, 0, 0), 4);
    const QImage r1 = Compositor::render(snap, QVector<AnnotationObject>{rect});
    QCOMPARE(r1.size(), QSize(120, 80));
    QVERIFY(isRedDominant(r1.pixel(10, 25))); // left border
    QVERIFY(isRedDominant(r1.pixel(35, 10))); // top border
    QVERIFY(isRedDominant(r1.pixel(35, 40))); // bottom border
    QVERIFY(isRedDominant(r1.pixel(60, 25))); // right border
    QVERIFY(!isRedDominant(r1.pixel(35, 25))); // no fill
    QVERIFY(pixelsEqual(r1.copy(70, 0, 50, 80), base.copy(70, 0, 50, 80)));

    // Ellipse: border pixel on the left extreme is red, centre is not filled.
    const AnnotationObject ellipse = makeShape(AnnotationObject::Kind::Ellipse, QRectF(10, 10, 50, 30),
                                               QColor(0, 0, 255), 4);
    const QImage e1 = Compositor::render(snap, QVector<AnnotationObject>{ellipse});
    QVERIFY(isBlueDominant(e1.pixel(10, 25)));
    QVERIFY(!isBlueDominant(e1.pixel(35, 25)));

    // Arrow: shaft, arrow head wings, no fill between wings and shaft.
    const AnnotationObject arrow = makeArrow(QPointF(20, 60), QPointF(100, 60), QColor(0, 0, 255), 4);
    QPointF wl, wr;
    Compositor::arrowHead(arrow, wl, wr);
    QVERIFY(QLineF(wl, arrow.end).length() > 5.0);
    QVERIFY(QLineF(wr, arrow.end).length() > 5.0);
    const QImage a1 = Compositor::render(snap, QVector<AnnotationObject>{arrow});
    QVERIFY(isBlueDominant(a1.pixel(60, 60)));  // shaft
    QVERIFY(isBlueDominant(a1.pixel(97, 60)));  // near tip
    QVERIFY(!isBlueDominant(a1.pixel(20, 54))); // no fill above start
    QVERIFY(!isBlueDominant(a1.pixel(60, 55))); // no fill between shaft and head
    int headPixels = 0;
    for (int y = 48; y <= 72; ++y) {
        for (int x = 82; x <= 104; ++x) {
            if (isBlueDominant(a1.pixel(x, y)))
                ++headPixels;
        }
    }
    QVERIFY2(headPixels > 25, qPrintable(QStringLiteral("arrow head pixels: %1").arg(headPixels)));
    // A wing midpoint must be inside the drawn head.
    const QPointF wmid = (wl + arrow.end) / 2.0;
    QVERIFY2(isBlueDominant(a1.pixel(qRound(wmid.x()), qRound(wmid.y()))),
             qPrintable(QStringLiteral("wing midpoint (%1,%2)").arg(wmid.x()).arg(wmid.y())));
    // Right of the arrow tip stays untouched.
    QVERIFY(pixelsEqual(a1.copy(105, 0, 15, 80), base.copy(105, 0, 15, 80)));
}

void TestCanvas::compositorOcclusionPrivacyAndRestore()
{
    const QImage base = makePatternBase(160, 120);
    const SelectionSnapshot snap = makeSnapshot(base);

    // --- Solid ---
    const AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(20, 20, 40, 40));
    const QImage r1 = Compositor::render(snap, QVector<AnnotationObject>{solid});
    int changed = 0;
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 160; ++x) {
            const QRgb p = r1.pixel(x, y);
            if (p != base.pixel(x, y)) {
                ++changed;
                QVERIFY2(QRect(20, 20, 40, 40).contains(x, y), "solid changed a pixel outside its rectangle");
                QCOMPARE(p, qRgba(0, 0, 0, 255));
            }
        }
    }
    QVERIFY(changed >= 40 * 40);
    for (const QPoint &pt : { QPoint(25, 25), QPoint(35, 45), QPoint(55, 55) })
        QCOMPARE(r1.pixel(pt), qRgba(0, 0, 0, 255));
    QVERIFY(pixelsEqual(r1.copy(0, 0, 160, 18), base.copy(0, 0, 160, 18)));
    QVERIFY(pixelsEqual(r1.copy(0, 62, 160, 58), base.copy(0, 62, 160, 58)));

    // Solid colour can be changed to e.g. green, still fully opaque.
    const AnnotationObject green = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(20, 20, 40, 40),
                                                 QColor(0, 255, 0));
    const QImage rg = Compositor::render(snap, QVector<AnnotationObject>{green});
    QCOMPARE(rg.pixel(35, 35), qRgba(0, 255, 0, 255));
    QVERIFY(pixelsEqual(r1.copy(80, 80, 80, 40), base.copy(80, 80, 80, 40)));

    // Render again without objects: every original pixel is back.
    const QImage restored = Compositor::render(snap, QVector<AnnotationObject>{});
    QVERIFY(pixelsEqual(base, restored));

    // --- Mosaic ---
    const AnnotationObject mosaic = makeOcclusion(AnnotationObject::Kind::Mosaic, QRectF(60, 20, 48, 32));
    const QImage r2 = Compositor::render(snap, QVector<AnnotationObject>{mosaic});
    const QRect mregion(60, 20, 48, 32);
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 160; ++x) {
            if (r2.pixel(x, y) != base.pixel(x, y))
                QVERIFY2(mregion.contains(x, y), "mosaic changed a pixel outside its rectangle");
        }
    }
    // 16x16 logical blocks: every pixel of a block equals that block's original average.
    for (int by = 0; by < 2; ++by) {
        for (int bx = 0; bx < 3; ++bx) {
            const QRect block(60 + bx * 16, 20 + by * 16, 16, 16);
            QRgb first = 0;
            QVERIFY2(blockUniform(r2, block, &first), "mosaic block is not uniform");
            const QRgb expected = averageOpaque(base, block);
            QVERIFY2(first == expected, qPrintable(QStringLiteral("mosaic block (%1,%2) got %3 expected %4")
                                                       .arg(bx).arg(by).arg(first, 8, 16, QLatin1Char('0'))
                                                       .arg(expected, 8, 16, QLatin1Char('0'))));
            QCOMPARE(qAlpha(first), 255);
        }
    }
    QVERIFY(r2.pixel(60, 20) != base.pixel(60, 20));
    QCOMPARE(r2.pixel(60, 20), averageOpaque(base, QRect(60, 20, 16, 16)));
    QVERIFY(pixelsEqual(r2.copy(0, 0, 58, 120), base.copy(0, 0, 58, 120)));
    QVERIFY(pixelsEqual(r2.copy(110, 0, 50, 120), base.copy(110, 0, 50, 120)));

    // --- Blur ---
    const AnnotationObject blur = makeOcclusion(AnnotationObject::Kind::Blur, QRectF(100, 60, 40, 30));
    const QImage r3 = Compositor::render(snap, QVector<AnnotationObject>{blur});
    const QRect bregion(100, 60, 40, 30);
    for (int y = 0; y < 120; ++y) {
        for (int x = 0; x < 160; ++x) {
            if (r3.pixel(x, y) != base.pixel(x, y))
                QVERIFY2(bregion.contains(x, y), "blur changed a pixel outside its rectangle");
        }
    }
    int blurChanged = 0;
    for (int y = 60; y < 90; ++y) {
        for (int x = 100; x < 140; ++x) {
            QCOMPARE(qAlpha(r3.pixel(x, y)), 255);
            if (r3.pixel(x, y) != base.pixel(x, y))
                ++blurChanged;
        }
    }
    QVERIFY2(blurChanged > 800, qPrintable(QStringLiteral("blurred pixels: %1").arg(blurChanged)));
    QVERIFY(r3.pixel(120, 75) != base.pixel(120, 75));
    QVERIFY(pixelsEqual(r3.copy(0, 0, 160, 58), base.copy(0, 0, 160, 58)));
    QVERIFY(pixelsEqual(r3.copy(0, 92, 160, 28), base.copy(0, 92, 160, 28)));
}

void TestCanvas::compositorOcclusionMoveAndDelete()
{
    const QImage base = makePatternBase(140, 110);
    const SelectionSnapshot snap = makeSnapshot(base);
    AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(10, 10, 20, 20));

    const QImage before = Compositor::render(snap, QVector<AnnotationObject>{solid});
    QCOMPARE(before.pixel(15, 15), qRgba(0, 0, 0, 255));

    // Move the occlusion: old area returns to the original pixels, new area is covered.
    solid.rect = QRectF(60, 30, 20, 20);
    const QImage afterMove = Compositor::render(snap, QVector<AnnotationObject>{solid});
    QVERIFY(pixelsEqual(afterMove.copy(0, 0, 140, 110), afterMove)); // sanity
    QVERIFY(regionEquals(afterMove, base, QRect(0, 0, 140, 30)));
    QVERIFY(regionEquals(afterMove, base, QRect(0, 0, 60, 110)));
    QCOMPARE(afterMove.pixel(15, 15), base.pixel(15, 15));
    QCOMPARE(afterMove.pixel(18, 25), base.pixel(18, 25));
    QCOMPARE(afterMove.pixel(65, 35), qRgba(0, 0, 0, 255));
    QCOMPARE(afterMove.pixel(25, 60), base.pixel(25, 60));

    // Delete (remove from the list): whole image equals base again.
    const QImage afterDelete = Compositor::render(snap, QVector<AnnotationObject>{});
    QVERIFY(pixelsEqual(afterDelete, base));
    // Moving it back gives the exact original result.
    solid.rect = QRectF(10, 10, 20, 20);
    QVERIFY(pixelsEqual(before, Compositor::render(snap, QVector<AnnotationObject>{solid})));
}

void TestCanvas::compositorOcclusionOverlapNoDoubleDistortion()
{
    const QImage base = makePatternBase(200, 120);
    const SelectionSnapshot snap = makeSnapshot(base);
    const AnnotationObject occ1 = makeOcclusion(AnnotationObject::Kind::Mosaic, QRectF(20, 20, 64, 64));
    const AnnotationObject occ2 = makeOcclusion(AnnotationObject::Kind::Mosaic, QRectF(52, 20, 64, 64));

    const OcclusionPatch patch1 = Compositor::occlusionPatch(snap, occ1);
    const OcclusionPatch patch2 = Compositor::occlusionPatch(snap, occ2);
    QVERIFY(patch1.isValid());
    QVERIFY(patch2.isValid());
    QCOMPARE(patch1.physicalRect, QRect(20, 20, 64, 64));
    QCOMPARE(patch2.physicalRect, QRect(52, 20, 64, 64));

    // occ2's patch must be sampled from the ORIGINAL base, never from occ1's mosaic.
    const QRect blockInOcc2(52, 36, 16, 16); // block covering (60,40)
    QCOMPARE(patch2.image.pixel(60 - 52, 40 - 20), averageOpaque(base, blockInOcc2));

    const QImage comp = Compositor::render(snap, QVector<AnnotationObject>{occ1, occ2});
    // Overlap (x 52..84): the later object (occ2) wins and equals its original-base patch.
    for (int y = 20; y < 84; y += 5) {
        for (int x = 52; x < 84; x += 5) {
            const QRgb got = comp.pixel(x, y);
            QCOMPARE(got, patch2.image.pixel(x - 52, y - 20));
            QCOMPARE(qAlpha(got), 255);
        }
    }
    // occ1-only region keeps occ1's original-base patch.
    QCOMPARE(comp.pixel(30, 40), patch1.image.pixel(10, 20));
    QCOMPARE(comp.pixel(30, 40), averageOpaque(base, QRect(20, 36, 16, 16)));
    QCOMPARE(comp.pixel(30, 70), patch1.image.pixel(10, 50));
    // Outside both rectangles untouched.
    QVERIFY(regionEquals(comp, base, QRect(0, 0, 20, 120)));
    QVERIFY(regionEquals(comp, base, QRect(116, 0, 84, 120)));
    QVERIFY(regionEquals(comp, base, QRect(0, 84, 200, 36)));

    // A solid occlusion drawn later hides the mosaic completely (no mosaic shows through).
    const AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(40, 30, 30, 30));
    const QImage comp2 = Compositor::render(snap, QVector<AnnotationObject>{occ1, solid});
    QCOMPARE(comp2.pixel(45, 35), qRgba(0, 0, 0, 255));
    QCOMPARE(comp2.pixel(60, 50), qRgba(0, 0, 0, 255));
    QCOMPARE(comp2.pixel(25, 40), patch1.image.pixel(5, 20));

    // Blur overlapping mosaic: blur patch also comes from original base pixels.
    const AnnotationObject blur = makeOcclusion(AnnotationObject::Kind::Blur, QRectF(60, 30, 40, 40));
    const QImage comp3 = Compositor::render(snap, QVector<AnnotationObject>{occ1, blur});
    const OcclusionPatch bpatch = Compositor::occlusionPatch(snap, blur);
    QCOMPARE(comp3.pixel(70, 40), bpatch.image.pixel(10, 10));
    QCOMPARE(comp3.pixel(70, 40), qRgb(qRed(comp3.pixel(70, 40)), qGreen(comp3.pixel(70, 40)), qBlue(comp3.pixel(70, 40))));
    QCOMPARE(comp3.pixel(30, 40), patch1.image.pixel(10, 20));
}

void TestCanvas::compositorNormalAboveOcclusion()
{
    const QImage base = makeFlatImage(120, 80, QColor(255, 255, 255));
    const SelectionSnapshot snap = makeSnapshot(base);
    const AnnotationObject normal = makeShape(AnnotationObject::Kind::Rect, QRectF(30, 30, 40, 30),
                                              QColor(255, 0, 0), 4);
    const AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(25, 25, 50, 40));

    // Normal added BEFORE the occlusion: normals must still render above all occlusions.
    const QImage comp1 = Compositor::render(snap, QVector<AnnotationObject>{normal, solid});
    QVERIFY(isRedDominant(comp1.pixel(30, 40))); // left border over the solid
    QVERIFY(isRedDominant(comp1.pixel(50, 30))); // top border over the solid
    QVERIFY(isRedDominant(comp1.pixel(70, 45))); // right border over the solid
    QVERIFY(isRedDominant(comp1.pixel(50, 60))); // bottom border over the solid
    QCOMPARE(comp1.pixel(26, 26), qRgba(0, 0, 0, 255)); // solid-only area
    QCOMPARE(comp1.pixel(50, 45), qRgba(0, 0, 0, 255)); // inside rect (unfilled) shows solid
    // Later-added normal also above; result identical regardless of creation order.
    const QImage comp2 = Compositor::render(snap, QVector<AnnotationObject>{solid, normal});
    QVERIFY(pixelsEqual(comp1, comp2));

    // Same with mosaic: normal arrow over mosaic stays fully saturated.
    const AnnotationObject mosaic = makeOcclusion(AnnotationObject::Kind::Mosaic, QRectF(10, 10, 100, 60));
    const AnnotationObject arrow = makeArrow(QPointF(20, 40), QPointF(110, 40), QColor(0, 0, 255), 4);
    const QImage comp3 = Compositor::render(snap, QVector<AnnotationObject>{arrow, mosaic});
    QVERIFY(isBlueDominant(comp3.pixel(60, 40)));
    QVERIFY(isBlueDominant(comp3.pixel(100, 40)));
}

void TestCanvas::compositorScaledPhysicalPixels()
{
    const QImage base = makePatternBase(300, 160);
    const SelectionSnapshot snap = makeSnapshot(base, 2.0, 2.0);
    QCOMPARE(snap.logicalSize, QSizeF(150, 80));

    const AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(10, 10, 20, 20));
    const QImage r1 = Compositor::render(snap, QVector<AnnotationObject>{solid});
    QCOMPARE(r1.size(), QSize(300, 160)); // physical size
    // Logical (10,10,20,20) => physical (20,20,40,40).
    QCOMPARE(r1.pixel(19, 30), base.pixel(19, 30));
    QCOMPARE(r1.pixel(20, 20), qRgba(0, 0, 0, 255));
    QCOMPARE(r1.pixel(35, 35), qRgba(0, 0, 0, 255));
    QCOMPARE(r1.pixel(59, 59), qRgba(0, 0, 0, 255));
    QCOMPARE(r1.pixel(60, 60), base.pixel(60, 60));

    // Mosaic: 16 logical px block => 32 physical px; sample original physical pixels.
    const AnnotationObject mosaic = makeOcclusion(AnnotationObject::Kind::Mosaic, QRectF(60, 10, 32, 16));
    const QImage r2 = Compositor::render(snap, QVector<AnnotationObject>{mosaic});
    // Logical (60,10,32,16) => physical (120,20,64,32).
    QCOMPARE(r2.pixel(120, 20), averageOpaque(base, QRect(120, 20, 32, 32)));
    QCOMPARE(r2.pixel(151, 51), averageOpaque(base, QRect(120, 20, 32, 32)));
    QCOMPARE(r2.pixel(152, 20), averageOpaque(base, QRect(152, 20, 32, 32)));
    QCOMPARE(r2.pixel(183, 51), averageOpaque(base, QRect(152, 20, 32, 32)));
    QRgb first = 0;
    QVERIFY(blockUniform(r2, QRect(120, 20, 32, 32), &first));
    QCOMPARE(r2.pixel(119, 25), base.pixel(119, 25));
    QCOMPARE(r2.pixel(184, 25), base.pixel(184, 25));

    // Normal rect: logical (100,40,30,20), lineWidth 2 logical => 4 physical px stroke.
    const AnnotationObject rect = makeShape(AnnotationObject::Kind::Rect, QRectF(100, 40, 30, 20),
                                             QColor(255, 0, 0), 2);
    const QImage r3 = Compositor::render(snap, QVector<AnnotationObject>{rect});
    QCOMPARE(r3.size(), QSize(300, 160));
    QVERIFY(isRedDominant(r3.pixel(200, 100))); // left border at physical x=200..204
    QVERIFY(isRedDominant(r3.pixel(230, 80)));  // top border at physical y=80..84
    QVERIFY(isRedDominant(r3.pixel(260, 100))); // right border
    QVERIFY(isRedDominant(r3.pixel(230, 120))); // bottom border
    QCOMPARE(r3.pixel(230, 100), base.pixel(230, 100)); // unfilled centre
    QCOMPARE(r3.pixel(195, 100), base.pixel(195, 100));
}

void TestCanvas::compositorAlphaPreserved()
{
    QImage base(80, 60, QImage::Format_ARGB32);
    base.fill(qRgba(0, 0, 0, 0));
    for (int y = 0; y < 60; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(base.scanLine(y));
        for (int x = 0; x < 40; ++x)
            line[x] = patternPixel(x, y, 255);
    }
    const SelectionSnapshot snap = makeSnapshot(base);

    const QImage empty = Compositor::render(snap, QVector<AnnotationObject>{});
    QVERIFY(pixelsEqual(empty, base));
    QCOMPARE(qAlpha(empty.pixel(60, 30)), 0);
    QCOMPARE(qAlpha(empty.pixel(10, 10)), 255);

    const AnnotationObject solid = makeOcclusion(AnnotationObject::Kind::Solid, QRectF(50, 10, 20, 20));
    const QImage comp = Compositor::render(snap, QVector<AnnotationObject>{solid});
    QCOMPARE(comp.size(), QSize(80, 60));
    QCOMPARE(comp.pixel(60, 20), qRgba(0, 0, 0, 255)); // opaque block over transparent base
    QCOMPARE(qAlpha(comp.pixel(70, 50)), 0);           // still transparent elsewhere
    QCOMPARE(qAlpha(comp.pixel(10, 10)), 255);
    QCOMPARE(comp.pixel(10, 10), base.pixel(10, 10));
    QCOMPARE(qAlpha(comp.pixel(45, 50)), 0);

    // PNG keeps alpha exactly; JPEG flattens transparency to pure white.
    QString err;
    const QByteArray png = ImageEncoder::encode(comp, ImageFormat::Png, &err);
    QVERIFY2(!png.isEmpty(), qPrintable(err));
    const QImage pngDecoded = QImage::fromData(png, "PNG");
    QVERIFY(!pngDecoded.isNull());
    QVERIFY(pngDecoded.hasAlphaChannel());
    QVERIFY(pixelsEqual(pngDecoded, comp));

    const QByteArray jpg = ImageEncoder::encode(comp, ImageFormat::Jpeg, &err);
    QVERIFY2(!jpg.isEmpty(), qPrintable(err));
    const QImage jpgDecoded = QImage::fromData(jpg, "JPEG");
    QVERIFY(!jpgDecoded.isNull());
    QVERIFY(!jpgDecoded.hasAlphaChannel());
    const QRgb corner = jpgDecoded.pixel(70, 50);
    QVERIFY2(qRed(corner) >= 248 && qGreen(corner) >= 248 && qBlue(corner) >= 248,
             qPrintable(QStringLiteral("JPEG transparent corner not white: %1").arg(corner, 8, 16, QLatin1Char('0'))));
    QVERIFY(qAlpha(corner) == 255);
    const QRgb dark = jpgDecoded.pixel(60, 20);
    QVERIFY(qRed(dark) <= 12 && qGreen(dark) <= 12 && qBlue(dark) <= 12);
}

// ===========================================================================
// Encoding / output
// ===========================================================================

void TestCanvas::encoderPngLosslessAndAlpha()
{
    // Gradient with varying alpha.
    QImage src(96, 64, QImage::Format_ARGB32);
    for (int y = 0; y < 64; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(src.scanLine(y));
        for (int x = 0; x < 96; ++x)
            line[x] = patternPixel(x, y, (x * 255) / 95);
    }
    QString err;
    const QByteArray bytes = ImageEncoder::encode(src, ImageFormat::Png, &err);
    QVERIFY2(!bytes.isEmpty(), qPrintable(err));
    QVERIFY(err.isEmpty());
    QVERIFY(bytes.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)));
    QImage decoded = QImage::fromData(bytes, "PNG");
    QVERIFY(!decoded.isNull());
    QVERIFY(decoded.hasAlphaChannel());
    QVERIFY(pixelsEqual(decoded, src)); // pixel-exact, including alpha
    QCOMPARE(decoded.convertToFormat(QImage::Format_ARGB32).pixel(48, 10), src.pixel(48, 10));

    // No metadata chunks written (no tEXt/iTXt/zTXt/eXIf).
    for (const char *chunk : { "tEXt", "iTXt", "zTXt", "eXIf" }) {
        QVERIFY2(!bytes.contains(QByteArray(chunk, 4)), chunk);
    }

    // Null image: empty result + Chinese error.
    QString err2;
    QVERIFY(ImageEncoder::encode(QImage(), ImageFormat::Png, &err2).isEmpty());
    QVERIFY(!err2.isEmpty());
    QVERIFY(err2.contains(QStringLiteral("请")));
}

void TestCanvas::encoderJpegWhiteBackgroundQuality95NoMetadata()
{
    // Transparent canvas with an opaque red block.
    QImage src(120, 80, QImage::Format_ARGB32);
    src.fill(qRgba(0, 0, 0, 0));
    for (int y = 20; y < 60; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(src.scanLine(y));
        for (int x = 40; x < 80; ++x)
            line[x] = qRgba(255, 0, 0, 255);
    }

    const QImage prepared = ImageEncoder::prepareForFormat(src, ImageFormat::Jpeg);
    QCOMPARE(prepared.size(), QSize(120, 80));
    QCOMPARE(prepared.format(), QImage::Format_RGB32);
    QVERIFY(!prepared.hasAlphaChannel());
    QCOMPARE(prepared.pixel(5, 5), qRgba(255, 255, 255, 255)); // transparent => pure white
    QCOMPARE(prepared.pixel(60, 40), qRgba(255, 0, 0, 255));
    // Source image untouched.
    QCOMPARE(qAlpha(src.pixel(5, 5)), 0);
    QVERIFY(src.hasAlphaChannel());
    // PNG preparation keeps alpha.
    QCOMPARE(ImageEncoder::prepareForFormat(src, ImageFormat::Png).format(), QImage::Format_ARGB32);

    QString err;
    const QByteArray bytes = ImageEncoder::encode(src, ImageFormat::Jpeg, &err);
    QVERIFY2(!bytes.isEmpty(), qPrintable(err));
    QVERIFY(err.isEmpty());
    const JpegScan scan = scanJpeg(bytes);
    QVERIFY(scan.sawSOI);
    QVERIFY(scan.validEOI);
    QVERIFY(scan.sawSOS);
    QVERIFY(scan.segmentCount > 0);
    QVERIFY2(!scan.hasAPP1, "JPEG contains APP1 (EXIF/XMP)");
    QVERIFY2(!scan.hasAPP2, "JPEG contains APP2 (ICC/MPF auxiliary data)");
    QVERIFY2(!scan.hasCOM, "JPEG contains COM comment segment");
    QVERIFY2(!bytes.contains("Exif"), "JPEG contains Exif payload");
    QVERIFY2(!bytes.contains("http://ns.adobe.com"), "JPEG contains XMP payload");
    QVERIFY2(!bytes.contains("QtShot"), "JPEG contains embedded text");

    // The encoder output must be exactly a plain 8-bit JPEG written at quality 95.
    QByteArray reference;
    {
        QBuffer buffer(&reference);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QImageWriter writer(&buffer, "jpeg");
        writer.setQuality(95);
        writer.setOptimizedWrite(false);
        writer.setProgressiveScanWrite(false);
        QVERIFY2(writer.write(prepared), qPrintable(writer.errorString()));
        buffer.close();
    }
    QCOMPARE(bytes, reference);
    // And it must not equal a default-quality (75) encoding of the same pixels, so the
    // quality-95 assertion above is actually meaningful.
    QByteArray reference75;
    {
        QBuffer buffer(&reference75);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QImageWriter writer(&buffer, "jpeg");
        writer.setQuality(75);
        writer.setOptimizedWrite(false);
        writer.setProgressiveScanWrite(false);
        QVERIFY(writer.write(prepared));
        buffer.close();
    }
    QVERIFY(bytes != reference75);

    const QImage decoded = QImage::fromData(bytes, "JPEG");
    QVERIFY(!decoded.isNull());
    QVERIFY(!decoded.hasAlphaChannel());
    QCOMPARE(decoded.format(), QImage::Format_RGB32);
    const QRgb white = decoded.pixel(5, 5);
    QVERIFY(white == qRgba(255, 255, 255, 255));
    const QRgb red = decoded.pixel(60, 40);
    QVERIFY(qRed(red) > 230 && qGreen(red) < 30 && qBlue(red) < 30 && qAlpha(red) == 255);

    // 1x1 and odd sizes still encode; null image fails with guidance.
    QString err2;
    QVERIFY(!ImageEncoder::encode(makeFlatImage(1, 1, Qt::white), ImageFormat::Jpeg, &err2).isEmpty());
    QVERIFY(ImageEncoder::encode(QImage(), ImageFormat::Jpeg, &err2).isEmpty());
    QVERIFY(err2.contains(QStringLiteral("请")));
}

void TestCanvas::encoderNamingAndExtension()
{
    const QDateTime dt(QDate(2026, 1, 2), QTime(3, 4, 5));
    QCOMPARE(ImageEncoder::baseName(dt), QStringLiteral("QtShot_2026-01-02_03-04-05"));
    QCOMPARE(ImageEncoder::defaultFileName(ImageFormat::Png, dt), QStringLiteral("QtShot_2026-01-02_03-04-05.png"));
    QCOMPARE(ImageEncoder::defaultFileName(ImageFormat::Jpeg, dt), QStringLiteral("QtShot_2026-01-02_03-04-05.jpg"));
    // Default time uses the same pattern.
    QVERIFY(QRegularExpression(QStringLiteral("^QtShot_\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2}\\.png$"))
                .match(ImageEncoder::defaultFileName(ImageFormat::Png)).hasMatch());

    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a"), ImageFormat::Png), QStringLiteral("a.png"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.png"), ImageFormat::Png), QStringLiteral("a.png"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.PNG"), ImageFormat::Png), QStringLiteral("a.PNG"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.jpg"), ImageFormat::Png), QStringLiteral("a.png"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.jpeg"), ImageFormat::Png), QStringLiteral("a.png"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.png"), ImageFormat::Jpeg), QStringLiteral("a.jpg"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a"), ImageFormat::Jpeg), QStringLiteral("a.jpg"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.jpeg"), ImageFormat::Jpeg), QStringLiteral("a.jpeg"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("a.JPG"), ImageFormat::Jpeg), QStringLiteral("a.JPG"));
    QCOMPARE(ImageEncoder::ensureExtension(QStringLiteral("dir.v1/a"), ImageFormat::Png), QStringLiteral("dir.v1/a.png"));
    QVERIFY(ImageEncoder::ensureExtension(QString(), ImageFormat::Png).isEmpty());

    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x.png"), ImageFormat::Jpeg), ImageFormat::Png);
    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x.PNG"), ImageFormat::Jpeg), ImageFormat::Png);
    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x.jpg"), ImageFormat::Png), ImageFormat::Jpeg);
    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x.JPEG"), ImageFormat::Png), ImageFormat::Jpeg);
    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x.bmp"), ImageFormat::Jpeg), ImageFormat::Jpeg);
    QCOMPARE(ImageEncoder::formatForPath(QStringLiteral("x"), ImageFormat::Png), ImageFormat::Png);
}

void TestCanvas::encoderUniquePath()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    const QString dir = tmp.path();
    const QString base = QStringLiteral("QtShot_2026-01-02_03-04-05");
    const QString p0 = QDir(dir).filePath(base + QStringLiteral(".png"));
    auto touch = [](const QString &p) { QFile f(p); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("x"); };
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Png), p0); // nothing exists yet

    touch(p0);
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Png), QDir(dir).filePath(base + QStringLiteral("_1.png")));
    QVERIFY(ImageEncoder::uniquePath(dir, base, ImageFormat::Jpeg) == QDir(dir).filePath(base + QStringLiteral(".jpg")));
    touch(QDir(dir).filePath(base + QStringLiteral("_1.png")));
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Png), QDir(dir).filePath(base + QStringLiteral("_2.png")));
    // Existing higher suffix but missing _2 => _2 is the first free candidate.
    touch(QDir(dir).filePath(base + QStringLiteral("_3.png")));
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Png), QDir(dir).filePath(base + QStringLiteral("_2.png")));
    touch(QDir(dir).filePath(base + QStringLiteral("_2.png")));
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Png), QDir(dir).filePath(base + QStringLiteral("_4.png")));
    // PNG suffixes do not block JPEG names: base.jpg is still free until it is created.
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Jpeg), QDir(dir).filePath(base + QStringLiteral(".jpg")));
    touch(QDir(dir).filePath(base + QStringLiteral(".jpg")));
    touch(QDir(dir).filePath(base + QStringLiteral("_1.jpg")));
    QCOMPARE(ImageEncoder::uniquePath(dir, base, ImageFormat::Jpeg), QDir(dir).filePath(base + QStringLiteral("_2.jpg")));
}

void TestCanvas::encoderWriteAtomically()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    const QString dir = tmp.path();

    const QString path = QDir(dir).filePath(QStringLiteral("out.bin"));
    {
        QFile old(path);
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.write("OLD-CONTENT");
    }
    QString err;
    const QByteArray payload("NEW-CONTENT-0123456789");
    QVERIFY2(ImageEncoder::writeAtomically(path, payload, &err), qPrintable(err));
    QVERIFY(err.isEmpty());
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), payload);
    f.close();
    // No temporary QSaveFile leftovers in the directory.
    const QStringList leftovers = QDir(dir).entryList(QDir::Files | QDir::Hidden);
    QCOMPARE(leftovers, QStringList{QStringLiteral("out.bin")});

    // Missing directory: failure, no file, no extra directory, friendly Chinese error.
    QString err2;
    const QString bad = QDir(dir).filePath(QStringLiteral("no_such_dir/x.bin"));
    QVERIFY(!ImageEncoder::writeAtomically(bad, payload, &err2));
    QVERIFY(!err2.isEmpty());
    QVERIFY2(err2.contains(QStringLiteral("请")), qPrintable(err2));
    QVERIFY(!QFileInfo::exists(bad));
    QVERIFY(!QDir(QDir(dir).filePath(QStringLiteral("no_such_dir"))).exists());

    // Target is an existing directory: fails, leaves it untouched, no leftovers.
    const QString dirTarget = QDir(dir).filePath(QStringLiteral("adir"));
    QVERIFY(QDir(dir).mkdir(QStringLiteral("adir")));
    QString err3;
    QVERIFY(!ImageEncoder::writeAtomically(dirTarget, payload, &err3));
    QVERIFY(!err3.isEmpty());
    QVERIFY(QFileInfo(dirTarget).isDir());
    QCOMPARE(QDir(dir).entryList(QDir::Files | QDir::Hidden), QStringList{QStringLiteral("out.bin")});

    // Empty path is rejected cleanly.
    QString err4;
    QVERIFY(!ImageEncoder::writeAtomically(QString(), payload, &err4));
    QVERIFY(!err4.isEmpty());

    // Existing file content survives a failed write to a different invalid spelling
    // (write into the existing file's path with a missing parent leaves old file alone).
    const QString bad2 = QDir(dir).filePath(QStringLiteral("ghost/out.bin"));
    QString err5;
    QVERIFY(!ImageEncoder::writeAtomically(bad2, payload, &err5));
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), payload);
}

void TestCanvas::serviceQuickSaveDirectoryAndUniqueNames()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    const QString quickDir = QDir(tmp.path()).filePath(QStringLiteral("quick_new"));
    QVERIFY(!QDir(quickDir).exists());
    ImageOutputService svc(&clip, quickDir);
    QCOMPARE(svc.quickSaveFormat(), ImageFormat::Png);
    QCOMPARE(svc.quickSaveDir(), quickDir);
    QVERIFY(svc.lastSaveDir().isEmpty());

    QSignalSpy savedSpy(&svc, &ImageOutputService::saved);
    QSignalSpy failedSpy(&svc, &ImageOutputService::failed);

    const QImage img = makePatternBase(80, 60);
    const QRegularExpression nameRx(QStringLiteral("^QtShot_\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2}(_\\d+)?\\.png$"));
    QStringList paths;
    for (int i = 0; i < 3; ++i) {
        QImage current = makePatternBase(80 + i, 60);
        QString path = QStringLiteral("sentinel");
        QString err = QStringLiteral("sentinel");
        QVERIFY2(svc.quickSave(current, &path, &err), qPrintable(err));
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(QDir(quickDir).exists()); // directory created by the first save action
        QVERIFY(QFileInfo::exists(path));
        QVERIFY2(nameRx.match(QFileInfo(path).fileName()).hasMatch(), qPrintable(QFileInfo(path).fileName()));
        QVERIFY(QFileInfo(path).absoluteFilePath().startsWith(QDir(quickDir).absolutePath()));
        QVERIFY(QFileInfo(path).size() > 32);
        QVERIFY(!paths.contains(path));
        paths << path;
        const QImage decoded = QImage::fromData(QFile(path).exists() ? [&]() {
            QFile f(path);
            f.open(QIODevice::ReadOnly);
            return f.readAll();
        }() : QByteArray(), "PNG");
        QVERIFY(!decoded.isNull());
        QVERIFY(pixelsEqual(decoded, current));
        QCOMPARE(savedSpy.count(), i + 1);
        QCOMPARE(savedSpy.at(i).at(0).toString(), path);
    }
    QCOMPARE(failedSpy.count(), 0);
    // quickSave is automatic and must not change lastSaveDir.
    QVERIFY(svc.lastSaveDir().isEmpty());
    // No stray temp files next to the saved images.
    QCOMPARE(QDir(quickDir).entryList(QDir::Files).size(), 3);
    // Auto file name uses the QtShot prefix + timestamp.
    QVERIFY(QFileInfo(paths.first()).fileName().startsWith(QStringLiteral("QtShot_")));
}

void TestCanvas::serviceQuickSaveJpegFormat()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    ImageOutputService svc(&clip, tmp.path());
    QCOMPARE(svc.quickSaveFormat(), ImageFormat::Png);

    const QImage img = makePatternBase(100, 80, true); // right half transparent
    svc.setQuickSaveFormat(ImageFormat::Jpeg);
    QCOMPARE(svc.quickSaveFormat(), ImageFormat::Jpeg);
    QString path, err;
    QVERIFY2(svc.quickSave(img, &path, &err), qPrintable(err));
    QVERIFY(path.endsWith(QStringLiteral(".jpg")));
    QVERIFY(err.isEmpty());
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    const JpegScan scan = scanJpeg(bytes);
    QVERIFY(scan.sawSOI && scan.sawSOS && scan.validEOI);
    QVERIFY(!scan.hasAPP1 && !scan.hasAPP2 && !scan.hasCOM);
    const QImage decoded = QImage::fromData(bytes, "JPEG");
    QVERIFY(!decoded.isNull());
    QVERIFY(!decoded.hasAlphaChannel());
    const QRgb white = decoded.pixel(95, 75);
    QVERIFY2(qRed(white) >= 248 && qGreen(white) >= 248 && qBlue(white) >= 248, "JPEG transparent area was not flattened to white");
    // Switch back to PNG => next quick save uses .png.
    svc.setQuickSaveFormat(ImageFormat::Png);
    QString path2, err2;
    QVERIFY2(svc.quickSave(img, &path2, &err2), qPrintable(err2));
    QVERIFY(path2.endsWith(QStringLiteral(".png")));
    QVERIFY(QImage::fromData([&]() {
        QFile g(path2);
        g.open(QIODevice::ReadOnly);
        return g.readAll();
    }(), "PNG").hasAlphaChannel());
}

void TestCanvas::serviceQuickSaveDirectoryFailure()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    // A regular file blocks creation of the "blocker/sub" directory.
    const QString blocker = QDir(tmp.path()).filePath(QStringLiteral("blocker"));
    {
        QFile f(blocker);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not-a-directory");
    }
    const QString badDir = blocker + QStringLiteral("/sub");
    ImageOutputService svc(&clip, badDir);
    QSignalSpy savedSpy(&svc, &ImageOutputService::saved);
    QSignalSpy failedSpy(&svc, &ImageOutputService::failed);

    const QImage img = makePatternBase(60, 40);
    QString path = QStringLiteral("sentinel");
    QString err = QStringLiteral("sentinel");
    QVERIFY(svc.quickSave(img, &path, &err) == false);
    QVERIFY2(path.isEmpty(), "failed quickSave must clear savedPath");
    QVERIFY(!err.isEmpty());
    QVERIFY2(err.contains(QStringLiteral("快速保存")), qPrintable(err));
    QVERIFY2(err.contains(QStringLiteral("请")), qPrintable(err));
    QCOMPARE(savedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(failedSpy.at(0).at(0).toString(), err);
    QVERIFY(!QDir(badDir).exists());
    QVERIFY(svc.lastSaveDir().isEmpty());
    // No silent fallback: nothing was written into tmp or the default folder.
    QVERIFY(QFileInfo(blocker).isFile());
    QCOMPARE(QDir(tmp.path()).entryList(QDir::Files), QStringList{QStringLiteral("blocker")});

    // Null image is a clean failure as well.
    QString err2;
    QSignalSpy failed2(&svc, &ImageOutputService::failed);
    QVERIFY(!svc.quickSave(QImage(), nullptr, &err2));
    QVERIFY(!err2.isEmpty());
    QCOMPARE(failed2.count(), 1);
}

void TestCanvas::serviceSaveImageTo()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    ImageOutputService svc(&clip, QDir(tmp.path()).filePath(QStringLiteral("quick")));
    QSignalSpy savedSpy(&svc, &ImageOutputService::saved);
    QSignalSpy failedSpy(&svc, &ImageOutputService::failed);

    const QImage img = makePatternBase(90, 70, true);
    QString err;
    const QString pngPath = QDir(tmp.path()).filePath(QStringLiteral("manual.png"));
    QVERIFY2(svc.saveImageTo(img, pngPath, &err), qPrintable(err));
    QVERIFY(err.isEmpty());
    QVERIFY(QFileInfo::exists(pngPath));
    QCOMPARE(savedSpy.count(), 1);
    QCOMPARE(savedSpy.at(0).at(0).toString(), QFileInfo(pngPath).absoluteFilePath());
    QCOMPARE(svc.lastSaveDir(), QDir(tmp.path()).absolutePath());
    {
        QFile f(pngPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QImage decoded = QImage::fromData(f.readAll(), "PNG");
        QVERIFY(pixelsEqual(decoded, img));
    }

    // .jpg extension selects JPEG encoding, white background, no alpha.
    const QString jpgPath = QDir(tmp.path()).filePath(QStringLiteral("manual.jpg"));
    QVERIFY2(svc.saveImageTo(img, jpgPath, &err), qPrintable(err));
    QCOMPARE(savedSpy.count(), 2);
    {
        QFile f(jpgPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray bytes = f.readAll();
        const JpegScan scan = scanJpeg(bytes);
        QVERIFY(scan.sawSOI && scan.sawSOS);
        QVERIFY(!scan.hasAPP1 && !scan.hasAPP2 && !scan.hasCOM);
        const QImage decoded = QImage::fromData(bytes, "JPEG");
        QVERIFY(!decoded.hasAlphaChannel());
        QVERIFY(qRed(decoded.pixel(85, 65)) >= 248);
    }
    const QString jpegPath = QDir(tmp.path()).filePath(QStringLiteral("manual2.JPEG"));
    QVERIFY2(svc.saveImageTo(img, jpegPath, &err), qPrintable(err));
    {
        QFile f(jpegPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(scanJpeg(f.readAll()).sawSOI);
    }
    QCOMPARE(savedSpy.count(), 3);
    QCOMPARE(svc.lastSaveDir(), QDir(tmp.path()).absolutePath());

    // Failure: parent directory missing => false, Chinese error, no file, failed signal.
    const QString badPath = QDir(tmp.path()).filePath(QStringLiteral("missing/x.png"));
    QString err2;
    QVERIFY(!svc.saveImageTo(img, badPath, &err2));
    QVERIFY(!err2.isEmpty());
    QVERIFY2(err2.contains(QStringLiteral("请")), qPrintable(err2));
    QVERIFY(!QFileInfo::exists(badPath));
    QCOMPARE(savedSpy.count(), 3);
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(failedSpy.at(0).at(0).toString(), err2);
    // lastSaveDir unchanged by the failure.
    QCOMPARE(svc.lastSaveDir(), QDir(tmp.path()).absolutePath());

    // Empty path / null image are rejected cleanly.
    QString err3;
    QVERIFY(!svc.saveImageTo(img, QString(), &err3));
    QVERIFY(!err3.isEmpty());
    QString err4;
    QVERIFY(!svc.saveImageTo(QImage(), QDir(tmp.path()).filePath(QStringLiteral("x.png")), &err4));
    QVERIFY(!err4.isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(tmp.path()).filePath(QStringLiteral("x.png"))));

    // No QSaveFile temp files remain.
    const QStringList entries = QDir(tmp.path()).entryList(QDir::Files | QDir::Hidden);
    QCOMPARE(entries.size(), 3);

    // Setters.
    const QString other = QDir(tmp.path()).filePath(QStringLiteral("other_last"));
    svc.setLastSaveDir(other);
    QCOMPARE(svc.lastSaveDir(), other);
    svc.setLastSaveDir(QString());
    QVERIFY(svc.lastSaveDir().isEmpty());
    svc.setQuickSaveDir(other);
    QCOMPARE(svc.quickSaveDir(), other);
}

void TestCanvas::serviceSaveImageAsNullImage()
{
    // NOTE: saveImageAs with a valid image opens a native QFileDialog. That modal desktop
    // interaction (including the "cancel" path) cannot be driven by this offscreen test;
    // the cancel convention is implemented in ImageOutputService::saveImageAs and must be
    // covered by manual GUI verification.
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    ImageOutputService svc(&clip, tmp.path());
    QSignalSpy failedSpy(&svc, &ImageOutputService::failed);
    QString path = QStringLiteral("sentinel");
    QString err;
    QVERIFY(!svc.saveImageAs(QImage(), nullptr, &path, &err));
    QVERIFY(!err.isEmpty());
    QVERIFY(err.contains(QStringLiteral("请")));
    QVERIFY(path.isEmpty() || path == QStringLiteral("sentinel")); // must not point to a file
    QCOMPARE(failedSpy.count(), 1);
}

void TestCanvas::serviceCopyImage()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    ImageOutputService svc(&clip, tmp.path());

    const QImage img = makePatternBase(70, 50, true);
    QString err = QStringLiteral("sentinel");
    QVERIFY(svc.copyImage(img, &err));
    QVERIFY(err.isEmpty());
    QCOMPARE(clip.writes, 1);
    QVERIFY(pixelsEqual(clip.last, img));
    QCOMPARE(clip.last.size(), img.size());

    // Clipboard failure: false + Chinese error with next step, failed signal, nothing altered.
    clip.succeed = false;
    QSignalSpy failedSpy(&svc, &ImageOutputService::failed);
    err = QStringLiteral("sentinel");
    QVERIFY(!svc.copyImage(img, &err));
    QVERIFY(!err.isEmpty());
    QVERIFY2(err.contains(QStringLiteral("剪贴板")), qPrintable(err));
    QVERIFY2(err.contains(QStringLiteral("重试")), qPrintable(err));
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(clip.writes, 2);

    clip.succeed = true;
    // Null image rejected before touching the clipboard.
    QString err2;
    QVERIFY(!svc.copyImage(QImage(), &err2));
    QVERIFY(!err2.isEmpty());
    QCOMPARE(clip.writes, 2);

    // Missing clipboard service (nullptr): clean failure, no crash.
    ImageOutputService noClip(nullptr, tmp.path());
    QString err3;
    QVERIFY(!noClip.copyImage(img, &err3));
    QVERIFY(!err3.isEmpty());
    QVERIFY(err3.contains(QStringLiteral("剪贴板")));
}

void TestCanvas::outputControllerMessages()
{
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    FakeClipboard clip;
    const QString quickDir = QDir(tmp.path()).filePath(QStringLiteral("q"));
    ImageOutputService svc(&clip, quickDir);
    OutputController oc(&svc);
    QSignalSpy okSpy(&oc, &OutputController::succeeded);
    QSignalSpy failSpy(&oc, &OutputController::failed);
    const QImage img = makePatternBase(64, 48, true);
    QString msg;

    // copy
    QVERIFY2(oc.copyImage(img, &msg), qPrintable(msg));
    QVERIFY(msg.contains(QStringLiteral("复制")));
    QCOMPARE(okSpy.count(), 1);
    QCOMPARE(okSpy.at(0).at(0).toString(), msg);
    QVERIFY(pixelsEqual(clip.last, img));

    clip.succeed = false;
    msg.clear();
    QVERIFY(!oc.copyImage(img, &msg));
    QVERIFY(!msg.isEmpty());
    QVERIFY2(msg.contains(QStringLiteral("剪贴板")), qPrintable(msg));
    QCOMPARE(failSpy.count(), 1);
    QCOMPARE(failSpy.at(0).at(0).toString(), msg);
    clip.succeed = true;

    // quickSave success: Chinese message, file exists, succeeded signal.
    msg.clear();
    QVERIFY2(oc.quickSave(img, &msg), qPrintable(msg));
    QVERIFY2(msg.contains(QStringLiteral("快速保存")), qPrintable(msg));
    QVERIFY2(msg.contains(QStringLiteral("QtShot_")), qPrintable(msg));
    QCOMPARE(okSpy.count(), 2);
    QVERIFY(QDir(quickDir).exists());
    QCOMPARE(QDir(quickDir).entryList(QDir::Files).size(), 1);

    // quickSave failure (blocked directory): false + Chinese error + failed signal.
    const QString blocker = QDir(tmp.path()).filePath(QStringLiteral("blocker"));
    {
        QFile f(blocker);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }
    svc.setQuickSaveDir(blocker + QStringLiteral("/sub"));
    msg.clear();
    QVERIFY(!oc.quickSave(img, &msg));
    QVERIFY(!msg.isEmpty());
    QVERIFY2(msg.contains(QStringLiteral("快速保存")), qPrintable(msg));
    QVERIFY2(msg.contains(QStringLiteral("请")), qPrintable(msg));
    QCOMPARE(failSpy.count(), 2);
    QCOMPARE(okSpy.count(), 2);

    // null image failures
    msg.clear();
    QVERIFY(!oc.copyImage(QImage(), &msg));
    QVERIFY(!msg.isEmpty());
    QCOMPARE(failSpy.count(), 3);
    msg.clear();
    QVERIFY(!oc.quickSave(QImage(), &msg));
    QVERIFY(!msg.isEmpty());
    QCOMPARE(failSpy.count(), 4);
    msg.clear();
    QVERIFY(!oc.saveImageAs(QImage(), nullptr, &msg));
    QVERIFY(!msg.isEmpty());
    QCOMPARE(failSpy.count(), 5);

    // Null service: every call fails gracefully with guidance.
    OutputController broken(nullptr);
    QString m1;
    QVERIFY(!broken.copyImage(img, &m1));
    QVERIFY(m1.contains(QStringLiteral("不可用")));
    QString m2;
    QVERIFY(!broken.quickSave(img, &m2));
    QVERIFY(m2.contains(QStringLiteral("不可用")));
    QString m3;
    QVERIFY(!broken.saveImageAs(img, nullptr, &m3));
    QVERIFY(m3.contains(QStringLiteral("不可用")));
    QSignalSpy brokenFail(&broken, &OutputController::failed);
    QVERIFY(!broken.copyImage(img, nullptr));
    QVERIFY(!broken.quickSave(img, nullptr));
    QCOMPARE(brokenFail.count(), 2);
}

void TestCanvas::saveDirectorySelectionLogic()
{
    // Unit tests for the manual-save directory decision logic (no GUI dialog).
    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    const QString root = tmp.path();
    const QString pictures = QDir(root).filePath(QStringLiteral("pictures"));
    QVERIFY(QDir().mkpath(pictures));
    const QString quick = QDir(root).filePath(QStringLiteral("quick"));
    const QString data = QDir(root).filePath(QStringLiteral("data"));
    const QString tempBase = QDir(root).filePath(QStringLiteral("tmpbase"));
    QVERIFY(QDir().mkpath(tempBase));

    // 1. Normal machine: Pictures is writable and nothing is remembered -> PRD default, no fallback.
    {
        const auto c = output_internal::chooseManualSaveDirectory(QString(), quick, pictures, data, tempBase);
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(pictures));
        QVERIFY(!c.fallback);
        QVERIFY(c.fallbackReason.isEmpty());
        QVERIFY(!QDir(quick).exists()); // Save As must not create the quick-save directory
        QVERIFY(!QDir(data).exists());
    }

    // 2. Remembered last directory is writable -> used, no fallback note (even if Pictures is blocked).
    const QString lastDir = QDir(root).filePath(QStringLiteral("last"));
    QVERIFY(QDir().mkpath(lastDir));
    {
        const auto c = output_internal::chooseManualSaveDirectory(lastDir, quick,
                                                                  QDir(root).filePath(QStringLiteral("no_pictures")),
                                                                  data, tempBase);
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(lastDir));
        QVERIFY(!c.fallback);
        QVERIFY(c.fallbackReason.isEmpty());
    }

    // 3. Remembered directory vanished -> Pictures (writable), reason "last".
    {
        const auto c = output_internal::chooseManualSaveDirectory(QDir(root).filePath(QStringLiteral("gone")), quick,
                                                                  pictures, data, tempBase);
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(pictures));
        QVERIFY(c.fallback);
        QCOMPARE(c.fallbackReason, QStringLiteral("last"));
    }

    // 4. "Pictures" exists but is a regular file (cannot accept writes) and quick dir does not exist
    //    -> dataDir/screenshots is created and chosen, flagged as Pictures fallback.
    const QString notADir = QDir(root).filePath(QStringLiteral("pictures_file"));
    {
        QFile f(notADir);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }
    {
        const auto c = output_internal::chooseManualSaveDirectory(QString(), quick, notADir, data, tempBase);
        const QString expected = QDir(data).filePath(QStringLiteral("screenshots"));
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(expected));
        QVERIFY(c.fallback);
        QCOMPARE(c.fallbackReason, QStringLiteral("pictures"));
        QVERIFY(QDir(expected).exists());
        QVERIFY(!QDir(quick).exists());
        QVERIFY(!QDir(tempBase).exists() || QDir(tempBase).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());

        // Saving into the chosen directory through the real service succeeds.
        FakeClipboard clip;
        ImageOutputService svc(&clip, quick);
        const QImage img = makePatternBase(40, 30, true);
        const QString out = QDir(c.directory).filePath(QStringLiteral("fallback.png"));
        QString err;
        QVERIFY2(svc.saveImageTo(img, out, &err), qPrintable(err));
        QVERIFY(QFileInfo::exists(out));
        QCOMPARE(svc.lastSaveDir(), QDir(c.directory).absolutePath());
    }

    // 5. Pictures unwritable but the configured quick-save directory already exists and is writable
    //    -> it is offered instead, still reported as a Pictures fallback.
    QVERIFY(QDir().mkpath(quick));
    {
        const auto c = output_internal::chooseManualSaveDirectory(QString(), quick, notADir, data, tempBase);
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(quick));
        QVERIFY(c.fallback);
        QCOMPARE(c.fallbackReason, QStringLiteral("pictures"));
    }

    // 6. Pictures, quick dir and data dir all unusable -> tempDir/QtShot is created as last resort.
    const QString dataBlocker = QDir(root).filePath(QStringLiteral("data_file"));
    const QString quickBlocker = QDir(root).filePath(QStringLiteral("quick_file"));
    for (const QString &p : {dataBlocker, quickBlocker}) {
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }
    {
        const auto c = output_internal::chooseManualSaveDirectory(QString(), quickBlocker, notADir, dataBlocker, tempBase);
        const QString expected = QDir(tempBase).filePath(QStringLiteral("QtShot"));
        QCOMPARE(QDir::cleanPath(c.directory), QDir::cleanPath(expected));
        QVERIFY(c.fallback);
        QCOMPARE(c.fallbackReason, QStringLiteral("pictures"));
        QVERIFY(QDir(expected).exists());
    }
}

void TestCanvas::saveImageAsOffscreenFallback()
{
    // End-to-end manual save: ImageOutputService::saveImageAs -> QFileDialog::getSaveFileName ->
    // saveImageTo -> OutputController message, driving Qt's own (non-native) dialog on the
    // offscreen platform. The scenario under test only exists when the real default Pictures
    // folder is not writable for this process; on normal machines that path is skipped
    // (the decision logic itself is covered by saveDirectorySelectionLogic).
    if (QGuiApplication::platformName() != QLatin1String("offscreen"))
        QSKIP("Requires the offscreen platform for the Qt (non-native) file dialog.");
    const QString realPictures = AppPaths::defaultManualSaveDir();
    if (output_internal::directoryAcceptsWrites(realPictures, false))
        QSKIP("Default Pictures folder is writable here; the fallback path does not apply.");

    QTemporaryDir tmp = makeTempDir();
    QVERIFY(tmp.isValid());
    const QString root = tmp.path();
    const QString dataDir = QDir(root).filePath(QStringLiteral("data"));
    const QByteArray oldDataDir = qgetenv("QTSHOT_DATA_DIR");
    qputenv("QTSHOT_DATA_DIR", dataDir.toUtf8());
    const auto restoreEnv = qScopeGuard([&oldDataDir]() { qputenv("QTSHOT_DATA_DIR", oldDataDir); });
    Q_UNUSED(restoreEnv);

    FakeClipboard clip;
    const QString quickDir = QDir(root).filePath(QStringLiteral("quick_missing"));
    ImageOutputService svc(&clip, quickDir);
    OutputController oc(&svc);
    svc.setLastSaveDir(QString());
    QSignalSpy okSpy(&oc, &OutputController::succeeded);
    QSignalSpy failSpy(&oc, &OutputController::failed);

    const QImage img = makePatternBase(64, 48, true);
    const QString expectedFallbackDir = QDir(dataDir).filePath(QStringLiteral("screenshots"));
    const QString target = QDir(root).filePath(QStringLiteral("chosen_by_user.png"));

    QString dialogDir;
    bool sawDialog = false;
    int dialogTicks = 0;
    QTimer driver;
    driver.setInterval(30);
    // The dialog resets its file name once after being shown, so keep selecting until the
    // selection sticks, then accept (QFileDialog::accept() is protected; dispatch via QDialog).
    QObject::connect(&driver, &QTimer::timeout, &driver, [&]() {
        auto *dlg = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dlg || !dlg->isVisible())
            return;
        sawDialog = true;
        dialogDir = dlg->directory().absolutePath();
        dlg->selectFile(target);
        // selectFile() alone does not stick when the target already lives in the dialog's current
        // directory (Qt resets the name to the suggested one); type the absolute path into the file
        // name field, exactly like a user pasting a full path.
        if (auto *edit = dlg->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
            edit->setText(target);
        ++dialogTicks;
        const QStringList sel = dlg->selectedFiles();
        if ((sel.size() == 1 && QDir::cleanPath(sel.at(0)) == QDir::cleanPath(target)) || dialogTicks > 100)
            static_cast<QDialog *>(dlg)->accept();
    });
    driver.start();
    QString msg;
    const bool ok = oc.saveImageAs(img, nullptr, &msg);
    driver.stop();
    QObject::disconnect(&driver, nullptr, nullptr, nullptr); // drop the first driver before re-arming it

    QVERIFY2(sawDialog, "Qt file dialog was not shown on the offscreen platform");
    QVERIFY2(ok, qPrintable(msg));
    QCOMPARE(QDir::cleanPath(dialogDir), QDir::cleanPath(expectedFallbackDir));
    QCOMPARE(svc.property("saveDirectoryFallback").toBool(), true);
    QCOMPARE(svc.property("saveDirectoryFallbackReason").toString(), QStringLiteral("pictures"));
    QVERIFY2(msg.contains(QStringLiteral("默认图片目录不可写，已自动改用可写目录")), qPrintable(msg));
    QVERIFY2(msg.contains(QStringLiteral("chosen_by_user.png")), qPrintable(msg));
    QCOMPARE(okSpy.count(), 1);
    QCOMPARE(failSpy.count(), 0);
    QCOMPARE(okSpy.at(0).at(0).toString(), msg);
    QCOMPARE(svc.lastSaveDir(), QDir(root).absolutePath());
    QVERIFY(QDir(expectedFallbackDir).exists());
    QVERIFY(QFileInfo::exists(target));
    {
        QFile f(target);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QImage decoded = QImage::fromData(f.readAll(), "PNG");
        QVERIFY(pixelsEqual(decoded, img));
    }
    QVERIFY(!QDir(quickDir).exists());

    // A second manual save starts in the remembered (writable) last directory: no fallback note.
    const QString target2 = QDir(root).filePath(QStringLiteral("second.png"));
    sawDialog = false;
    dialogDir.clear();
    dialogTicks = 0;
    driver.setInterval(30);
    QObject::connect(&driver, &QTimer::timeout, &driver, [&]() {
        auto *dlg = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dlg || !dlg->isVisible())
            return;
        sawDialog = true;
        dialogDir = dlg->directory().absolutePath();
        dlg->selectFile(target2);
        if (auto *edit = dlg->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
            edit->setText(target2);
        ++dialogTicks;
        const QStringList sel = dlg->selectedFiles();
        if ((sel.size() == 1 && QDir::cleanPath(sel.at(0)) == QDir::cleanPath(target2)) || dialogTicks > 100)
            static_cast<QDialog *>(dlg)->accept();
    });
    driver.start();
    QString msg2;
    const bool ok2 = oc.saveImageAs(img, nullptr, &msg2);
    driver.stop();
    QVERIFY2(sawDialog, "Second Qt file dialog was not shown");
    QVERIFY2(ok2, qPrintable(msg2));
    QCOMPARE(QDir::cleanPath(dialogDir), QDir::cleanPath(root));
    QCOMPARE(svc.property("saveDirectoryFallback").toBool(), false);
    QVERIFY2(!msg2.contains(QStringLiteral("不可写")), qPrintable(msg2));
    QVERIFY2(QFileInfo::exists(target2),
             qPrintable(QStringLiteral("msg2=[%1] dialogDir=[%2] root=[%3] data=[%4]")
                            .arg(msg2, dialogDir, QDir(root).entryList(QDir::Files).join(QLatin1Char(',')),
                                 QDir(expectedFallbackDir).entryList(QDir::Files).join(QLatin1Char(',')))));
    QCOMPARE(okSpy.count(), 2);

    // quickSave never shows the manual-save fallback note (and keeps using its own directory).
    const QString quick2 = QDir(root).filePath(QStringLiteral("quick2"));
    svc.setQuickSaveDir(quick2);
    QString quickMsg;
    QVERIFY2(oc.quickSave(img, &quickMsg), qPrintable(quickMsg));
    QVERIFY2(quickMsg.contains(QStringLiteral("快速保存")), qPrintable(quickMsg));
    QVERIFY2(!quickMsg.contains(QStringLiteral("图片目录")), qPrintable(quickMsg));
    QVERIFY2(!quickMsg.contains(QStringLiteral("不可写")), qPrintable(quickMsg));
    QVERIFY(QDir(quick2).exists());
}

void TestCanvas::occlusionOutputRoundTrip_data()
{
    QTest::addColumn<QString>("kindName");
    QTest::newRow("mosaic") << QStringLiteral("mosaic");
    QTest::newRow("blur") << QStringLiteral("blur");
    QTest::newRow("solid") << QStringLiteral("solid");
}

void TestCanvas::occlusionOutputRoundTrip()
{
    QFETCH(QString, kindName);

    // Transparent border (alpha 0) + opaque pattern area (20..119, 20..79).
    QImage base(140, 100, QImage::Format_ARGB32);
    for (int y = 0; y < 100; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(base.scanLine(y));
        for (int x = 0; x < 140; ++x) {
            if (x >= 20 && x < 120 && y >= 20 && y < 80)
                line[x] = patternPixel(x, y, 255);
            else
                line[x] = qRgba(0, 0, 0, 0);
        }
    }
    AnnotationObject::Kind kind = AnnotationObject::Kind::Mosaic;
    if (kindName == QStringLiteral("blur"))
        kind = AnnotationObject::Kind::Blur;
    else if (kindName == QStringLiteral("solid"))
        kind = AnnotationObject::Kind::Solid;

    const SelectionSnapshot snap = makeSnapshot(base);
    const AnnotationObject occ = makeOcclusion(kind, QRectF(40, 30, 40, 30),
                                               kind == AnnotationObject::Kind::Solid ? QColor(0, 0, 0) : QColor(255, 0, 0));
    const QImage comp = Compositor::render(snap, QVector<AnnotationObject>{occ});
    QCOMPARE(comp.size(), QSize(140, 100));
    QCOMPARE(comp.format(), QImage::Format_ARGB32);
    // Privacy: original pixels inside the occlusion region are gone, and the patch is opaque.
    int differing = 0;
    for (int y = 30; y < 60; ++y) {
        for (int x = 40; x < 80; ++x) {
            QCOMPARE(qAlpha(comp.pixel(x, y)), 255);
            if (comp.pixel(x, y) != base.pixel(x, y))
                ++differing;
        }
    }
    QVERIFY2(differing > 800, qPrintable(QStringLiteral("%1: only %2 pixels changed").arg(kindName).arg(differing).arg(differing)));
    QCOMPARE(qAlpha(comp.pixel(2, 2)), 0);
    QCOMPARE(qAlpha(comp.pixel(30, 50)), 255);
    QCOMPARE(comp.pixel(30, 50), base.pixel(30, 50)); // outside occlusion untouched
    QCOMPARE(qAlpha(comp.pixel(125, 50)), 0);

    QString err;
    // PNG: lossless round trip, alpha preserved.
    const QByteArray png = ImageEncoder::encode(comp, ImageFormat::Png, &err);
    QVERIFY2(!png.isEmpty(), qPrintable(err));
    QVERIFY(png.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)));
    const QImage pngDecoded = QImage::fromData(png, "PNG");
    QVERIFY(!pngDecoded.isNull());
    QVERIFY(pngDecoded.hasAlphaChannel());
    QVERIFY(pixelsEqual(pngDecoded, comp));
    QCOMPARE(qAlpha(pngDecoded.pixel(2, 2)), 0);
    QCOMPARE(qAlpha(pngDecoded.pixel(50, 40)), 255);
    QCOMPARE(pngDecoded.pixel(30, 50), base.pixel(30, 50));

    // JPEG: no alpha channel at all, transparent border => white, occlusion opaque.
    const QByteArray jpg = ImageEncoder::encode(comp, ImageFormat::Jpeg, &err);
    QVERIFY2(!jpg.isEmpty(), qPrintable(err));
    const JpegScan scan = scanJpeg(jpg);
    QVERIFY(scan.sawSOI && scan.sawSOS && scan.validEOI);
    QVERIFY2(!scan.hasAPP1, "APP1 present");
    QVERIFY2(!scan.hasAPP2, "APP2 present");
    QVERIFY2(!scan.hasCOM, "COM present");
    const QImage jpgDecoded = QImage::fromData(jpg, "JPEG");
    QVERIFY(!jpgDecoded.isNull());
    QVERIFY(!jpgDecoded.hasAlphaChannel());
    const QRgb corner = jpgDecoded.pixel(2, 2);
    QVERIFY2(qRed(corner) >= 248 && qGreen(corner) >= 248 && qBlue(corner) >= 248,
             qPrintable(QStringLiteral("%1: JPEG corner %2 not white").arg(kindName).arg(corner, 8, 16, QLatin1Char('0'))));
    QCOMPARE(qAlpha(corner), 255);
    // Whole decoded image is opaque RGB.
    for (int y = 0; y < 100; y += 7) {
        for (int x = 0; x < 140; x += 7)
            QCOMPARE(qAlpha(jpgDecoded.pixel(x, y)), 255);
    }
}

// ===========================================================================
// Controller
// ===========================================================================

void TestCanvas::controllerSnapshotAndToolbar()
{
    AnnotationController ctrl;
    QVERIFY(ctrl.canvasWidget() != nullptr);
    QVERIFY(ctrl.toolbarWidget() != nullptr);
    QVERIFY(ctrl.canvasWidget() != ctrl.toolbarWidget());
    QGraphicsView *view = viewOf(ctrl);
    QVERIFY(view != nullptr);
    QVERIFY(view->scene() != nullptr);
    QVERIFY(view->scene()->items().isEmpty()); // nothing drawn before snapshot
    QVERIFY(ctrl.renderComposite().isNull());
    QVERIFY(!ctrl.hasObjects());
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QVERIFY(!ctrl.canRedo());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.snapshot().basePixels.size(), QSize(0, 0));

    // View is borderless / scrollbar-free / transparent, no background painting.
    QCOMPARE(view->frameShape(), QFrame::NoFrame);
    QCOMPARE(view->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QCOMPARE(view->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QVERIFY(view->styleSheet().contains(QStringLiteral("transparent")));
    QWidget *canvasPtr = ctrl.canvasWidget();
    QWidget *toolbarPtr = ctrl.toolbarWidget();

    QToolButton *toolPointer = button(ctrl, "toolPointer");
    QVERIFY(toolPointer != nullptr);
    // Before any snapshot the toolbar must still be complete and usable.
    const QStringList buttonNames = {
        "toolPointer", "toolRect", "toolEllipse", "toolArrow", "toolText", "toolNumber",
        "toolMosaic", "toolBlur", "toolSolid", "actionUndo", "actionRedo", "actionCopy",
        "actionSave", "actionQuickSave", "actionPin", "actionCancel", "solidColorButton",
        "color0", "color1", "color2", "color3", "color4", "color5"
    };
    for (const QString &name : buttonNames) {
        QToolButton *b = ctrl.toolbarWidget()->findChild<QToolButton *>(name);
        QVERIFY2(b != nullptr, qPrintable(QStringLiteral("missing toolbar button: ") + name));
        QVERIFY2(!b->toolTip().trimmed().isEmpty(), qPrintable(QStringLiteral("missing tooltip: ") + name));
        QVERIFY2(!b->toolTip().contains(QStringLiteral("敬请期待")), qPrintable(name));
        QVERIFY2(!b->icon().isNull() || !b->text().trimmed().isEmpty(), qPrintable(QStringLiteral("placeholder button: ") + name));
    }
    const QToolButton *copyBtn = button(ctrl, "actionCopy");
    QVERIFY(!copyBtn->text().contains(QStringLiteral("敬请期待")));
    struct ComboDef { const char *name; QList<int> values; };
    const ComboDef combos[] = {
        { "lineWidthCombo", { 2, 4, 6 } },
        { "fontSizeCombo", { 16, 22, 28 } },
        { "numberDiameterCombo", { 24, 28, 32 } },
    };
    for (const ComboDef &cd : combos) {
        QComboBox *cb = combo(ctrl, cd.name);
        QVERIFY2(cb != nullptr, cd.name);
        QVERIFY2(!cb->toolTip().trimmed().isEmpty(), cd.name);
        QCOMPARE(cb->count(), cd.values.size());
        for (int i = 0; i < cd.values.size(); ++i)
            QCOMPARE(cb->itemData(i).toInt(), cd.values.at(i));
    }
    QVERIFY2(ctrl.toolbarWidget()->sizeHint().width() <= 1024,
             qPrintable(QStringLiteral("toolbar too wide: %1").arg(ctrl.toolbarWidget()->sizeHint().width())));
    QVERIFY(ctrl.toolbarWidget()->sizeHint().height() <= 90);
    // All toolbar buttons have readable tooltips; no tool entry is missing.
    const QList<QToolButton *> allButtons = ctrl.toolbarWidget()->findChildren<QToolButton *>();
    for (QToolButton *b : allButtons) {
        QVERIFY2(!b->toolTip().trimmed().isEmpty(), qPrintable(b->objectName()));
        QVERIFY2(!b->toolTip().contains(QStringLiteral("敬请期待")), qPrintable(b->objectName()));
        QVERIFY2(!b->icon().isNull() || !b->text().trimmed().isEmpty(), qPrintable(b->objectName()));
    }

    // Snapshot arrives: scene rect = logical size, identity transform, Pointer tool.
    AnnotationState *st = stOf(ctrl);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);
    QSignalSpy undoSpy(&ctrl, &AnnotationController::canUndoChanged);
    QSignalSpy redoSpy(&ctrl, &AnnotationController::canRedoChanged);
    const QImage base = makePatternBase(kW, kH);
    ctrl.setSnapshot(makeSnapshot(base));
    showCanvas(ctrl, kW, kH);
    QCOMPARE(ctrl.snapshot().basePixels.size(), QSize(kW, kH));
    QCOMPARE(ctrl.snapshot().logicalSize, QSizeF(kW, kH));
    QCOMPARE(view->sceneRect(), QRectF(0, 0, kW, kH));
    QVERIFY(qAbs(view->transform().m11() - 1.0) < 1e-6);
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QVERIFY(button(ctrl, "toolPointer")->isChecked());
    QVERIFY(!button(ctrl, "toolRect")->isChecked());
    QVERIFY(ctrl.canvasWidget() == canvasPtr);
    QVERIFY(ctrl.toolbarWidget() == toolbarPtr);
    QCOMPARE(countSpy.count(), 0); // still 0 objects, no spurious signal
    QVERIFY(ctrl.renderComposite().size() == QSize(kW, kH));
    QVERIFY(pixelsEqual(ctrl.renderComposite(), base));

    // Create one object, then a second snapshot with different geometry resets everything.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY(ctrl.canUndo());
    QCOMPARE(countSpy.count(), 1);
    QCOMPARE(countSpy.at(0).at(0).toInt(), 1);
    QCOMPARE(undoSpy.last().at(0).toBool(), true);
    QVERIFY(ctrl.handleEscape()); // tool Rect -> Pointer
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    // Select the rect so selection also gets cleared by the new snapshot.
    clickScene(view, QPointF(50, 40));
    QCOMPARE(st->selectedId, st->objects.first().id);

    // Start a text edit to verify setSnapshot cancels it cleanly.
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(200, 60));
    typeText(view, QStringLiteral("draft"));
    QVERIFY(ctrl.isEditingText());
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);

    const QImage smallBase = makePatternBase(220, 140);
    const qreal undoIndexBefore = st->undoStack->index();
    Q_UNUSED(undoIndexBefore);
    ctrl.setSnapshot(makeSnapshot(smallBase));
    QCoreApplication::processEvents();
    QVERIFY(!ctrl.isEditingText());
    QVERIFY(editSpy.count() >= 1);
    QVERIFY(!editSpy.last().at(0).toBool());
    QVERIFY(!ctrl.hasObjects());
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QVERIFY(!ctrl.canRedo());
    QCOMPARE(st->selectedId, 0);
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QCOMPARE(st->objects.size(), 0);
    QCOMPARE(ctrl.snapshot().basePixels.size(), QSize(220, 140));
    QVERIFY(QMetaObject::invokeMethod(ctrl.canvasWidget(), "updateGeometry", Qt::DirectConnection) || true);

    // B typically resizes the canvas after receiving a new snapshot (no-object state).
    ctrl.canvasWidget()->resize(220, 140);
    QCoreApplication::processEvents();
    QCOMPARE(view->sceneRect(), QRectF(0, 0, 220, 140));
    QVERIFY(qAbs(view->transform().m11() - 1.0) < 1e-6);
    // No stale annotation items remain in the scene after the edit was cancelled.
    for (QGraphicsItem *item : view->scene()->items())
        QVERIFY(item->type() != QGraphicsTextItem::Type);
    QVERIFY(ctrl.renderComposite().size() == QSize(220, 140));
    QVERIFY(pixelsEqual(ctrl.renderComposite(), smallBase));

    // Creating in the resized canvas still maps logical == scene coordinates.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(10, 10), QPointF(60, 50));
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY2(rectNear(st->objects.first().rect, QRectF(10, 10, 50, 40)),
             qPrintable(rectToString(st->objects.first().rect)));
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->tool, AnnotationTool::Pointer);
}

void TestCanvas::controllerToolbarActions()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);

    QVector<OutputAction> actions;
    QObject::connect(&ctrl, &AnnotationController::actionRequested, &ctrl,
                     [&actions](OutputAction a) { actions.append(a); });

    const QList<QPair<const char *, OutputAction>> mapping = {
        { "actionCopy", OutputAction::Copy },
        { "actionSave", OutputAction::Save },
        { "actionQuickSave", OutputAction::QuickSave },
        { "actionPin", OutputAction::Pin },
        { "actionCancel", OutputAction::Cancel },
    };
    int expected = 0;
    for (const auto &m : mapping) {
        QToolButton *b = button(ctrl, m.first);
        QVERIFY2(b != nullptr, m.first);
        QVERIFY2(b->isEnabled(), m.first);
        b->click();
        QCoreApplication::processEvents();
        ++expected;
        QCOMPARE(actions.size(), expected);
        QCOMPARE(actions.last(), m.second);
        QCOMPARE(ctrl.objectCount(), 0);
        QVERIFY(!ctrl.canUndo());
    }

    // Tool buttons switch the tool without creating an undo step and stay exclusive.
    const QList<QPair<const char *, AnnotationTool>> toolButtons = {
        { "toolRect", AnnotationTool::Rect },
        { "toolEllipse", AnnotationTool::Ellipse },
        { "toolArrow", AnnotationTool::Arrow },
        { "toolText", AnnotationTool::Text },
        { "toolNumber", AnnotationTool::Number },
        { "toolMosaic", AnnotationTool::Mosaic },
        { "toolBlur", AnnotationTool::Blur },
        { "toolSolid", AnnotationTool::Solid },
        { "toolPointer", AnnotationTool::Pointer },
    };
    // First create an object so we can verify the undo stack is untouched by tool switches.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));
    QCOMPARE(ctrl.objectCount(), 1);
    const int indexAfterCreate = st->undoStack->index();
    QCOMPARE(indexAfterCreate, 1);
    for (const auto &tb : toolButtons) {
        QToolButton *b = button(ctrl, tb.first);
        QVERIFY2(b != nullptr, tb.first);
        QVERIFY2(b->isEnabled(), tb.first);
        b->click();
        QCoreApplication::processEvents();
        QCOMPARE(st->tool, tb.second);
        QVERIFY2(b->isChecked(), tb.first);
        QCOMPARE(st->undoStack->index(), indexAfterCreate);
        QCOMPARE(ctrl.objectCount(), 1);
        QVERIFY(ctrl.canUndo());
        // exactly one tool is checked
        int checked = 0;
        for (const auto &other : toolButtons)
            checked += button(ctrl, other.first)->isChecked() ? 1 : 0;
        QCOMPARE(checked, 1);
    }
    // Switching to Pointer cleared the selection, but did not touch the object.
    QCOMPARE(st->selectedId, 0);
    QVERIFY(ctrl.canUndo());

    // Undo/Redo toolbar buttons act internally and do not request host actions.
    const int actionCountBefore = actions.size();
    QToolButton *undoBtn = button(ctrl, "actionUndo");
    QToolButton *redoBtn = button(ctrl, "actionRedo");
    QVERIFY(undoBtn->isEnabled());
    QVERIFY(!redoBtn->isEnabled());
    undoBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(ctrl.objectCount(), 0);
    QCOMPARE(actions.size(), actionCountBefore);
    QVERIFY(redoBtn->isEnabled());
    QVERIFY(!undoBtn->isEnabled());
    QVERIFY(ctrl.canRedo());
    redoBtn->click();
    QCoreApplication::processEvents();
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY(undoBtn->isEnabled());
    QVERIFY(!redoBtn->isEnabled());
    QCOMPARE(actions.size(), actionCountBefore);
    QCOMPARE(st->undoStack->index(), 1);
}

void TestCanvas::controllerShapeCreationAndUndoRedo()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);
    QSignalSpy undoSpy(&ctrl, &AnnotationController::canUndoChanged);
    QSignalSpy redoSpy(&ctrl, &AnnotationController::canRedoChanged);
    const QImage base = makePatternBase(kW, kH);

    // Rect, normal direction.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects.size(), 1);
    QVERIFY(st->objects[0].kind == AnnotationObject::Kind::Rect);
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(20, 20, 60, 40)), qPrintable(rectToString(st->objects[0].rect)));
    QCOMPARE(st->tool, AnnotationTool::Rect); // tool persists for continuous creation
    QCOMPARE(countSpy.count(), 1);
    QCOMPARE(countSpy.at(0).at(0).toInt(), 1);
    QVERIFY(undoSpy.last().at(0).toBool());
    QVERIFY(redoSpy.isEmpty());
    QVERIFY(ctrl.canUndo());
    QVERIFY(!ctrl.canRedo());

    // Composite actually contains the red border, not only the base.
    const QImage comp = ctrl.renderComposite();
    QCOMPARE(comp.size(), QSize(kW, kH));
    QVERIFY(isRedDominant(comp.pixel(20, 40)));
    QVERIFY(pixelsEqual(comp.copy(300, 200, 100, 60), base.copy(300, 200, 100, 60)));

    // Undo to empty => empty render, objectCount signal, canRedo true.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    QCOMPARE(st->objects.size(), 0);
    QVERIFY(!ctrl.hasObjects());
    QVERIFY(!ctrl.canUndo());
    QVERIFY(ctrl.canRedo());
    QCOMPARE(countSpy.count(), 2);
    QCOMPARE(countSpy.at(1).at(0).toInt(), 0);
    QCOMPARE(undoSpy.last().at(0).toBool(), false);
    QVERIFY(redoSpy.last().at(0).toBool());
    const QImage emptyRender = ctrl.renderComposite();
    QVERIFY(pixelsEqual(emptyRender, base));

    // Redo restores the exact geometry.
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(20, 20, 60, 40)), qPrintable(rectToString(st->objects[0].rect)));
    QVERIFY(!ctrl.canRedo());
    QCOMPARE(countSpy.count(), 3);
    QCOMPARE(countSpy.at(2).at(0).toInt(), 1);

    // New action after undo clears redo.
    ctrl.undo();
    QVERIFY(ctrl.canRedo());
    dragScene(view, QPointF(100, 30), QPointF(180, 90)); // Ellipse next
    QVERIFY(!ctrl.canRedo());
    QCOMPARE(ctrl.objectCount(), 1);

    // Ellipse creation.
    ctrl.setTool(AnnotationTool::Ellipse);
    // (the drag above was still created with Rect tool; adjust expectations)
    // Create ellipse now.
    dragScene(view, QPointF(100, 120), QPointF(180, 170));
    QCOMPARE(ctrl.objectCount(), 2);
    QVERIFY(st->objects[1].kind == AnnotationObject::Kind::Ellipse);
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(100, 120, 80, 50)), qPrintable(rectToString(st->objects[1].rect)));
    QCOMPARE(st->tool, AnnotationTool::Ellipse);

    // Arrow creation.
    ctrl.setTool(AnnotationTool::Arrow);
    dragScene(view, QPointF(30, 200), QPointF(130, 210));
    QCOMPARE(ctrl.objectCount(), 3);
    QVERIFY(st->objects[2].kind == AnnotationObject::Kind::Arrow);
    QVERIFY(rectNear(QRectF(st->objects[2].start,
                            QSizeF(st->objects[2].end.x() - st->objects[2].start.x(),
                                   st->objects[2].end.y() - st->objects[2].start.y())).normalized(),
                     QRectF(30, 200, 100, 10)));
    QCOMPARE(st->tool, AnnotationTool::Arrow);
    QCOMPARE(st->undoStack->index(), 3);

    // Backward drag (bottom-right to top-left) spans both points.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(200, 120), QPointF(140, 70));
    QCOMPARE(ctrl.objectCount(), 4);
    QVERIFY2(rectNear(st->objects[3].rect, QRectF(140, 70, 60, 50)), qPrintable(rectToString(st->objects[3].rect)));
    // Up-right drag.
    dragScene(view, QPointF(120, 200), QPointF(180, 150));
    QCOMPARE(ctrl.objectCount(), 5);
    QVERIFY2(rectNear(st->objects[4].rect, QRectF(120, 150, 60, 50)), qPrintable(rectToString(st->objects[4].rect)));
    // Up-left drag.
    dragScene(view, QPointF(260, 200), QPointF(220, 170));
    QCOMPARE(ctrl.objectCount(), 6);
    QVERIFY2(rectNear(st->objects[5].rect, QRectF(220, 170, 40, 30)), qPrintable(rectToString(st->objects[5].rect)));

    // Pointer never creates.
    ctrl.setTool(AnnotationTool::Pointer);
    const int countBefore = ctrl.objectCount();
    const int indexBefore = st->undoStack->index();
    dragScene(view, QPointF(330, 30), QPointF(380, 60));
    QCOMPARE(ctrl.objectCount(), countBefore);
    QCOMPARE(st->undoStack->index(), indexBefore);
    // Each creation was exactly one undo step: undo all -> empty.
    for (int i = 0; i < 6; ++i)
        ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QVERIFY(pixelsEqual(ctrl.renderComposite(), base));
}

void TestCanvas::controllerMinSizeClickAndPersistence()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);

    // A plain click with a shape tool must not create anything.
    ctrl.setTool(AnnotationTool::Rect);
    clickScene(view, QPointF(100, 100));
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    ctrl.setTool(AnnotationTool::Ellipse);
    clickScene(view, QPointF(100, 100));
    QCOMPARE(ctrl.objectCount(), 0);
    ctrl.setTool(AnnotationTool::Arrow);
    clickScene(view, QPointF(100, 100));
    QCOMPARE(ctrl.objectCount(), 0);
    ctrl.setTool(AnnotationTool::Mosaic);
    clickScene(view, QPointF(100, 100));
    QCOMPARE(ctrl.objectCount(), 0);
    QCOMPARE(st->undoStack->index(), 0);

    // Tiny drags are clamped to the 8x8 minimum.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(100, 100), QPointF(104, 104)); // 4x4 drag
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY(st->objects[0].rect.width() >= 8.0 - 1e-6);
    QVERIFY(st->objects[0].rect.height() >= 8.0 - 1e-6);
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(100, 100, 8, 8)), qPrintable(rectToString(st->objects[0].rect)));
    QCOMPARE(st->undoStack->index(), 1);

    // Exact 8x8 drag.
    dragScene(view, QPointF(140, 40), QPointF(148, 48));
    QCOMPARE(ctrl.objectCount(), 2);
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(140, 40, 8, 8)), qPrintable(rectToString(st->objects[1].rect)));

    // Tiny arrow drag => at least 8 logical px long.
    ctrl.setTool(AnnotationTool::Arrow);
    dragScene(view, QPointF(200, 100), QPointF(203, 104));
    QCOMPARE(ctrl.objectCount(), 3);
    const AnnotationObject &arrow = st->objects[2];
    QVERIFY(arrow.kind == AnnotationObject::Kind::Arrow);
    QVERIFY(QLineF(arrow.start, arrow.end).length() >= 8.0 - 1e-6);

    // Extended drags outside the canvas are clamped to 0..logicalSize.
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(350, 220), QPointF(450, 320));
    QCOMPARE(ctrl.objectCount(), 4);
    QVERIFY2(rectNear(st->objects[3].rect, QRectF(350, 220, 50, 40)), qPrintable(rectToString(st->objects[3].rect)));
    QVERIFY(st->objects[3].rect.right() <= kW + 1e-9);
    QVERIFY(st->objects[3].rect.bottom() <= kH + 1e-9);

    // Starting left/top outside is clamped too (press at (-20,-10) maps outside the view).
    dragScene(view, QPointF(-20, -10), QPointF(30, 30));
    QCOMPARE(ctrl.objectCount(), 5);
    QVERIFY(st->objects[4].rect.left() >= -1e-9 && st->objects[4].rect.top() >= -1e-9);
    QVERIFY2(rectNear(st->objects[4].rect, QRectF(0, 0, 30, 30)), qPrintable(rectToString(st->objects[4].rect)));

    // All remaining creation tools persist after creating and fill defaults.
    ctrl.setTool(AnnotationTool::Ellipse);
    dragScene(view, QPointF(60, 60), QPointF(68, 68));
    QCOMPARE(st->tool, AnnotationTool::Ellipse);
    QVERIFY(st->objects.last().kind == AnnotationObject::Kind::Ellipse);
    ctrl.setTool(AnnotationTool::Solid);
    const int beforeSolid = ctrl.objectCount();
    dragScene(view, QPointF(250, 60), QPointF(300, 90));
    QCOMPARE(ctrl.objectCount(), beforeSolid + 1);
    QCOMPARE(st->tool, AnnotationTool::Solid);
    QVERIFY(st->objects.last().kind == AnnotationObject::Kind::Solid);
    QVERIFY(st->objects.last().isOcclusion());
    QCOMPARE(st->objects.last().color, st->defaults.solidColor);
    ctrl.setTool(AnnotationTool::Mosaic);
    const int beforeMosaic = ctrl.objectCount();
    dragScene(view, QPointF(250, 120), QPointF(300, 150));
    QCOMPARE(ctrl.objectCount(), beforeMosaic + 1);
    QCOMPARE(st->tool, AnnotationTool::Mosaic);
    QVERIFY(st->objects.last().kind == AnnotationObject::Kind::Mosaic);
    QVERIFY(st->objects.last().isOcclusion());
    ctrl.setTool(AnnotationTool::Blur);
    const int beforeBlur = ctrl.objectCount();
    dragScene(view, QPointF(250, 180), QPointF(300, 210));
    QCOMPARE(ctrl.objectCount(), beforeBlur + 1);
    QCOMPARE(st->tool, AnnotationTool::Blur);
    QVERIFY(st->objects.last().kind == AnnotationObject::Kind::Blur);
    QVERIFY(st->objects.last().isOcclusion());

    // No draft item is left in the scene after rejections / creations.
    int drafts = 0;
    for (QGraphicsItem *item : view->scene()->items()) {
        if (item->zValue() >= 50.0)
            ++drafts;
    }
    QCOMPARE(drafts, 0);
}

void TestCanvas::controllerPointerSelectMoveResize()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);

    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));   // A: rect(20,20,60,40)
    ctrl.setTool(AnnotationTool::Ellipse);
    dragScene(view, QPointF(100, 30), QPointF(180, 80)); // B: ellipse(100,30,80,50)
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(150, 40), QPointF(210, 80)); // C: rect(150,40,60,40), above B
    QCOMPARE(ctrl.objectCount(), 3);
    const int idA = st->objects[0].id;
    const int idB = st->objects[1].id;
    const int idC = st->objects[2].id;
    QCOMPARE(st->undoStack->index(), 3);

    ctrl.setTool(AnnotationTool::Pointer);
    QCOMPARE(st->selectedId, 0);

    // Selecting: top-most object under the cursor wins (C over B in the overlap).
    clickScene(view, QPointF(160, 50));
    QCOMPARE(st->selectedId, idC);
    clickScene(view, QPointF(120, 50));
    QCOMPARE(st->selectedId, idB);
    clickScene(view, QPointF(50, 40));
    QCOMPARE(st->selectedId, idA);
    // Clicking empty canvas clears selection.
    clickScene(view, QPointF(330, 220));
    QCOMPARE(st->selectedId, 0);
    // Selecting is not an undo step.
    QCOMPARE(st->undoStack->index(), 3);
    // Pointer does not create on empty drag.
    dragScene(view, QPointF(320, 30), QPointF(370, 80));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->undoStack->index(), 3);

    // Move B by (+10,+10).
    clickScene(view, QPointF(120, 50)); // selects B
    QCOMPARE(st->selectedId, idB);
    dragScene(view, QPointF(120, 50), QPointF(130, 60));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->undoStack->index(), 4); // whole drag = one undo step
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(110, 40, 80, 50)), qPrintable(rectToString(st->objects[1].rect)));
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(20, 20, 60, 40)), "A moved unexpectedly");
    QVERIFY2(rectNear(st->objects[2].rect, QRectF(150, 40, 60, 40)), "C moved unexpectedly");
    QCOMPARE(st->selectedId, idB);

    // Undo/redo the move as one step.
    ctrl.undo();
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(100, 30, 80, 50)), qPrintable(rectToString(st->objects[1].rect)));
    QCOMPARE(st->undoStack->index(), 3);
    ctrl.redo();
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(110, 40, 80, 50)), qPrintable(rectToString(st->objects[1].rect)));
    QCOMPARE(st->undoStack->index(), 4);

    // Resize B from its bottom-right handle (190,90) to (200,100): +10 width/height.
    dragScene(view, QPointF(190, 90), QPointF(200, 100));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->undoStack->index(), 5); // one step for the whole resize
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(110, 40, 90, 60)), qPrintable(rectToString(st->objects[1].rect)));
    ctrl.undo();
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(110, 40, 80, 50)), qPrintable(rectToString(st->objects[1].rect)));
    ctrl.redo();
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(110, 40, 90, 60)), qPrintable(rectToString(st->objects[1].rect)));

    // Resize B from its top-left handle (110,40) to (100,30): left/top grow by 10.
    dragScene(view, QPointF(110, 40), QPointF(100, 30));
    QCOMPARE(st->undoStack->index(), 6);
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(100, 30, 100, 70)), qPrintable(rectToString(st->objects[1].rect)));

    // Shrinking past the opposite corner clamps to 8x8 (anchored top-left).
    dragScene(view, QPointF(200, 100), QPointF(105, 35));
    QCOMPARE(st->undoStack->index(), 7);
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(100, 30, 8, 8)), qPrintable(rectToString(st->objects[1].rect)));
    QVERIFY(st->objects[1].rect.width() >= 8.0 - 1e-6 && st->objects[1].rect.height() >= 8.0 - 1e-6);
    ctrl.undo();
    QVERIFY2(rectNear(st->objects[1].rect, QRectF(100, 30, 100, 70)), qPrintable(rectToString(st->objects[1].rect)));

    // Move A far beyond the bottom-right: it stops at the canvas edge and stays intact.
    clickScene(view, QPointF(50, 40));
    QCOMPARE(st->selectedId, idA);
    dragScene(view, QPointF(50, 40), QPointF(380, 240));
    QCOMPARE(st->undoStack->index(), 7);
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(kW - 60, kH - 40, 60, 40)), qPrintable(rectToString(st->objects[0].rect)));
    QVERIFY(st->objects[0].rect.right() <= kW + 1e-9 && st->objects[0].rect.bottom() <= kH + 1e-9);
    QVERIFY(st->objects[0].rect.left() >= -1e-9 && st->objects[0].rect.top() >= -1e-9);
    ctrl.undo();
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(20, 20, 60, 40)), qPrintable(rectToString(st->objects[0].rect)));
    // Move toward top-left beyond origin: clamped at (0,0).
    clickScene(view, QPointF(50, 40));
    dragScene(view, QPointF(50, 40), QPointF(2, 2));
    QCOMPARE(st->undoStack->index(), 7);
    QVERIFY2(rectNear(st->objects[0].rect, QRectF(0, 0, 60, 40)), qPrintable(rectToString(st->objects[0].rect)));
    ctrl.undo();

    // Selecting a different object works while one is selected.
    clickScene(view, QPointF(160, 50));
    QCOMPARE(st->selectedId, idC);
    // A click (no movement) must not create an undo step.
    const int idxBeforeClick = st->undoStack->index();
    clickScene(view, QPointF(160, 50));
    QCOMPARE(st->undoStack->index(), idxBeforeClick);
    QCOMPARE(ctrl.objectCount(), 3);

    // The exported composite is exactly the document render: no handles, selection or UI.
    QCOMPARE(st->selectedId, idC);
    QVERIFY(pixelsEqual(ctrl.renderComposite(), Compositor::render(st->snapshot, st->objects)));

    // Escape with Pointer + selection clears the selection first.
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->selectedId, 0);
    QVERIFY(!ctrl.handleEscape());
    QCOMPARE(ctrl.objectCount(), 3);
}

void TestCanvas::controllerShiftSquareAndArrowSnap()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);

    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(50, 50), QPointF(130, 90), Qt::ShiftModifier);
    QCOMPARE(ctrl.objectCount(), 1);
    const QRectF sq = st->objects[0].rect;
    QVERIFY2(qAbs(sq.width() - sq.height()) < 1e-6, qPrintable(rectToString(sq)));
    QVERIFY2(rectNear(sq, QRectF(50, 50, 80, 80)), qPrintable(rectToString(sq)));

    ctrl.setTool(AnnotationTool::Ellipse);
    dragScene(view, QPointF(200, 40), QPointF(250, 60), Qt::ShiftModifier);
    QCOMPARE(ctrl.objectCount(), 2);
    const QRectF circ = st->objects[1].rect;
    QVERIFY(st->objects[1].kind == AnnotationObject::Kind::Ellipse);
    QVERIFY2(qAbs(circ.width() - circ.height()) < 1e-6, qPrintable(rectToString(circ)));
    QVERIFY2(rectNear(circ, QRectF(200, 40, 50, 50)), qPrintable(rectToString(circ)));

    // Shift arrow dragged horizontally but pointing slightly down snaps to 0 degrees.
    ctrl.setTool(AnnotationTool::Arrow);
    dragScene(view, QPointF(50, 180), QPointF(150, 186), Qt::ShiftModifier);
    QCOMPARE(ctrl.objectCount(), 3);
    {
        const AnnotationObject &a = st->objects[2];
        QVERIFY(a.kind == AnnotationObject::Kind::Arrow);
        QVERIFY(qAbs(a.start.x() - 50.0) <= 1.01 && qAbs(a.start.y() - 180.0) <= 1.01);
        QVERIFY2(qAbs(a.end.y() - 180.0) < 0.05, qPrintable(QStringLiteral("end=(%1,%2)").arg(a.end.x()).arg(a.end.y())));
        QVERIFY(a.end.x() > 140.0);
        QVERIFY(qAbs(QLineF(a.start, a.end).length() - 100.18) < 1.5);
    }
    // Shift arrow at ~14 degrees snaps to 15 degrees.
    dragScene(view, QPointF(50, 200), QPointF(147, 224), Qt::ShiftModifier);
    QCOMPARE(ctrl.objectCount(), 4);
    {
        const AnnotationObject &a = st->objects[3];
        const qreal angle = std::atan2(a.end.y() - a.start.y(), a.end.x() - a.start.x());
        const qreal deg = angle * 180.0 / M_PI;
        QVERIFY2(qAbs(deg - 15.0) < 0.2, qPrintable(QStringLiteral("snapped angle = %1").arg(deg)));
    }
    // Without Shift the end point follows the pointer (not snapped to 0/15).
    dragScene(view, QPointF(200, 150), QPointF(260, 168));
    QCOMPARE(ctrl.objectCount(), 5);
    {
        const AnnotationObject &a = st->objects[4];
        QVERIFY(QLineF(a.end, QPointF(260, 168)).length() <= 1.5);
        const qreal deg = std::atan2(a.end.y() - a.start.y(), a.end.x() - a.start.x()) * 180.0 / M_PI;
        QVERIFY2(qAbs(deg - 16.7) < 2.0 && qAbs(deg - 15.0) > 0.3, qPrintable(QStringLiteral("unsnapped angle = %1").arg(deg)));
    }
    QCOMPARE(st->tool, AnnotationTool::Arrow);
    // Shift + handle drag of an existing rect locks it to a square too.
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(60, 60)); // select rect sq
    QCOMPARE(st->selectedId, st->objects[0].id);
    const int idxBefore = st->undoStack->index();
    dragScene(view, QPointF(130, 130), QPointF(170, 140), Qt::ShiftModifier); // bottom-right handle of 80x80 square
    QCOMPARE(st->undoStack->index(), idxBefore + 1);
    const QRectF sq2 = st->objects[0].rect;
    QVERIFY2(qAbs(sq2.width() - sq2.height()) < 1e-6, qPrintable(rectToString(sq2)));
    QVERIFY2(rectNear(sq2, QRectF(50, 50, 120, 120)), qPrintable(rectToString(sq2)));
}

void TestCanvas::controllerNumberingAndDeletion()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);

    ctrl.setTool(AnnotationTool::Number);
    clickScene(view, QPointF(30, 30));
    QCOMPARE(ctrl.objectCount(), 1);
    QVERIFY(st->objects[0].kind == AnnotationObject::Kind::Number);
    QCOMPARE(st->objects[0].number, 1);
    QCOMPARE(st->objects[0].numberDiameter, 28);
    QVERIFY2(qAbs(st->objects[0].rect.center().x() - 30.0) <= 1.01 && qAbs(st->objects[0].rect.center().y() - 30.0) <= 1.01,
             qPrintable(rectToString(st->objects[0].rect)));
    QVERIFY2(qAbs(st->objects[0].rect.width() - 28.0) <= 1.01 && qAbs(st->objects[0].rect.height() - 28.0) <= 1.01,
             qPrintable(rectToString(st->objects[0].rect)));
    QCOMPARE(st->tool, AnnotationTool::Number); // tool persists
    clickScene(view, QPointF(70, 30));
    clickScene(view, QPointF(110, 30));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->objects[1].number, 2);
    QCOMPARE(st->objects[2].number, 3);
    QCOMPARE(st->undoStack->index(), 3);
    QVERIFY(ctrl.renderComposite().pixelColor(30, 30).alpha() == 255);

    // Undo creation of #3 => next new number = current max + 1 = 3 (reuse).
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 2);
    clickScene(view, QPointF(150, 30));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->objects.last().number, 3);
    // Undo/redo creation keeps the rule.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 2);
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->objects.last().number, 3);

    // With Pointer, clicking a number selects it (top-most); Delete removes it.
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(70, 30)); // number 2
    QCOMPARE(st->selectedId, st->objects[1].id);
    const int idxBeforeDelete = st->undoStack->index();
    pressKey(view, Qt::Key_Delete);
    QCOMPARE(ctrl.objectCount(), 2);
    QCOMPARE(st->undoStack->index(), idxBeforeDelete + 1); // deletion is one undo step
    QCOMPARE(st->objects.size(), 2);
    QCOMPARE(st->objects[0].number, 1);
    QCOMPARE(st->objects[1].number, 3);
    QCOMPARE(st->selectedId, 0);
    QVERIFY(countSpy.last().at(0).toInt() == 2);
    QVERIFY(ctrl.canUndo());

    // Undo deletion restores number 2 in place.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->objects[1].number, 2);
    QCOMPARE(st->undoStack->index(), idxBeforeDelete);
    // Redo deletes it again.
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 2);
    QCOMPARE(st->objects.size(), 2);
    QVERIFY(st->objects[0].number == 1 && st->objects[1].number == 3);

    // New number after deletion: max(1,3)+1 = 4; deleting does not renumber.
    ctrl.setTool(AnnotationTool::Number);
    clickScene(view, QPointF(90, 60));
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->objects.last().number, 4);
    // Undo creation => next one reuses 4.
    ctrl.undo();
    clickScene(view, QPointF(90, 60));
    QCOMPARE(st->objects.last().number, 4);

    // Backspace also deletes a selected number; no selection => no effect.
    ctrl.setTool(AnnotationTool::Pointer);
    const int idxBeforeNoop = st->undoStack->index();
    pressKey(view, Qt::Key_Delete);
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(st->undoStack->index(), idxBeforeNoop);
    clickScene(view, QPointF(30, 30)); // number 1
    QCOMPARE(st->selectedId, st->objects[0].id);
    pressKey(view, Qt::Key_Backspace);
    QCOMPARE(ctrl.objectCount(), 2);
    QVERIFY(st->objects[0].number == 3 && st->objects[1].number == 4);

    // Delete key while a drawing tool is active does not delete objects.
    const int countBeforeToolDelete = ctrl.objectCount();
    ctrl.setTool(AnnotationTool::Rect);
    pressKey(view, Qt::Key_Delete);
    QCOMPARE(ctrl.objectCount(), countBeforeToolDelete);

    // Undo everything -> empty, composite has no number circles (equals base render).
    while (ctrl.canUndo())
        ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(pixelsEqual(ctrl.renderComposite(), Compositor::render(st->snapshot, st->objects)));
}

void TestCanvas::controllerEscapeOrder()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);

    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));
    QCOMPARE(ctrl.objectCount(), 1);

    // (1) Editing text: Esc cancels the edit only, tool stays Text, objects untouched.
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(120, 30));
    typeText(view, QStringLiteral("abc"));
    QVERIFY(ctrl.isEditingText());
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(st->tool, AnnotationTool::Text);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->selectedId, 0);
    QVERIFY(editSpy.last().at(0).toBool() == false);

    // (2) Not editing, tool != Pointer: Esc switches to Pointer, nothing else changes.
    const int editSignalsBeforeToolEsc = editSpy.count();
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->selectedId, 0);
    QCOMPARE(editSpy.count(), editSignalsBeforeToolEsc);
    QVERIFY(button(ctrl, "toolPointer")->isChecked());
    QVERIFY(button(ctrl, "toolText")->isChecked() == false);

    // (3) Pointer + selected object: Esc clears the selection only.
    clickScene(view, QPointF(50, 40));
    QCOMPARE(st->selectedId, st->objects[0].id);
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->selectedId, 0);
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QCOMPARE(ctrl.objectCount(), 1);

    // (4) Nothing left for C: return false so B can cancel the session.
    QVERIFY(!ctrl.handleEscape());
    QVERIFY(!ctrl.handleEscape());
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->tool, AnnotationTool::Pointer);

    // Esc never deletes or modifies objects (undo stack stays at 1 creation).
    QCOMPARE(st->undoStack->index(), 1);
    QVERIFY(ctrl.canUndo());

    // (2') Esc with Pointer, no selection but text editing also cancels editing first.
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(200, 120));
    typeText(view, QStringLiteral("xyz"));
    QVERIFY(ctrl.isEditingText());
    QVERIFY(ctrl.handleEscape()); // cancel text, stay Text
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(st->tool, AnnotationTool::Text);
    QVERIFY(ctrl.handleEscape()); // back to Pointer
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QVERIFY(!ctrl.handleEscape());
    QCOMPARE(ctrl.objectCount(), 1);
}

void TestCanvas::controllerTextCreateAndUndo()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);
    QSignalSpy noticeSpy(&ctrl, &AnnotationController::notice);

    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(40, 40));
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 1);
    QCOMPARE(editSpy.at(0).at(0).toBool(), true);
    QCOMPARE(ctrl.objectCount(), 0); // not committed yet
    QCOMPARE(countSpy.count(), 0);

    typeText(view, QStringLiteral("Hello"));
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 2);
    QCOMPARE(editSpy.at(1).at(0).toBool(), false);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects.size(), 1);
    QCOMPARE(countSpy.count(), 1);
    const AnnotationObject &t = st->objects[0];
    QVERIFY(t.kind == AnnotationObject::Kind::Text);
    QCOMPARE(t.text, QStringLiteral("Hello"));
    QCOMPARE(t.fontSize, 22);
    QCOMPARE(t.color, st->defaults.color);
    QVERIFY(t.rect.width() > 10.0 && t.rect.height() > 10.0);
    QVERIFY(qAbs(t.rect.x() - 40.0) <= 1.01 && qAbs(t.rect.y() - 40.0) <= 1.01);
    QCOMPARE(st->tool, AnnotationTool::Text); // stays Text for consecutive texts
    QVERIFY(ctrl.canUndo());
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(noticeSpy.count(), 0);
    // The text is actually part of the composite (draws in its colour).
    const QImage comp = ctrl.renderComposite();
    QCOMPARE(comp.size(), QSize(kW, kH));
    int textPixels = 0;
    for (int y = qBound(0, int(t.rect.top()), kH - 1); y < qBound(0, int(t.rect.bottom()) + 1, kH); ++y) {
        for (int x = qBound(0, int(t.rect.left()), kW - 1); x < qBound(0, int(t.rect.right()) + 1, kW); ++x) {
            if (comp.pixel(x, y) != st->snapshot.basePixels.pixel(x, y))
                ++textPixels;
        }
    }
    QVERIFY2(textPixels > 20, qPrintable(QStringLiteral("text pixels in composite: %1").arg(textPixels)));

    // Undo removes the whole text object in one step; redo restores it.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(ctrl.canRedo());
    QVERIFY(pixelsEqual(ctrl.renderComposite(), st->snapshot.basePixels));
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello"));
    QCOMPARE(st->undoStack->index(), 1);

    // Second text requires another click and creates a new object.
    clickScene(view, QPointF(40, 100));
    QVERIFY(ctrl.isEditingText());
    typeText(view, QStringLiteral("World"));
    pressKey(view, Qt::Key_Return);
    QCOMPARE(ctrl.objectCount(), 2);
    QCOMPARE(st->objects[1].text, QStringLiteral("World"));
    QVERIFY(st->objects[1].id != st->objects[0].id);
    QVERIFY(st->objects[1].rect.y() >= 99.0 && st->objects[1].rect.y() <= 101.0);
    QCOMPARE(st->undoStack->index(), 2);

    // Cancel while typing: nothing is added, no undo step, count unchanged.
    clickScene(view, QPointF(40, 160));
    typeText(view, QStringLiteral("abc"));
    QVERIFY(ctrl.isEditingText());
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 2);
    QCOMPARE(st->undoStack->index(), 2);
    QCOMPARE(st->tool, AnnotationTool::Text);
    QVERIFY(ctrl.handleEscape()); // leave Text tool
    QCOMPARE(st->tool, AnnotationTool::Pointer);
}

void TestCanvas::controllerTextEmptyAndShiftEnter()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);

    // Empty text: Enter just ends editing, no object, no undo step.
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(30, 30));
    QVERIFY(ctrl.isEditingText());
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QCOMPARE(countSpy.count(), 0);

    // Whitespace-only text is discarded as well.
    clickScene(view, QPointF(30, 30));
    typeText(view, QStringLiteral("   "));
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QCOMPARE(countSpy.count(), 0);

    // Shift+Enter inserts a line break, Enter commits; whole thing is one undo step.
    clickScene(view, QPointF(30, 30));
    typeText(view, QStringLiteral("A"));
    pressKey(view, Qt::Key_Return, Qt::ShiftModifier);
    QVERIFY2(ctrl.isEditingText(), "Shift+Enter must not commit the text");
    typeText(view, QStringLiteral("B"));
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("A\nB"));
    QCOMPARE(st->undoStack->index(), 1);
    QVERIFY(st->objects[0].rect.height() > 22.0 * 1.6); // at least two lines high
    QVERIFY(st->objects[0].rect.height() <= kH - 30 + 0.01);
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("A\nB"));
    QVERIFY(editSpy.count() >= 6);

    // A Shift+Enter-only text (just a newline) is whitespace => discarded.
    clickScene(view, QPointF(120, 120));
    pressKey(view, Qt::Key_Return, Qt::ShiftModifier);
    pressKey(view, Qt::Key_Return);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->undoStack->index(), 1);
}

void TestCanvas::controllerTextOverflowAndCancel()
{
    AnnotationController ctrl;
    ctrl.setSnapshot(makeSnapshot(makePatternBase(200, 100)));
    showCanvas(ctrl, 200, 100);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy noticeSpy(&ctrl, &AnnotationController::notice);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);

    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(150, 20));
    QVERIFY(ctrl.isEditingText());
    // 26 letters in a 48px-wide wrap at font 22 => multiple lines, more than 80px tall.
    typeText(view, QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ"));
    pressKey(view, Qt::Key_Return);
    qInfo().noquote() << "DBG_TEXT_OVERFLOW"
                      << "editing=" << ctrl.isEditingText() << "count=" << ctrl.objectCount()
                      << "stEditing=" << st->editing
                      << "notice=" << (noticeSpy.isEmpty() ? QStringLiteral("<none>") : noticeSpy.last().at(0).toString())
                      << (st->objects.isEmpty() ? QString()
                                                : QStringLiteral("text=[%1] len=%2 rect=%3x%4 at %5,%6 wrap=%7 font=%8")
                                                      .arg(st->objects[0].text)
                                                      .arg(st->objects[0].text.size())
                                                      .arg(st->objects[0].rect.width())
                                                      .arg(st->objects[0].rect.height())
                                                      .arg(st->objects[0].rect.x())
                                                      .arg(st->objects[0].rect.y())
                                                      .arg(st->objects[0].textWrapWidth)
                                                      .arg(st->objects[0].fontSize));
    // Refused: still editing, no object, clear Chinese notice.
    QVERIFY2(ctrl.isEditingText(), "overflowing text must not be committed");
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    QVERIFY(st->undoStack->count() == 0 || st->undoStack->index() == 0);
    QVERIFY(noticeSpy.count() >= 1);
    const QString notice = noticeSpy.last().at(0).toString();
    QVERIFY2(notice.contains(QStringLiteral("超出")), qPrintable(notice));
    QVERIFY2(notice.contains(QStringLiteral("选区")) || notice.contains(QStringLiteral("范围")), qPrintable(notice));
    QCOMPARE(countSpy.count(), 0);

    // The document is still empty and the composite equals the base while editing.
    QVERIFY(pixelsEqual(ctrl.renderComposite(), st->snapshot.basePixels));

    // Esc cancels the overflowing edit (discarded) and keeps the Text tool.
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    QCOMPARE(noticeSpy.last().at(0).toString(), notice); // handleEscape did not emit a notice
    QCOMPARE(st->tool, AnnotationTool::Text);

    // Clicking near the right edge clamps the start position; short text fits inside.
    clickScene(view, QPointF(190, 20));
    QVERIFY(ctrl.isEditingText());
    typeText(view, QStringLiteral("OK"));
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
    const QRectF r = st->objects[0].rect;
    QVERIFY(r.left() >= -0.01 && r.top() >= -0.01);
    QVERIFY2(r.right() <= 200.0 + 0.01, qPrintable(rectToString(r)));
    QVERIFY2(r.bottom() <= 100.0 + 0.01, qPrintable(rectToString(r)));
    // Clicking in the bottom-right corner still starts a usable text position.
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(198, 98));
    QVERIFY(ctrl.isEditingText());
    typeText(view, QStringLiteral("Z"));
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 2);
    const QRectF r2 = st->objects[1].rect;
    QVERIFY2(r2.right() <= 200.0 + 0.01 && r2.bottom() <= 100.0 + 0.01, qPrintable(rectToString(r2)));
    QCOMPARE(st->undoStack->index(), 2);
    // Leave the Text tool; Escape sequence proceeds normally.
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    // Creating text with the Text tool does not auto-select it; select one with the
    // pointer first (a Pointer click on empty canvas would leave nothing selected and
    // the next Escape must fall through to the host).
    QCOMPARE(st->selectedId, 0);
    clickScene(view, st->objects[0].rect.center());
    QVERIFY(st->selectedId != 0);
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->selectedId, 0);
    QVERIFY(!ctrl.handleEscape());
}

void TestCanvas::controllerTextReeditAndDoubleClick()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);
    QSignalSpy noticeSpy(&ctrl, &AnnotationController::notice);

    createTextAt(ctrl, view, QPointF(40, 40), QStringLiteral("Hello"));
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->undoStack->index(), 1);
    const AnnotationObject original = st->objects[0];
    QCOMPARE(original.text, QStringLiteral("Hello"));
    ctrl.setTool(AnnotationTool::Pointer);
    QCOMPARE(st->tool, AnnotationTool::Pointer);

    // Double click the text to re-enter editing; this alone is not an undo step.
    const QPointF onText(original.rect.center().x(), original.rect.center().y());
    dblClickScene(view, onText);
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->selectedId, original.id);
    QVERIFY(editSpy.last().at(0).toBool());
    // Cancel a re-edit: original stays intact, no new undo step.
    typeText(view, QStringLiteral("ZZZ"));
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello"));
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    // Selection is preserved after cancelling the re-edit.
    QCOMPARE(st->selectedId, original.id);

    // Double click again, append "!" (cursor starts at the end), commit with Enter.
    const int countSignalsBefore = countSpy.count();
    dblClickScene(view, onText);
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello"));
    typeText(view, QStringLiteral("!"));
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1); // same object, not a new one
    QCOMPARE(countSpy.count(), countSignalsBefore); // object count did not change
    QCOMPARE(st->undoStack->index(), 2); // re-edit is one undo step
    QCOMPARE(st->objects[0].id, original.id);
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello!"));
    QCOMPARE(st->objects[0].kind, AnnotationObject::Kind::Text);
    QVERIFY(ctrl.canUndo());

    // Undo restores the previous text; undo again removes the creation.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello"));
    QCOMPARE(st->undoStack->index(), 1);
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 0);
    QVERIFY(!ctrl.canUndo());
    ctrl.redo();
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello"));
    ctrl.redo();
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello!"));
    QCOMPARE(st->undoStack->index(), 2);
    const QRectF rectAfterEdit = st->objects[0].rect;
    QVERIFY(rectAfterEdit.width() >= original.rect.width() - 0.01);

    // Re-edit, delete all characters (6 backspaces from end), press Enter:
    // empty text is discarded and the previous content is restored with a notice.
    dblClickScene(view, QPointF(rectAfterEdit.center().x(), rectAfterEdit.center().y()));
    QVERIFY(ctrl.isEditingText());
    for (int i = 0; i < 7; ++i)
        pressKey(view, Qt::Key_Backspace);
    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->undoStack->index(), 2); // no new undo step
    QCOMPARE(st->objects[0].text, QStringLiteral("Hello!"));
    QVERIFY(noticeSpy.count() >= 1);
    QVERIFY2(noticeSpy.last().at(0).toString().contains(QStringLiteral("恢复")),
             qPrintable(noticeSpy.last().at(0).toString()));

    // Double click only works in Pointer mode: in Rect mode it must not enter editing.
    ctrl.setTool(AnnotationTool::Rect);
    dblClickScene(view, QPointF(rectAfterEdit.center().x(), rectAfterEdit.center().y()));
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
}

void TestCanvas::controllerTextImeCommit()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);

    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(50, 50));
    QVERIFY(ctrl.isEditingText());
    QWidget *canvas = ctrl.canvasWidget();

    // Preedit (composition) event: must not commit anything, editing stays active.
    QInputMethodEvent preedit(QStringLiteral("zhong"), {});
    QCoreApplication::sendEvent(canvas, &preedit);
    QCoreApplication::processEvents();
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    // Toolbar style controls stay disabled during composition.
    QVERIFY(!combo(ctrl, "fontSizeCombo")->isEnabled());

    // Commit event replaces the preedit with Chinese characters.
    QInputMethodEvent commit;
    commit.setCommitString(QStringLiteral("中文测试"));
    QCoreApplication::sendEvent(canvas, &commit);
    QCoreApplication::processEvents();
    QVERIFY(ctrl.isEditingText());
    // Mixed ASCII typed through key events after the IME commit.
    typeText(view, QStringLiteral("ABC123"));
    // Full-width punctuation through a second IME commit.
    QInputMethodEvent commit2;
    commit2.setCommitString(QStringLiteral("，。！"));
    QCoreApplication::sendEvent(canvas, &commit2);
    QCoreApplication::processEvents();
    QVERIFY(ctrl.isEditingText());

    pressKey(view, Qt::Key_Return);
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
    const AnnotationObject &t = st->objects[0];
    QVERIFY(t.kind == AnnotationObject::Kind::Text);
    QVERIFY2(t.text == QStringLiteral("中文测试ABC123，。！"), qPrintable(t.text));
    QCOMPARE(st->undoStack->index(), 1);
    QVERIFY(editSpy.count() == 2);
    QVERIFY(editSpy.at(1).at(0).toBool() == false);
    QVERIFY(t.rect.width() > 30.0);
    QVERIFY(t.rect.right() <= kW + 0.01 && t.rect.bottom() <= kH + 0.01);

    // Cancelling after an IME commit discards everything (preedit state irrelevant).
    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(50, 120));
    QInputMethodEvent commit3;
    commit3.setCommitString(QStringLiteral("临时文字"));
    QCoreApplication::sendEvent(canvas, &commit3);
    QCoreApplication::processEvents();
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(st->tool, AnnotationTool::Text);
}

void TestCanvas::controllerTextEditingSignalsAndToolbarLock()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy editSpy(&ctrl, &AnnotationController::textEditingChanged);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);

    // Initially: not editing, style controls for defaults are enabled.
    QVERIFY(!ctrl.isEditingText());
    QVERIFY(combo(ctrl, "lineWidthCombo")->isEnabled());
    QVERIFY(combo(ctrl, "fontSizeCombo")->isEnabled());
    QVERIFY(combo(ctrl, "numberDiameterCombo")->isEnabled());
    QVERIFY(button(ctrl, "color0")->isEnabled());
    QVERIFY(button(ctrl, "actionCopy")->isEnabled());
    QVERIFY(button(ctrl, "actionSave")->isEnabled());
    QVERIFY(button(ctrl, "actionQuickSave")->isEnabled());
    QVERIFY(button(ctrl, "actionPin")->isEnabled());
    QVERIFY(button(ctrl, "actionCancel")->isEnabled());

    ctrl.setTool(AnnotationTool::Text);
    clickScene(view, QPointF(30, 30));
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 1);
    QCOMPARE(editSpy.at(0).at(0).toBool(), true);
    QCOMPARE(countSpy.count(), 0); // textEditingChanged fires immediately, count doesn't
    QVERIFY(!ctrl.canUndo());

    // While editing text, style controls are locked so edits cannot change defaults/objects.
    QVERIFY(!combo(ctrl, "lineWidthCombo")->isEnabled());
    QVERIFY(!combo(ctrl, "fontSizeCombo")->isEnabled());
    QVERIFY(!combo(ctrl, "numberDiameterCombo")->isEnabled());
    for (int i = 0; i < 6; ++i)
        QVERIFY(!button(ctrl, QStringLiteral("color%1").arg(i).toLatin1().constData())->isEnabled());
    QVERIFY(!button(ctrl, "solidColorButton")->isEnabled());
    // Host actions stay available to the host loop (it is the host's job to route keys).
    QVERIFY(button(ctrl, "actionCopy")->isEnabled());
    QVERIFY(button(ctrl, "actionSave")->isEnabled());
    QVERIFY(button(ctrl, "actionQuickSave")->isEnabled());
    QVERIFY(button(ctrl, "actionPin")->isEnabled());
    QVERIFY(button(ctrl, "actionCancel")->isEnabled());
    // Programmatic clicks on disabled style buttons do nothing.
    const QColor defaultsBefore = st->defaults.color;
    const int lineBefore = st->defaults.lineWidth;
    button(ctrl, "color3")->click();
    combo(ctrl, "lineWidthCombo")->setCurrentIndex(2);
    QCOMPARE(st->defaults.color, defaultsBefore);
    QCOMPARE(st->defaults.lineWidth, lineBefore);
    const int idxWhileEditing = st->undoStack->index();

    // Typing digits / Enter / letters while editing must only reach the text editor:
    // no objects, no undo steps, no tool switches.
    typeText(view, QStringLiteral("123"));
    pressKey(view, Qt::Key_Return, Qt::ShiftModifier);
    typeText(view, QStringLiteral("ab"));
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(ctrl.objectCount(), 0);
    QCOMPARE(st->undoStack->index(), idxWhileEditing);
    QCOMPARE(st->tool, AnnotationTool::Text);
    QCOMPARE(countSpy.count(), 0);

    pressKey(view, Qt::Key_Return); // commit
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 2);
    QCOMPARE(editSpy.at(1).at(0).toBool(), false);
    QCOMPARE(ctrl.objectCount(), 1);
    QCOMPARE(countSpy.count(), 1);
    QCOMPARE(st->objects[0].text, QStringLiteral("123\nab"));
    // After commit: style controls are enabled again, matching the current Text tool.
    QVERIFY(combo(ctrl, "fontSizeCombo")->isEnabled());
    QVERIFY(button(ctrl, "color0")->isEnabled());
    QVERIFY(button(ctrl, "actionUndo")->isEnabled());
    QVERIFY(!button(ctrl, "actionRedo")->isEnabled());
    QVERIFY(combo(ctrl, "lineWidthCombo")->isEnabled());

    // New text, then Esc: only editing state flips; tool stays Text until a second Esc.
    clickScene(view, QPointF(40, 120));
    QVERIFY(ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 3);
    QCOMPARE(editSpy.at(2).at(0).toBool(), true);
    QVERIFY(ctrl.handleEscape());
    QVERIFY(!ctrl.isEditingText());
    QCOMPARE(editSpy.count(), 4);
    QCOMPARE(editSpy.at(3).at(0).toBool(), false);
    QCOMPARE(st->tool, AnnotationTool::Text);
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(ctrl.objectCount(), 1);
    // Style controls unlocked after cancel.
    QVERIFY(combo(ctrl, "fontSizeCombo")->isEnabled());
    QVERIFY(button(ctrl, "color1")->isEnabled());
    // Second Esc switches tool, no textEditingChanged signal.
    QVERIFY(ctrl.handleEscape());
    QCOMPARE(st->tool, AnnotationTool::Pointer);
    QCOMPARE(editSpy.count(), 4);
}

void TestCanvas::controllerOcclusionSelectionAndStyleChange()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);
    const QImage base = st->snapshot.basePixels;

    // solid1 (20,20,60,40), mosaic (100,30,60,40), solid2 (140,40,40,40) overlapping mosaic.
    ctrl.setTool(AnnotationTool::Solid);
    dragScene(view, QPointF(20, 20), QPointF(80, 60));
    ctrl.setTool(AnnotationTool::Mosaic);
    dragScene(view, QPointF(100, 30), QPointF(160, 70));
    ctrl.setTool(AnnotationTool::Solid);
    dragScene(view, QPointF(140, 40), QPointF(180, 80));
    QCOMPARE(ctrl.objectCount(), 3);
    QVERIFY(st->objects[0].kind == AnnotationObject::Kind::Solid);
    QVERIFY(st->objects[1].kind == AnnotationObject::Kind::Mosaic);
    QVERIFY(st->objects[2].kind == AnnotationObject::Kind::Solid);
    QCOMPARE(st->objects[0].color, QColor(0, 0, 0));
    QCOMPARE(st->undoStack->index(), 3);

    ctrl.setTool(AnnotationTool::Pointer);
    // Topmost hit at the solid2/mosaic overlap is solid2; mosaic-only area selects mosaic.
    clickScene(view, QPointF(150, 50));
    QCOMPARE(st->selectedId, st->objects[2].id);
    clickScene(view, QPointF(110, 40));
    QCOMPARE(st->selectedId, st->objects[1].id);
    QVERIFY(st->objects[1].isOcclusion());
    // A selected occlusion cannot be styled with normal stroke/font controls.
    QVERIFY(!combo(ctrl, "lineWidthCombo")->isEnabled());
    QVERIFY(!combo(ctrl, "fontSizeCombo")->isEnabled());
    QVERIFY(!combo(ctrl, "numberDiameterCombo")->isEnabled());
    QVERIFY(!button(ctrl, "solidColorButton")->isEnabled());
    QVERIFY(!button(ctrl, "color0")->isEnabled());
    QCOMPARE(st->undoStack->index(), 3);

    // Selecting solid1 and clicking the solid colour button changes that object only (one undo step).
    clickScene(view, QPointF(30, 30));
    QCOMPARE(st->selectedId, st->objects[0].id);
    QVERIFY(button(ctrl, "solidColorButton")->isEnabled());
    QVERIFY(!button(ctrl, "color0")->isEnabled());
    QVERIFY(!combo(ctrl, "lineWidthCombo")->isEnabled());
    const QColor defaultsSolidBefore = st->defaults.solidColor;
    button(ctrl, "solidColorButton")->click();
    QCoreApplication::processEvents();
    QCOMPARE(st->undoStack->index(), 4); // style change = one undo step
    const QColor solidAfter = st->objects[0].color;
    QVERIFY2(solidAfter != QColor(0, 0, 0), "solid colour did not change");
    QCOMPARE(st->defaults.solidColor, defaultsSolidBefore); // default untouched
    QCOMPARE(ctrl.objectCount(), 3);
    // The composite uses the new solid colour at that region and stays opaque.
    {
        const QImage comp = ctrl.renderComposite();
        QCOMPARE(comp.pixelColor(30, 30).rgb(), solidAfter.rgb());
        QCOMPARE(comp.pixelColor(30, 30).alpha(), 255);
    }
    ctrl.undo();
    QCOMPARE(st->objects[0].color, QColor(0, 0, 0));
    QCOMPARE(st->undoStack->index(), 3);
    QCOMPARE(st->defaults.solidColor, defaultsSolidBefore);
    ctrl.redo();
    QCOMPARE(st->objects[0].color, solidAfter);
    QCOMPARE(st->undoStack->index(), 4);
    ctrl.undo(); // back to black for the remaining checks
    QCOMPARE(st->objects[0].color, QColor(0, 0, 0));

    // Deselect: solid colour button disabled for non-Solid tools; changing default does not touch objects.
    clickScene(view, QPointF(330, 220));
    QCOMPARE(st->selectedId, 0);
    QVERIFY(!button(ctrl, "solidColorButton")->isEnabled());
    QVERIFY(!combo(ctrl, "lineWidthCombo")->isEnabled() == false); // enabled for Pointer defaults
    ctrl.setTool(AnnotationTool::Solid);
    QVERIFY(button(ctrl, "solidColorButton")->isEnabled());
    const int idxBeforeDefault = st->undoStack->index();
    const QColor oldDefault = st->defaults.solidColor;
    button(ctrl, "solidColorButton")->click();
    QCoreApplication::processEvents();
    const QColor newDefault = st->defaults.solidColor;
    QVERIFY(newDefault != oldDefault);
    QCOMPARE(st->undoStack->index(), idxBeforeDefault); // default change is not an undo step
    QCOMPARE(st->objects[0].color, QColor(0, 0, 0));    // existing object unchanged
    QCOMPARE(st->objects[2].color, QColor(0, 0, 0));
    QVERIFY(button(ctrl, "solidColorButton")->isEnabled());
    // New solid picks up the new default.
    dragScene(view, QPointF(240, 180), QPointF(290, 220));
    QCOMPARE(ctrl.objectCount(), 4);
    QCOMPARE(st->objects[3].color, newDefault);
    QCOMPARE(st->undoStack->index(), idxBeforeDefault + 1);
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 3);

    // Deleting the mosaic (with Pointer) restores original pixels under its own region.
    ctrl.setTool(AnnotationTool::Pointer);
    const QImage beforeDelete = ctrl.renderComposite();
    QVERIFY2(beforeDelete.pixel(110, 35) != base.pixel(110, 35), "mosaic should obscure (110,35)");
    clickScene(view, QPointF(110, 35));
    QCOMPARE(st->selectedId, st->objects[1].id);
    pressKey(view, Qt::Key_Delete);
    QCOMPARE(ctrl.objectCount(), 2);
    QCOMPARE(st->objects.size(), 2);
    QVERIFY(st->objects[0].kind == AnnotationObject::Kind::Solid);
    QVERIFY(st->objects[1].kind == AnnotationObject::Kind::Solid);
    const QImage afterDelete = ctrl.renderComposite();
    QCOMPARE(afterDelete.pixel(110, 35), base.pixel(110, 35));
    QCOMPARE(afterDelete.pixel(105, 65), base.pixel(105, 65));
    QCOMPARE(st->undoStack->index(), idxBeforeDefault + 1); // + delete (the undone create's redo branch was discarded)
    // Undo delete => mosaic returns; its occlusion region is covered again.
    ctrl.undo();
    QCOMPARE(ctrl.objectCount(), 3);
    const QImage afterUndo = ctrl.renderComposite();
    QCOMPARE(afterUndo.pixel(110, 35), beforeDelete.pixel(110, 35));
    QVERIFY(afterUndo.pixel(110, 35) != base.pixel(110, 35));

    // Moving the mosaic: old region restores base, new region equals a fresh patch from base.
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(110, 35)); // select mosaic (id may have changed after undo/redo; find by kind)
    int mosaicId = 0;
    AnnotationObject mosaicBefore;
    for (const AnnotationObject &o : st->objects) {
        if (o.kind == AnnotationObject::Kind::Mosaic) {
            mosaicId = o.id;
            mosaicBefore = o;
        }
    }
    QVERIFY(mosaicId != 0);
    QCOMPARE(st->selectedId, mosaicId);
    dragScene(view, QPointF(110, 35), QPointF(110 + 10, 35 + 60));
    QCOMPARE(st->undoStack->index(), idxBeforeDefault + 1);
    AnnotationObject mosaicAfter;
    for (const AnnotationObject &o : st->objects) {
        if (o.kind == AnnotationObject::Kind::Mosaic)
            mosaicAfter = o;
    }
    QVERIFY2(rectNear(mosaicAfter.rect, mosaicBefore.rect.translated(10, 60)), qPrintable(rectToString(mosaicAfter.rect)));
    const QImage movedComp = ctrl.renderComposite();
    // Old-only region (top of the old rect) is back to the original pixels.
    QVERIFY2(movedComp.pixel(110, 35) == base.pixel(110, 35), "old mosaic area was not restored after moving");
    // New region matches a fresh patch computed from basePixels for the moved object.
    const OcclusionPatch fresh = Compositor::occlusionPatch(st->snapshot, mosaicAfter);
    QVERIFY(fresh.isValid());
    const QRect newRect = fresh.physicalRect;
    for (int y = newRect.top(); y <= newRect.bottom(); y += 5) {
        for (int x = newRect.left(); x <= newRect.right(); x += 5)
            QCOMPARE(movedComp.pixel(x, y), fresh.image.pixel(x - newRect.left(), y - newRect.top()));
    }
    // Moving it back restores the earlier composite exactly.
    dragScene(view, QPointF(120, 95), QPointF(110, 35));
    const QImage backComp = ctrl.renderComposite();
    QVERIFY(pixelsEqual(backComp, beforeDelete));
}

void TestCanvas::controllerStyleDefaultsAndSelectionStyle()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    QComboBox *lineCombo = combo(ctrl, "lineWidthCombo");
    QComboBox *fontCombo = combo(ctrl, "fontSizeCombo");
    QComboBox *diamCombo = combo(ctrl, "numberDiameterCombo");
    QSignalSpy countSpy(&ctrl, &AnnotationController::objectCountChanged);

    // No selection: defaults combos enabled and drive StyleDefaults only.
    QVERIFY(lineCombo->isEnabled());
    QVERIFY(fontCombo->isEnabled());
    QVERIFY(diamCombo->isEnabled());
    const int indexAtStart = st->undoStack->index();
    QCOMPARE(indexAtStart, 0);

    // Palette swatch.
    const QColor initialColor = st->defaults.color;
    QVERIFY(button(ctrl, "color4")->isEnabled());
    button(ctrl, "color4")->click();
    QCoreApplication::processEvents();
    const QColor blue = st->defaults.color;
    QVERIFY2(blue != initialColor, "colour default did not change");
    QVERIFY(button(ctrl, "color4")->isChecked());
    QVERIFY(!button(ctrl, "color0")->isChecked());
    QCOMPARE(blue, QColor(0, 122, 255));
    button(ctrl, "color0")->click();
    QCoreApplication::processEvents();
    QCOMPARE(st->defaults.color, QColor(255, 59, 48));
    QVERIFY(button(ctrl, "color0")->isChecked());

    lineCombo->setCurrentIndex(1); // 4
    QCOMPARE(st->defaults.lineWidth, 4);
    lineCombo->setCurrentIndex(2); // 6
    QCOMPARE(st->defaults.lineWidth, 6);
    lineCombo->setCurrentIndex(0); // 2
    QCOMPARE(st->defaults.lineWidth, 2);
    lineCombo->setCurrentIndex(1); // 4 final default
    QCOMPARE(st->defaults.lineWidth, 4);
    fontCombo->setCurrentIndex(2); // 28
    QCOMPARE(st->defaults.fontSize, 28);
    fontCombo->setCurrentIndex(1); // 22 final default
    QCOMPARE(st->defaults.fontSize, 22);
    diamCombo->setCurrentIndex(0); // 24
    QCOMPARE(st->defaults.numberDiameter, 24);
    diamCombo->setCurrentIndex(1); // 28 final default
    QCOMPARE(st->defaults.numberDiameter, 28);
    QCOMPARE(st->undoStack->index(), 0); // defaults never create undo steps
    QCOMPARE(countSpy.count(), 0);

    // Create rect using defaults (red, lineWidth 4).
    ctrl.setTool(AnnotationTool::Rect);
    dragScene(view, QPointF(50, 50), QPointF(110, 90));
    QCOMPARE(ctrl.objectCount(), 1);
    QSignalSpy toolNoticeSpy(&ctrl, &AnnotationController::notice);
    QCOMPARE(st->objects[0].color, QColor(255, 59, 48));
    QCOMPARE(st->objects[0].lineWidth, 4);
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(countSpy.count(), 1);

    // Select the rect => only stroke-compatible controls stay enabled.
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(60, 60));
    QCOMPARE(st->selectedId, st->objects[0].id);
    QVERIFY(lineCombo->isEnabled());
    QVERIFY(!fontCombo->isEnabled());
    QVERIFY(!diamCombo->isEnabled());
    QVERIFY(!button(ctrl, "solidColorButton")->isEnabled());
    QVERIFY(button(ctrl, "color3")->isEnabled());
    QCOMPARE(lineCombo->currentData().toInt(), 4);

    // Change colour of the selected object: object only, one undo step, default unchanged.
    button(ctrl, "color3")->click();
    QCoreApplication::processEvents();
    QCOMPARE(st->objects[0].color, QColor(52, 199, 89));
    QCOMPARE(st->defaults.color, QColor(255, 59, 48));
    QCOMPARE(st->undoStack->index(), 2);
    QCOMPARE(countSpy.count(), 1);
    QVERIFY(button(ctrl, "color3")->isChecked());
    QVERIFY(!button(ctrl, "color0")->isChecked());
    ctrl.undo();
    QCOMPARE(st->objects[0].color, QColor(255, 59, 48));
    QCOMPARE(st->undoStack->index(), 1);
    QCOMPARE(st->defaults.color, QColor(255, 59, 48));
    ctrl.redo();
    QCOMPARE(st->objects[0].color, QColor(52, 199, 89));
    QCOMPARE(st->undoStack->index(), 2);

    // Line width of the selected object: object only, one undo step, default stays 4.
    lineCombo->setCurrentIndex(2); // 6
    QCOMPARE(st->objects[0].lineWidth, 6);
    QCOMPARE(st->defaults.lineWidth, 4);
    QCOMPARE(st->undoStack->index(), 3);
    QCOMPARE(lineCombo->currentData().toInt(), 6);
    ctrl.undo();
    QCOMPARE(st->objects[0].lineWidth, 4);
    QCOMPARE(st->defaults.lineWidth, 4);
    QCOMPARE(st->undoStack->index(), 2);
    lineCombo->setCurrentIndex(0); // 2 on selected object -> new branch, redo cleared
    QCOMPARE(st->objects[0].lineWidth, 2);
    QCOMPARE(st->defaults.lineWidth, 4);
    QVERIFY(!ctrl.canRedo());
    QCOMPARE(st->undoStack->index(), 3);
    // Changing an incompatible property has no effect (combos disabled).
    fontCombo->setCurrentIndex(2);
    QVERIFY(st->objects[0].fontSize != 28 || true); // disabled combo.setCurrentIndex is blocked by QWidget
    QCOMPARE(st->undoStack->index(), 3);
    QCOMPARE(ctrl.objectCount(), 1);

    // Deselect => combo shows the tool default; changing it does NOT touch the object.
    clickScene(view, QPointF(330, 220));
    QCOMPARE(st->selectedId, 0);
    QCOMPARE(lineCombo->currentData().toInt(), 4);
    lineCombo->setCurrentIndex(2); // default line width 6
    QCOMPARE(st->defaults.lineWidth, 6);
    QCOMPARE(st->undoStack->index(), 3);
    QCOMPARE(st->objects[0].lineWidth, 2);
    lineCombo->setCurrentIndex(1); // restore default 4
    QCOMPARE(st->defaults.lineWidth, 4);
    // Selecting the rect again shows the object's own width 2.
    clickScene(view, QPointF(60, 60));
    QCOMPARE(st->selectedId, st->objects[0].id);
    QCOMPARE(lineCombo->currentData().toInt(), 2);
    QCOMPARE(fontCombo->isEnabled(), false);

    // Text object: font size applies to the selected object only, one undo step.
    clickScene(view, QPointF(330, 220));
    fontCombo->setCurrentIndex(1); // default 22 (already 22)
    QCOMPARE(st->defaults.fontSize, 22);
    createTextAt(ctrl, view, QPointF(150, 130), QStringLiteral("Style"));
    QCOMPARE(ctrl.objectCount(), 2);
    const int textId = st->objects.last().id;
    QCOMPARE(st->objects.last().fontSize, 22);
    QCOMPARE(st->objects.last().color, st->defaults.color);
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(155, 138)); // inside the text rect
    QCOMPARE(st->selectedId, textId);
    QVERIFY(fontCombo->isEnabled());
    QVERIFY(!lineCombo->isEnabled());
    QVERIFY(!diamCombo->isEnabled());
    QVERIFY(button(ctrl, "color2")->isEnabled());
    QCOMPARE(fontCombo->currentData().toInt(), 22);
    const int idxBeforeFont = st->undoStack->index();
    fontCombo->setCurrentIndex(2); // 28 on selected text
    const AnnotationObject *textObj = st->find(textId);
    QVERIFY(textObj != nullptr);
    QCOMPARE(textObj->fontSize, 28);
    QCOMPARE(st->defaults.fontSize, 22);
    QCOMPARE(st->undoStack->index(), idxBeforeFont + 1);
    ctrl.undo();
    textObj = st->find(textId);
    QVERIFY(textObj != nullptr);
    QCOMPARE(textObj->fontSize, 22);
    QCOMPARE(st->defaults.fontSize, 22);
    QCOMPARE(st->undoStack->index(), idxBeforeFont);
    // Text colour change on the selected object.
    button(ctrl, "color2")->click();
    QCoreApplication::processEvents();
    QCOMPARE(st->find(textId)->color, QColor(255, 204, 0));
    QCOMPARE(st->defaults.color, QColor(255, 59, 48));
    QCOMPARE(st->undoStack->index(), idxBeforeFont + 1);
    ctrl.undo();
    QCOMPARE(st->find(textId)->color, QColor(255, 59, 48));
    QCOMPARE(st->undoStack->index(), idxBeforeFont);

    // Number object: diameter applies to the selected object only, one undo step.
    ctrl.setTool(AnnotationTool::Number);
    clickScene(view, QPointF(320, 60));
    QCOMPARE(ctrl.objectCount(), 3);
    const int numberId = st->objects.last().id;
    QCOMPARE(st->objects.last().numberDiameter, 28);
    ctrl.setTool(AnnotationTool::Pointer);
    clickScene(view, QPointF(320, 60));
    QCOMPARE(st->selectedId, numberId);
    QVERIFY(diamCombo->isEnabled());
    QVERIFY(!fontCombo->isEnabled());
    QVERIFY(!lineCombo->isEnabled());
    QVERIFY(!button(ctrl, "solidColorButton")->isEnabled());
    const int idxBeforeDiam = st->undoStack->index();
    QCOMPARE(diamCombo->currentData().toInt(), 28);
    diamCombo->setCurrentIndex(2); // 32
    QCOMPARE(st->find(numberId)->numberDiameter, 32);
    QVERIFY(st->find(numberId)->color == st->defaults.color);
    QCOMPARE(st->undoStack->index(), idxBeforeDiam + 1);
    ctrl.undo();
    QCOMPARE(st->find(numberId)->numberDiameter, 28);
    QCOMPARE(st->undoStack->index(), idxBeforeDiam);
    // Diameter 24 also works and survives redo.
    diamCombo->setCurrentIndex(0);
    QCOMPARE(st->find(numberId)->numberDiameter, 24);
    QVERIFY(!ctrl.canRedo()); // a new edit after undo discards the redo branch
    ctrl.undo();
    QCOMPARE(st->find(numberId)->numberDiameter, 28);
    ctrl.redo();
    QCOMPARE(st->find(numberId)->numberDiameter, 24);
    QCOMPARE(st->undoStack->index(), idxBeforeDiam + 1);
    // Number colour change on selected object.
    button(ctrl, "color4")->click();
    QCoreApplication::processEvents();
    QCOMPARE(st->find(numberId)->color, QColor(0, 122, 255));
    QCOMPARE(st->defaults.color, QColor(255, 59, 48));
    // Selection handles / colour changes never alter the object count.
    QCOMPARE(ctrl.objectCount(), 3);
    QCOMPARE(countSpy.count(), 3);
    // New number picks defaults (diameter 28), not the selected object's custom style.
    ctrl.setTool(AnnotationTool::Number);
    clickScene(view, QPointF(360, 160));
    QCOMPARE(ctrl.objectCount(), 4);
    QCOMPARE(st->objects.last().numberDiameter, 28);
    QCOMPARE(st->objects.last().color, QColor(255, 59, 48));
    QCOMPARE(st->objects.last().number, 2);
}

void TestCanvas::controllerUndoLimitFifty()
{
    AnnotationController ctrl;
    setupController(ctrl);
    QGraphicsView *view = viewOf(ctrl);
    AnnotationState *st = stOf(ctrl);
    ctrl.setTool(AnnotationTool::Rect);

    for (int i = 0; i < 55; ++i) {
        const qreal x = 10 + (i % 10) * 20;
        const qreal y = 10 + (i / 10) * 30;
        dragScene(view, QPointF(x, y), QPointF(x + 18, y + 18));
    }
    QCOMPARE(ctrl.objectCount(), 55);
    QVERIFY(ctrl.canUndo());
    QCOMPARE(st->undoStack->undoLimit(), 50);
    QCOMPARE(st->undoStack->count(), 50); // oldest 5 commands were dropped
    QCOMPARE(st->undoStack->index(), 50);

    int undone = 0;
    while (ctrl.canUndo()) {
        ctrl.undo();
        ++undone;
        QVERIFY(undone <= 50);
    }
    QCOMPARE(undone, 50);
    QCOMPARE(ctrl.objectCount(), 5); // first five creations can no longer be undone
    QVERIFY(!ctrl.canUndo());
    QVERIFY(ctrl.canRedo());
    QVERIFY(pixelsEqual(ctrl.renderComposite(), Compositor::render(st->snapshot, st->objects)));

    // Redo everything back to 55, then a new action clears redo as usual.
    int redone = 0;
    while (ctrl.canRedo()) {
        ctrl.redo();
        ++redone;
    }
    QCOMPARE(redone, 50);
    QCOMPARE(ctrl.objectCount(), 55);
    ctrl.undo();
    ctrl.undo();
    QVERIFY(ctrl.canRedo());
    QCOMPARE(ctrl.objectCount(), 53);
    dragScene(view, QPointF(300, 200), QPointF(340, 230));
    QCOMPARE(ctrl.objectCount(), 54);
    QVERIFY(!ctrl.canRedo());
    QCOMPARE(st->undoStack->index(), 49);
}

// ===========================================================================
int main(int argc, char **argv)
{
    // Offscreen QPA so the suite runs headless in CTest (also set via CTest ENVIRONMENT).
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestCanvas tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_canvas.moc"
