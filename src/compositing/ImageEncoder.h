#pragma once

// Encoding + file naming + atomic write helpers shared by ImageOutputService.
// Only PNG and JPEG are produced. PNG keeps alpha losslessly; JPEG flattens transparency
// onto pure white, 8-bit RGB, quality 95, and writes no metadata blocks.

#include "contracts/Types.h"

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QString>

namespace qtshot {

class ImageEncoder {
public:
    static QImage prepareForFormat(const QImage &image, ImageFormat format);
    static QByteArray encode(const QImage &image, ImageFormat format, QString *error = nullptr);

    static QString baseName(const QDateTime &now = QDateTime::currentDateTime());
    static QString extensionFor(ImageFormat format);
    static QString defaultFileName(ImageFormat format, const QDateTime &now = QDateTime::currentDateTime());
    static ImageFormat formatForPath(const QString &path, ImageFormat fallback);
    static QString ensureExtension(const QString &path, ImageFormat format);
    static QString uniquePath(const QString &dirPath, const QString &baseName, ImageFormat format);

    static bool writeAtomically(const QString &path, const QByteArray &bytes, QString *error = nullptr);
    static QString friendlySaveError(const QString &path, const QString &rawError);
    static QString friendlyEncodeError(ImageFormat format, const QString &rawError);
};

} // namespace qtshot
