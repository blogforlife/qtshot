#pragma once

// Minimal test doubles for the platform boundaries used by PinManager.
// ImageOutputService is Agent C's real implementation; it is driven by the fake
// clipboard below (never touches the system clipboard).

#include <QImage>
#include <QPointF>
#include <QString>
#include <QVector>

#include "contracts/Platform.h"
#include "contracts/Types.h"

class FakeClipboardService : public qtshot::IClipboardService {
public:
    bool hasImageFlag = true;
    QImage image;
    QString failError;
    int readCalls = 0;
    int writeCalls = 0;
    mutable int hasImageCalls = 0;

    bool hasImage() const override
    {
        ++hasImageCalls;
        return hasImageFlag && !image.isNull();
    }

    bool readImage(QImage *out, QString *error) override
    {
        ++readCalls;
        if (!failError.isEmpty()) {
            if (error)
                *error = failError;
            return false;
        }
        if (image.isNull()) {
            if (error)
                *error = QStringLiteral("剪贴板中没有图片");
            return false;
        }
        if (out)
            *out = image;
        return true;
    }

    bool writeImage(const QImage &img, QString *error) override
    {
        Q_UNUSED(error);
        ++writeCalls;
        image = img;
        hasImageFlag = true;
        return true;
    }
};

class FakeScreenService : public qtshot::IScreenService {
public:
    QVector<qtshot::MonitorInfo> list;

    QVector<qtshot::MonitorInfo> monitors() const override { return list; }

    qtshot::MonitorInfo monitorForPoint(const QPointF &globalLogical, bool *ok = nullptr) const override
    {
        for (const auto &m : list) {
            if (m.logicalGeometry.contains(globalLogical)) {
                if (ok)
                    *ok = true;
                return m;
            }
        }
        if (ok)
            *ok = false;
        return list.isEmpty() ? qtshot::MonitorInfo{} : list.first();
    }

    bool captureMonitor(const qtshot::MonitorInfo &, qtshot::FrozenFrame *, QString *) override
    {
        return false;
    }
};
