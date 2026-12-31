#include "Compositor.h"

#include "annotation/AnnotationText.h"

#include <QFontMetricsF>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace qtshot {
namespace {

constexpr qreal kPi = 3.14159265358979323846;

void boxBlurHorizontal(QImage &image, int radius)
{
    if (radius <= 0 || image.isNull())
        return;
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0)
        return;
    QImage output(w, h, QImage::Format_ARGB32);
    const int window = 2 * radius + 1;
    for (int y = 0; y < h; ++y) {
        const QRgb *src = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        QRgb *dst = reinterpret_cast<QRgb *>(output.scanLine(y));
        qint64 sr = 0;
        qint64 sg = 0;
        qint64 sb = 0;
        qint64 sa = 0;
        for (int k = -radius; k <= radius; ++k) {
            const QRgb c = src[qBound(0, k, w - 1)];
            sr += qRed(c);
            sg += qGreen(c);
            sb += qBlue(c);
            sa += qAlpha(c);
        }
        for (int x = 0; x < w; ++x) {
            dst[x] = qRgba(static_cast<int>(sr / window), static_cast<int>(sg / window),
                           static_cast<int>(sb / window), static_cast<int>(sa / window));
            const QRgb outgoing = src[qBound(0, x - radius, w - 1)];
            const QRgb incoming = src[qBound(0, x + radius + 1, w - 1)];
            sr += qRed(incoming) - qRed(outgoing);
            sg += qGreen(incoming) - qGreen(outgoing);
            sb += qBlue(incoming) - qBlue(outgoing);
            sa += qAlpha(incoming) - qAlpha(outgoing);
        }
    }
    image = output;
}

void boxBlurVertical(QImage &image, int radius)
{
    if (radius <= 0 || image.isNull())
        return;
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0)
        return;
    QImage output(w, h, QImage::Format_ARGB32);
    const int window = 2 * radius + 1;
    for (int x = 0; x < w; ++x) {
        qint64 sr = 0;
        qint64 sg = 0;
        qint64 sb = 0;
        qint64 sa = 0;
        for (int k = -radius; k <= radius; ++k) {
            const QRgb c = reinterpret_cast<const QRgb *>(image.constScanLine(qBound(0, k, h - 1)))[x];
            sr += qRed(c);
            sg += qGreen(c);
            sb += qBlue(c);
            sa += qAlpha(c);
        }
        for (int y = 0; y < h; ++y) {
            reinterpret_cast<QRgb *>(output.scanLine(y))[x] =
                qRgba(static_cast<int>(sr / window), static_cast<int>(sg / window),
                      static_cast<int>(sb / window), static_cast<int>(sa / window));
            const QRgb outgoing = reinterpret_cast<const QRgb *>(image.constScanLine(qBound(0, y - radius, h - 1)))[x];
            const QRgb incoming =
                reinterpret_cast<const QRgb *>(image.constScanLine(qBound(0, y + radius + 1, h - 1)))[x];
            sr += qRed(incoming) - qRed(outgoing);
            sg += qGreen(incoming) - qGreen(outgoing);
            sb += qBlue(incoming) - qBlue(outgoing);
            sa += qAlpha(incoming) - qAlpha(outgoing);
        }
    }
    image = output;
}

QColor sanitizedColor(const QColor &color, const QColor &fallback)
{
    return color.isValid() ? color : fallback;
}

} // namespace

QImage Compositor::render(const SelectionSnapshot &snapshot, const QVector<AnnotationObject> &objects)
{
    const QImage &base = snapshot.basePixels;
    if (base.isNull())
        return QImage();

    const qreal sx = snapshot.scaleX > 0.0 ? snapshot.scaleX : 1.0;
    const qreal sy = snapshot.scaleY > 0.0 ? snapshot.scaleY : 1.0;
    QSizeF logical = snapshot.logicalSize;
    if (logical.width() <= 0.0 || logical.height() <= 0.0)
        logical = QSizeF(base.width() / sx, base.height() / sy);

    // Start from an exact copy of the original pixels (including alpha).
    QImage output = base.convertToFormat(QImage::Format_ARGB32);
    output = output.copy();
    if (output.isNull())
        return output;

    QPainter painter(&output);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);

    // 1. Occlusions first, each computed exclusively from the original basePixels.
    SelectionSnapshot effective = snapshot;
    effective.logicalSize = logical;
    for (const AnnotationObject &obj : objects) {
        if (!obj.isOcclusion())
            continue;
        const OcclusionPatch patch = occlusionPatch(effective, obj);
        if (!patch.isValid())
            continue;
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawImage(patch.physicalRect.topLeft(), patch.image);
        painter.restore();
    }

    // 2. All normal annotations above all occlusions, mapped to physical pixels.
    painter.save();
    painter.scale(sx, sy);
    painter.setClipRect(QRectF(QPointF(0.0, 0.0), logical));
    for (const AnnotationObject &obj : objects) {
        if (obj.isOcclusion())
            continue;
        paintAnnotation(painter, obj);
    }
    painter.restore();
    painter.end();
    return output;
}

OcclusionPatch Compositor::occlusionPatch(const SelectionSnapshot &snapshot, const AnnotationObject &object)
{
    OcclusionPatch result;
    const QImage &base = snapshot.basePixels;
    if (base.isNull() || !object.isOcclusion())
        return result;

    const qreal sx = snapshot.scaleX > 0.0 ? snapshot.scaleX : 1.0;
    const qreal sy = snapshot.scaleY > 0.0 ? snapshot.scaleY : 1.0;
    const QSizeF logical = (snapshot.logicalSize.width() > 0.0 && snapshot.logicalSize.height() > 0.0)
                               ? snapshot.logicalSize
                               : QSizeF(base.width() / sx, base.height() / sy);

    const QRect region = physicalRegionForLogicalRect(objectRect(object), sx, sy, base.size());
    if (region.isEmpty())
        return result;

    QImage patch(region.size(), QImage::Format_ARGB32);
    if (patch.isNull())
        return result;

    if (object.kind == AnnotationObject::Kind::Solid) {
        patch.fill(sanitizedColor(object.color, QColor(0, 0, 0)));
        result.image = patch;
        result.physicalRect = region;
        return result;
    }

    const QImage source = base.format() == QImage::Format_ARGB32 ? base : base.convertToFormat(QImage::Format_ARGB32);

    if (object.kind == AnnotationObject::Kind::Mosaic) {
        patch.fill(QColor(0, 0, 0));
        const int blockW = std::max(1, qRound(std::max(1, object.mosaicBlock) * sx));
        const int blockH = std::max(1, qRound(std::max(1, object.mosaicBlock) * sy));
        for (int by = 0; by < region.height(); by += blockH) {
            const int bh = std::min(blockH, region.height() - by);
            for (int bx = 0; bx < region.width(); bx += blockW) {
                const int bw = std::min(blockW, region.width() - bx);
                quint64 sumR = 0;
                quint64 sumG = 0;
                quint64 sumB = 0;
                quint64 sumA = 0;
                for (int y = 0; y < bh; ++y) {
                    const QRgb *line = reinterpret_cast<const QRgb *>(source.constScanLine(region.y() + by + y)) + region.x() + bx;
                    for (int x = 0; x < bw; ++x) {
                        const QRgb c = line[x];
                        const quint32 a = static_cast<quint32>(qAlpha(c));
                        sumR += static_cast<quint64>(qRed(c)) * a;
                        sumG += static_cast<quint64>(qGreen(c)) * a;
                        sumB += static_cast<quint64>(qBlue(c)) * a;
                        sumA += a;
                    }
                }
                int r = 0;
                int g = 0;
                int b = 0;
                if (sumA > 0) {
                    r = static_cast<int>(sumR / sumA);
                    g = static_cast<int>(sumG / sumA);
                    b = static_cast<int>(sumB / sumA);
                }
                const QRgb rgb = qRgb(r, g, b); // alpha forced to 255
                for (int y = 0; y < bh; ++y) {
                    QRgb *line = reinterpret_cast<QRgb *>(patch.scanLine(by + y));
                    for (int x = 0; x < bw; ++x)
                        line[bx + x] = rgb;
                }
            }
        }
    } else if (object.kind == AnnotationObject::Kind::Blur) {
        const int radX = std::max(1, qRound(std::max(1, object.blurRadius) * sx));
        const int radY = std::max(1, qRound(std::max(1, object.blurRadius) * sy));
        const QRect padded = region.adjusted(-radX, -radY, radX, radY);
        QImage work(padded.size(), QImage::Format_ARGB32);
        if (work.isNull())
            return result;
        const int baseW = base.width();
        const int baseH = base.height();
        // Padded crop of the ORIGINAL basePixels with edge clamping.
        for (int y = 0; y < padded.height(); ++y) {
            const int sourceY = qBound(0, padded.top() + y, baseH - 1);
            const QRgb *srcLine = reinterpret_cast<const QRgb *>(source.constScanLine(sourceY));
            QRgb *dstLine = reinterpret_cast<QRgb *>(work.scanLine(y));
            for (int x = 0; x < padded.width(); ++x)
                dstLine[x] = srcLine[qBound(0, padded.left() + x, baseW - 1)];
        }
        for (int pass = 0; pass < 3; ++pass) {
            boxBlurHorizontal(work, radX);
            boxBlurVertical(work, radY);
        }
        patch = work.copy(radX, radY, region.width(), region.height());
        if (patch.isNull())
            return result;
        for (int y = 0; y < patch.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(patch.scanLine(y));
            for (int x = 0; x < patch.width(); ++x) {
                const QRgb c = line[x];
                line[x] = qRgb(qRed(c), qGreen(c), qBlue(c)); // opaque
            }
        }
    }

    result.image = patch;
    result.physicalRect = region;
    return result;
}

void Compositor::arrowHead(const AnnotationObject &object, QPointF &leftWing, QPointF &rightWing)
{
    const QPointF tip = object.end;
    QPointF direction = object.start - object.end; // from the tip back toward the start
    const qreal length = std::hypot(direction.x(), direction.y());
    if (length < 1e-6) {
        leftWing = tip;
        rightWing = tip;
        return;
    }
    direction /= length;
    qreal head = std::max(10.0, object.lineWidth * 5.0 + 4.0);
    head = std::min(head, std::max(6.0, length * 0.75));
    const qreal angle = 26.0 * kPi / 180.0;
    const qreal cs = std::cos(angle);
    const qreal sn = std::sin(angle);
    const qreal ux = direction.x();
    const qreal uy = direction.y();
    leftWing = tip + QPointF((ux * cs - uy * sn) * head, (ux * sn + uy * cs) * head);
    rightWing = tip + QPointF((ux * cs + uy * sn) * head, (-ux * sn + uy * cs) * head);
}

void Compositor::paintAnnotation(QPainter &painter, const AnnotationObject &object)
{
    painter.save();
    const QColor color = sanitizedColor(object.color, QColor(255, 59, 48));

    switch (object.kind) {
    case AnnotationObject::Kind::Rect: {
        QPen pen(color, std::max(1, object.lineWidth));
        pen.setJoinStyle(Qt::MiterJoin);
        pen.setCapStyle(Qt::SquareCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(object.rect.normalized());
        break;
    }
    case AnnotationObject::Kind::Ellipse: {
        QPen pen(color, std::max(1, object.lineWidth));
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setCapStyle(Qt::RoundCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(object.rect.normalized());
        break;
    }
    case AnnotationObject::Kind::Arrow: {
        QPen pen(color, std::max(1, object.lineWidth));
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setCapStyle(Qt::RoundCap);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawLine(object.start, object.end);
        QPointF w1;
        QPointF w2;
        arrowHead(object, w1, w2);
        painter.drawLine(object.end, w1);
        painter.drawLine(object.end, w2);
        break;
    }
    case AnnotationObject::Kind::Text: {
        const qreal wrap = object.textWrapWidth > 0.0 ? object.textWrapWidth : object.rect.width();
        AnnotationText layout(object.text, std::max(1, object.fontSize), std::max(1.0, wrap));
        layout.paint(painter, object.rect.topLeft(), color, true);
        break;
    }
    case AnnotationObject::Kind::Number: {
        const QRectF r = object.rect.normalized();
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(r);
        if (color.lightness() > 200) {
            QPen edge(QColor(0, 0, 0, 70));
            edge.setWidthF(1.0);
            painter.setPen(edge);
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(r);
        }
        const QString digits = QString::number(object.number);
        QFont font;
        font.setFamilies(QStringList() << QStringLiteral("Segoe UI") << QStringLiteral("Arial")
                                       << QStringLiteral("Microsoft YaHei UI"));
        font.setBold(true);
        qreal pixelSize = std::max(8.0, r.height() * 0.56);
        font.setPixelSize(std::max(7, static_cast<int>(std::round(pixelSize))));
        QFontMetricsF metrics(font);
        const qreal textWidth = metrics.horizontalAdvance(digits);
        const qreal maxTextWidth = r.width() * 0.70;
        if (textWidth > maxTextWidth && textWidth > 0.0) {
            pixelSize = std::max(7.0, pixelSize * maxTextWidth / textWidth);
            font.setPixelSize(std::max(7, static_cast<int>(std::floor(pixelSize))));
        }
        QPainterPath path;
        path.addText(0.0, 0.0, font, digits);
        const QRectF textBounds = path.boundingRect();
        path.translate(r.center().x() - textBounds.center().x(), r.center().y() - textBounds.center().y());
        QPen outline(QColor(0, 0, 0, 215));
        outline.setWidthF(std::max(1.2, r.height() * 0.065));
        outline.setJoinStyle(Qt::RoundJoin);
        outline.setCapStyle(Qt::RoundCap);
        painter.setBrush(Qt::NoBrush);
        painter.strokePath(path, outline);
        painter.fillPath(path, Qt::white);
        break;
    }
    case AnnotationObject::Kind::Mosaic:
    case AnnotationObject::Kind::Blur:
    case AnnotationObject::Kind::Solid:
        // Occlusions are rendered from patches by render()/the preview; never as vectors.
        break;
    }

    painter.restore();
}

void Compositor::paintOcclusionPatch(QPainter &painter, const QImage &patch, const QRect &physicalRect,
                                      qreal scaleX, qreal scaleY)
{
    if (patch.isNull() || physicalRect.isEmpty())
        return;
    const qreal sx = scaleX > 0.0 ? scaleX : 1.0;
    const qreal sy = scaleY > 0.0 ? scaleY : 1.0;
    const QRectF target(physicalRect.x() / sx, physicalRect.y() / sy, physicalRect.width() / sx,
                        physicalRect.height() / sy);
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter.drawImage(target, patch, QRectF(patch.rect()));
    painter.restore();
}

} // namespace qtshot
