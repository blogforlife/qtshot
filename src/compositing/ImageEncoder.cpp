#include "ImageEncoder.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QSaveFile>

namespace qtshot {

QImage ImageEncoder::prepareForFormat(const QImage &image, ImageFormat format)
{
    if (image.isNull())
        return QImage();
    if (format == ImageFormat::Png)
        return image.convertToFormat(QImage::Format_ARGB32);

    // JPEG has no alpha: composite over pure white, then hand 8-bit RGB to the encoder.
    QImage rgb(image.size(), QImage::Format_RGB32);
    if (rgb.isNull())
        return QImage();
    rgb.fill(Qt::white);
    {
        QPainter painter(&rgb);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.drawImage(0, 0, image);
    }
    return rgb;
}

QByteArray ImageEncoder::encode(const QImage &image, ImageFormat format, QString *error)
{
    if (error)
        error->clear();
    if (image.isNull()) {
        if (error)
            *error = QStringLiteral("没有可输出的图像。请重新截图后再试。");
        return QByteArray();
    }

    const QImage prepared = prepareForFormat(image, format);
    if (prepared.isNull()) {
        if (error)
            *error = QStringLiteral("图像数据无效，无法编码。请重新截图后再试。");
        return QByteArray();
    }

    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly)) {
        if (error)
            *error = friendlyEncodeError(format, QStringLiteral("无法创建内存缓冲区"));
        return QByteArray();
    }

    const QByteArray formatName = format == ImageFormat::Png ? QByteArrayLiteral("png") : QByteArrayLiteral("jpeg");
    QImageWriter writer(&buffer, formatName);
    if (format == ImageFormat::Jpeg)
        writer.setQuality(95);
    else
        writer.setQuality(100); // lossless; affects compression effort only for PNG
    writer.setOptimizedWrite(false);
    writer.setProgressiveScanWrite(false);
    // Deliberately no setText()/metadata: PNG/JPEG contain only pixel data (+ JFIF header for JPEG).

    if (!writer.write(prepared)) {
        if (error)
            *error = friendlyEncodeError(format, writer.errorString());
        return QByteArray();
    }
    buffer.close();
    if (bytes.isEmpty()) {
        if (error)
            *error = friendlyEncodeError(format, QStringLiteral("编码结果为空"));
        return QByteArray();
    }
    return bytes;
}

QString ImageEncoder::baseName(const QDateTime &now)
{
    return QStringLiteral("QtShot_%1").arg(now.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
}

QString ImageEncoder::extensionFor(ImageFormat format)
{
    return format == ImageFormat::Png ? QStringLiteral(".png") : QStringLiteral(".jpg");
}

QString ImageEncoder::defaultFileName(ImageFormat format, const QDateTime &now)
{
    return baseName(now) + extensionFor(format);
}

ImageFormat ImageEncoder::formatForPath(const QString &path, ImageFormat fallback)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("png"))
        return ImageFormat::Png;
    if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
        return ImageFormat::Jpeg;
    return fallback;
}

QString ImageEncoder::ensureExtension(const QString &path, ImageFormat format)
{
    if (path.isEmpty())
        return path;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool isPng = suffix == QLatin1String("png");
    const bool isJpeg = suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg");
    if (format == ImageFormat::Png) {
        if (isPng)
            return path;
        if (isJpeg) {
            QString base = path;
            base.chop(suffix.size() + 1);
            return base + QStringLiteral(".png");
        }
        return path + QStringLiteral(".png");
    }
    if (isJpeg)
        return path;
    if (isPng) {
        QString base = path;
        base.chop(suffix.size() + 1);
        return base + QStringLiteral(".jpg");
    }
    return path + QStringLiteral(".jpg");
}

QString ImageEncoder::uniquePath(const QString &dirPath, const QString &base, ImageFormat format)
{
    const QDir dir(dirPath);
    const QString extension = extensionFor(format);
    QString candidate = dir.filePath(base + extension);
    if (!QFileInfo::exists(candidate))
        return candidate;
    for (int index = 1; index <= 100000; ++index) {
        candidate = dir.filePath(base + QStringLiteral("_%1").arg(index) + extension);
        if (!QFileInfo::exists(candidate))
            return candidate;
    }
    return candidate;
}

bool ImageEncoder::writeAtomically(const QString &path, const QByteArray &bytes, QString *error)
{
    if (error)
        error->clear();
    if (path.isEmpty()) {
        if (error)
            *error = QStringLiteral("保存路径为空。请选择一个有效的保存位置后重试。");
        return false;
    }

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = friendlySaveError(path, file.errorString());
        return false;
    }
    const qint64 written = file.write(bytes);
    if (written != static_cast<qint64>(bytes.size())) {
        const QString raw = file.errorString().isEmpty() ? QStringLiteral("写入不完整") : file.errorString();
        file.cancelWriting();
        file.commit(); // discard the temporary file
        if (error)
            *error = friendlySaveError(path, raw);
        return false;
    }
    if (!file.commit()) {
        if (error)
            *error = friendlySaveError(path, file.errorString());
        return false;
    }
    return true;
}

QString ImageEncoder::friendlySaveError(const QString &path, const QString &rawError)
{
    const QString displayPath = QDir::toNativeSeparators(path);
    const QString lower = rawError.toLower();
    if (lower.contains(QLatin1String("permission")) || lower.contains(QLatin1String("access"))
        || lower.contains(QLatin1String("denied")) || rawError.contains(QStringLiteral("拒绝访问"))
        || rawError.contains(QStringLiteral("权限"))) {
        return QStringLiteral("没有写入权限：%1。请选择其他保存位置，或检查文件夹权限后重试。").arg(displayPath);
    }
    if (lower.contains(QLatin1String("no space")) || lower.contains(QLatin1String("disk full"))
        || rawError.contains(QStringLiteral("空间不足")) || rawError.contains(QStringLiteral("磁盘已满"))) {
        return QStringLiteral("磁盘空间不足，无法保存到 %1。请清理磁盘空间后重试。").arg(displayPath);
    }
    if (lower.contains(QLatin1String("no such file")) || lower.contains(QLatin1String("not found"))
        || lower.contains(QLatin1String("cannot find")) || rawError.contains(QStringLiteral("不存在"))
        || rawError.contains(QStringLiteral("找不到"))) {
        return QStringLiteral("保存目录不存在：%1。请检查目录路径是否存在后重试。").arg(displayPath);
    }
    if (lower.contains(QLatin1String("used by another")) || lower.contains(QLatin1String("being used"))
        || lower.contains(QLatin1String("sharing violation")) || rawError.contains(QStringLiteral("占用"))) {
        return QStringLiteral("文件正被其他程序占用：%1。请关闭占用该文件的程序后重试。").arg(displayPath);
    }
    if (lower.contains(QLatin1String("invalid")) || lower.contains(QLatin1String("illegal"))
        || rawError.contains(QStringLiteral("无效")) || rawError.contains(QStringLiteral("非法"))) {
        return QStringLiteral("保存路径无效：%1。请检查文件名与路径后重试。").arg(displayPath);
    }
    const QString detail = rawError.trimmed().isEmpty() ? QStringLiteral("未知错误") : rawError.trimmed();
    return QStringLiteral("保存失败：无法写入 %1（%2）。请检查路径和权限后重试。").arg(displayPath, detail);
}

QString ImageEncoder::friendlyEncodeError(ImageFormat format, const QString &rawError)
{
    const QString name = format == ImageFormat::Png ? QStringLiteral("PNG") : QStringLiteral("JPEG");
    const QString detail = rawError.trimmed().isEmpty() ? QStringLiteral("未知错误") : rawError.trimmed();
    return QStringLiteral("%1 图片编码失败（%2）。请检查 Qt 图像插件是否完整，或改用另一种格式后重试。")
        .arg(name, detail);
}

} // namespace qtshot
