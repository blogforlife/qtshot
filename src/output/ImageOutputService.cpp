#include "contracts/Canvas.h"

#include "OutputPaths.h"
#include "compositing/ImageEncoder.h"
#include "contracts/AppPaths.h"

#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>

namespace qtshot {

class ImageOutputService::Private {
public:
    IClipboardService *clipboard = nullptr;
    QString quickSaveDir;
    QString lastSaveDir;
    ImageFormat quickSaveFormat = ImageFormat::Png;
};

namespace {

QString effectiveQuickSaveDir(const QString &configured)
{
    const QString trimmed = configured.trimmed();
    return trimmed.isEmpty() ? AppPaths::defaultQuickSaveDir() : configured;
}

void assignError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

void clearOutputs(QString *savedPath, QString *error)
{
    if (savedPath)
        savedPath->clear();
    if (error)
        error->clear();
}

} // namespace

ImageOutputService::ImageOutputService(IClipboardService *clipboard, const QString &quickSaveDir, QObject *parent)
    : QObject(parent)
    , d(new Private)
{
    d->clipboard = clipboard;
    d->quickSaveDir = effectiveQuickSaveDir(quickSaveDir);
}

ImageOutputService::~ImageOutputService()
{
    delete d;
    d = nullptr;
}

bool ImageOutputService::copyImage(const QImage &image, QString *error)
{
    if (error)
        error->clear();
    if (image.isNull()) {
        const QString message = QStringLiteral("没有可复制的图像。请先完成截图或标注后再试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }
    if (!d->clipboard) {
        const QString message = QStringLiteral("剪贴板服务不可用。请重新启动 QtShot 后再试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }
    QString rawError;
    if (!d->clipboard->writeImage(image, &rawError)) {
        const QString detail = rawError.trimmed().isEmpty() ? QStringLiteral("系统剪贴板不可用") : rawError.trimmed();
        const QString message =
            QStringLiteral("复制到剪贴板失败：%1。请确认剪贴板未被其他程序占用后重试。").arg(detail);
        assignError(error, message);
        emit failed(message);
        return false;
    }
    return true;
}

bool ImageOutputService::saveImageAs(const QImage &image, QWidget *parent, QString *savedPath, QString *error)
{
    clearOutputs(savedPath, error);
    // Reset the internal fallback note on every call; only a successful manual
    // save may report it (OutputController reads it to extend the toast text).
    setProperty("saveDirectoryFallback", false);
    setProperty("saveDirectoryFallbackReason", QString());
    if (image.isNull()) {
        const QString message = QStringLiteral("没有可保存的图像。请先完成截图或标注后再试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }

    const output_internal::ManualSaveDirectory choice = output_internal::chooseManualSaveDirectory(
        d->lastSaveDir, effectiveQuickSaveDir(d->quickSaveDir), AppPaths::defaultManualSaveDir(),
        AppPaths::dataDir(), QDir::tempPath());
    const QString directory = choice.directory;
    // Internal note consumed by OutputController so the success toast can tell
    // the user why the dialog did not start in the default Pictures folder.
    setProperty("saveDirectoryFallback", choice.fallback);
    setProperty("saveDirectoryFallbackReason", choice.fallbackReason);

    const QString suggested = QDir(directory).filePath(ImageEncoder::defaultFileName(ImageFormat::Png));
    QString selectedFilter = QStringLiteral("PNG 图片 (*.png)");
    const QString filters = QStringLiteral("PNG 图片 (*.png);;JPEG 图片 (*.jpg *.jpeg)");
    const QString chosen = QFileDialog::getSaveFileName(parent, tr("保存截图"), suggested, filters, &selectedFilter);
    if (chosen.trimmed().isEmpty()) {
        // Cancelled: not an error, no failed signal, empty message.
        return false;
    }

    const QString suffix = QFileInfo(chosen).suffix().toLower();
    ImageFormat format = ImageFormat::Png;
    if (suffix == QLatin1String("png")) {
        format = ImageFormat::Png;
    } else if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")) {
        format = ImageFormat::Jpeg;
    } else {
        format = selectedFilter.contains(QLatin1String("JPEG"), Qt::CaseInsensitive) ? ImageFormat::Jpeg : ImageFormat::Png;
    }
    const QString path = ImageEncoder::ensureExtension(chosen, format);

    QString writeError;
    if (!saveImageTo(image, path, &writeError)) {
        assignError(error, writeError);
        return false;
    }
    if (savedPath)
        *savedPath = QFileInfo(path).absoluteFilePath();
    return true;
}

bool ImageOutputService::quickSave(const QImage &image, QString *savedPath, QString *error)
{
    clearOutputs(savedPath, error);
    if (image.isNull()) {
        const QString message = QStringLiteral("没有可快速保存的图像。请先完成截图或标注后再试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }

    const QString directory = effectiveQuickSaveDir(d->quickSaveDir);
    QDir dir(directory);
    if (!dir.exists()) {
        if (!QDir().mkpath(directory)) {
            const QString message =
                QStringLiteral("快速保存目录不存在且无法创建：%1。请检查路径是否正确，或更换快速保存目录后重试。")
                    .arg(QDir::toNativeSeparators(directory));
            assignError(error, message);
            emit failed(message);
            return false;
        }
    }
    if (!output_internal::directoryAcceptsWrites(directory, false)) {
        const QString message =
            QStringLiteral("快速保存目录不可写：%1。可能被系统或安全软件限制了写入权限，请在设置中更换为其他可写目录后重试。")
                .arg(QDir::toNativeSeparators(directory));
        assignError(error, message);
        emit failed(message);
        return false;
    }

    const QDateTime now = QDateTime::currentDateTime();
    const QString base = ImageEncoder::baseName(now);
    const QString path = ImageEncoder::uniquePath(directory, base, d->quickSaveFormat);

    // quickSave must not change the manual-save "last directory".
    QString encodeError;
    const QByteArray bytes = ImageEncoder::encode(image, d->quickSaveFormat, &encodeError);
    if (bytes.isEmpty()) {
        const QString message = encodeError.trimmed().isEmpty()
                                    ? QStringLiteral("图片编码失败。请检查 Qt 图像插件是否完整后重试。")
                                    : encodeError;
        assignError(error, message);
        emit failed(message);
        return false;
    }
    QString writeError;
    if (!ImageEncoder::writeAtomically(path, bytes, &writeError)) {
        assignError(error, writeError);
        emit failed(writeError);
        return false;
    }
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (savedPath)
        *savedPath = absolute;
    emit saved(absolute);
    return true;
}

bool ImageOutputService::saveImageTo(const QImage &image, const QString &path, QString *error)
{
    if (error)
        error->clear();
    if (image.isNull()) {
        const QString message = QStringLiteral("没有可保存的图像。请先完成截图或标注后再试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }
    if (path.trimmed().isEmpty()) {
        const QString message = QStringLiteral("保存路径为空。请选择一个有效的保存位置后重试。");
        assignError(error, message);
        emit failed(message);
        return false;
    }

    const ImageFormat format = ImageEncoder::formatForPath(path, d->quickSaveFormat);
    QString encodeError;
    const QByteArray bytes = ImageEncoder::encode(image, format, &encodeError);
    if (bytes.isEmpty()) {
        const QString message = encodeError.trimmed().isEmpty()
                                    ? QStringLiteral("图片编码失败。请检查 Qt 图像插件是否完整后重试。")
                                    : encodeError;
        assignError(error, message);
        emit failed(message);
        return false;
    }
    QString writeError;
    if (!ImageEncoder::writeAtomically(path, bytes, &writeError)) {
        assignError(error, writeError);
        emit failed(writeError);
        return false;
    }
    const QFileInfo info(path);
    d->lastSaveDir = info.absolutePath();
    emit saved(info.absoluteFilePath());
    return true;
}

void ImageOutputService::setQuickSaveDir(const QString &dir)
{
    d->quickSaveDir = effectiveQuickSaveDir(dir);
}

void ImageOutputService::setLastSaveDir(const QString &dir)
{
    d->lastSaveDir = dir.trimmed();
}

void ImageOutputService::setQuickSaveFormat(ImageFormat format)
{
    d->quickSaveFormat = format == ImageFormat::Jpeg ? ImageFormat::Jpeg : ImageFormat::Png;
}

QString ImageOutputService::quickSaveDir() const
{
    return d->quickSaveDir;
}

QString ImageOutputService::lastSaveDir() const
{
    return d->lastSaveDir;
}

ImageFormat ImageOutputService::quickSaveFormat() const
{
    return d->quickSaveFormat;
}

} // namespace qtshot
