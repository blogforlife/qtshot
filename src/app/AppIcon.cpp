#include "AppIcon.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace qtshot {

QIcon makeAppIcon()
{
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);

        const qreal s = size;
        const QRectF body(s * 0.06, s * 0.06, s * 0.88, s * 0.88);
        const qreal radius = s * 0.22;
        QLinearGradient bg(body.topLeft(), body.bottomRight());
        bg.setColorAt(0.0, QColor(23, 183, 200));
        bg.setColorAt(1.0, QColor(19, 107, 190));
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(body, radius, radius);

        if (size >= 24) {
            QPainterPath shine;
            shine.moveTo(s * 0.06, s * 0.50);
            shine.cubicTo(s * 0.32, s * 0.32, s * 0.64, s * 0.56, s * 0.94, s * 0.28);
            shine.lineTo(s * 0.94, s * 0.06);
            shine.lineTo(s * 0.06, s * 0.06);
            shine.closeSubpath();
            p.setBrush(QColor(255, 255, 255, 26));
            p.drawPath(shine);
        }

        // Crop corners + an inner pick frame. Kept thick enough for a 16 px tray.
        QPen pen(Qt::white, qMax<qreal>(1.4, s * 0.085), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const qreal l = s * 0.28;
        const qreal t = s * 0.28;
        const qreal r = s * 0.72;
        const qreal b = s * 0.72;
        const qreal arm = s * 0.14;
        p.drawLine(QPointF(l, t + arm), QPointF(l, t));
        p.drawLine(QPointF(l, t), QPointF(l + arm, t));
        p.drawLine(QPointF(r - arm, t), QPointF(r, t));
        p.drawLine(QPointF(r, t), QPointF(r, t + arm));
        p.drawLine(QPointF(r, b - arm), QPointF(r, b));
        p.drawLine(QPointF(r, b), QPointF(r - arm, b));
        p.drawLine(QPointF(l + arm, b), QPointF(l, b));
        p.drawLine(QPointF(l, b), QPointF(l, b - arm));

        if (size >= 24) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 235));
            p.drawEllipse(QPointF(s * 0.50, s * 0.50), s * 0.065, s * 0.065);
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

} // namespace qtshot
