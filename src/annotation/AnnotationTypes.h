#pragma once

// Document model shared by the annotation canvas, the compositor and the tests.
// Geometry is in logical canvas coordinates (0..logicalSize); the compositor maps it to
// physical pixels of SelectionSnapshot::basePixels using scaleX/scaleY.

#include "contracts/Types.h"

#include <QColor>
#include <QPair>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

namespace qtshot {

struct AnnotationObject {
    enum class Kind {
        Rect,
        Ellipse,
        Arrow,
        Text,
        Number,
        Mosaic,
        Blur,
        Solid,
    };

    int id = 0;                          // Unique within one snapshot session; assigned by the controller.
    Kind kind = Kind::Rect;
    QRectF rect;                         // Logical bounds. Arrow: normalized(start, end). Number: square.
    QPointF start;                       // Arrow start (logical).
    QPointF end;                         // Arrow tip (logical).
    QColor color = QColor(255, 59, 48);  // Stroke/text/number/circle color, or solid occlusion fill.
    int lineWidth = 4;                   // Logical pixels: 2, 4 or 6.
    int fontSize = 22;                   // Logical pixels: 16, 22 or 28.
    int numberDiameter = 28;             // Logical pixels: 24, 28 or 32.
    int number = 0;                      // 1-based number shown by Kind::Number.
    QString text;                        // Kind::Text content (UTF-8, may contain '\n').
    qreal textWrapWidth = 0.0;           // Logical wrap width used for layout (0 => rect.width()).
    int mosaicBlock = 16;                // Fixed logical pixel block size for Mosaic.
    int blurRadius = 16;                 // Fixed logical pixel radius for Blur.

    bool isOcclusion() const;
    bool isNormal() const { return !isOcclusion(); }
    static Kind kindForTool(AnnotationTool tool);
    static bool isOcclusionTool(AnnotationTool tool);
    static bool isShapeTool(AnnotationTool tool); // Rect, Ellipse, Arrow, Mosaic, Blur, Solid.
    static bool isDrawingTool(AnnotationTool tool) { return tool != AnnotationTool::Pointer; }
};

enum class Handle {
    None,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
    ArrowStart,
    ArrowEnd,
};

QPointF clampPointToCanvas(const QPointF &point, const QSizeF &canvasSize);
QRectF objectRect(const AnnotationObject &obj);
QRectF objectVisualBounds(const AnnotationObject &obj);
QVector<QPair<Handle, QPointF>> objectHandles(const AnnotationObject &obj);
bool objectHasResizeHandles(const AnnotationObject &obj);
QPointF handlePoint(const AnnotationObject &obj, Handle handle);
bool objectHitTest(const AnnotationObject &obj, const QPointF &pos, qreal tolerance);
Handle objectHandleAt(const AnnotationObject &obj, const QPointF &pos, qreal tolerance);
bool applyHandleDrag(AnnotationObject &obj, Handle handle, const QPointF &pointer, const QPointF &dragOrigin,
                     const QSizeF &canvasSize, bool shift);
bool moveObject(AnnotationObject &obj, const QPointF &delta, const QSizeF &canvasSize);
void syncArrowRect(AnnotationObject &obj);
bool sameGeometry(const AnnotationObject &a, const AnnotationObject &b);
AnnotationObject makeProtoObject(int id, AnnotationTool tool, const QPointF &start, const StyleDefaults &defaults);

// Maps a logical rectangle to the physical pixel region it covers (floor/ceil, clamped to pixelSize).
QRect physicalRegionForLogicalRect(const QRectF &logicalRect, qreal scaleX, qreal scaleY, const QSize &pixelSize);

} // namespace qtshot
