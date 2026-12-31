#pragma once

#include <QDateTime>
#include <QPointF>
#include <QSizeF>
#include <QString>

#include "contracts/Types.h"

// One persisted pin. "active" rows are open (or waiting to be restored) pins;
// "history" rows are closed pins kept for Ctrl+3. Both share one SQLite table.
struct PinRecord {
    qint64 seq = 0;                 // SQLite AUTOINCREMENT order (creation order)
    QString id;                     // UUID without braces
    QString fileName;               // PNG file name relative to pinsDir()
    QString state = QStringLiteral("active"); // "active" | "history"
    qtshot::PinSource source = qtshot::PinSource::Screenshot;
    QPointF position;               // global logical top-left of the window
    QSizeF logicalSize;             // logical size at zoom 1.0 / rotation 0
    qreal zoom = 1.0;               // 0.10 .. 4.00
    int rotation = 0;               // 0 / 90 / 180 / 270 (clockwise)
    bool flipH = false;
    bool flipV = false;
    qreal opacity = 1.0;            // 0.10 .. 1.00, image layer only
    bool topmost = true;
    bool locked = false;
    QDateTime createdAt;
    QDateTime closedAt;             // invalid for active rows
};
