#include "platform/win/ClipboardService.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QString>
#include <QThread>

#include <cstring>
#include <utility>

namespace qtshot {
namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

bool checkApplicationAndThread(QString *error)
{
    if (!QCoreApplication::instance()) {
        setError(error, QStringLiteral("剪贴板不可用：应用程序尚未初始化。"));
        return false;
    }
    if (QThread::currentThread() != QCoreApplication::instance()->thread()) {
        setError(error, QStringLiteral("剪贴板只能在图形界面线程访问。"));
        return false;
    }
    return true;
}

// Default backend: Qt's QClipboard. Strictly image-only: it never calls
// text(), setText() or inspects QMimeData::text.
class QtClipboardBackend final : public ClipboardBackend {
public:
    bool hasImage() const override
    {
        if (!QCoreApplication::instance()
            || QThread::currentThread() != QCoreApplication::instance()->thread()) {
            return false;
        }
        QClipboard *clipboard = guiClipboard();
        if (!clipboard)
            return false;
        const QMimeData *mime = clipboard->mimeData(QClipboard::Clipboard);
        return mime && mime->hasImage();
    }

    bool readImage(QImage *out, QString *error) override
    {
        if (error)
            error->clear();
        if (!out) {
            setError(error, QStringLiteral("内部错误：未提供图像缓冲区。"));
            return false;
        }
        *out = QImage();
        if (!checkApplicationAndThread(error))
            return false;
        QClipboard *clipboard = guiClipboard();
        if (!clipboard) {
            setError(error, QStringLiteral("剪贴板不可用：图形界面尚未初始化。"));
            return false;
        }
        const QMimeData *mime = clipboard->mimeData(QClipboard::Clipboard);
        if (!mime) {
            setError(error, QStringLiteral("无法访问系统剪贴板（可能被其他程序占用），请重试。"));
            return false;
        }
        if (!mime->hasImage()) {
            setError(error, QStringLiteral("剪贴板中没有图片。"));
            return false;
        }
        const QImage image = clipboard->image(QClipboard::Clipboard);
        if (image.isNull()) {
            setError(error, QStringLiteral("剪贴板中的图片无法读取（数据为空或已损坏）。"));
            return false;
        }
        *out = image;
        return true;
    }

    bool writeImage(const QImage &image, QString *error) override
    {
        if (error)
            error->clear();
        if (!checkApplicationAndThread(error))
            return false;
        QClipboard *clipboard = guiClipboard();
        if (!clipboard) {
            setError(error, QStringLiteral("剪贴板不可用：图形界面尚未初始化。"));
            return false;
        }
        // QClipboard::setImage reports no error on Windows; the service always
        // verifies the result by reading the image back. The image (including
        // its devicePixelRatio) is handed over unchanged.
        clipboard->setImage(image, QClipboard::Clipboard);
        return true;
    }

private:
    static QClipboard *guiClipboard()
    {
        if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
            return nullptr;
        return QGuiApplication::clipboard();
    }
};

} // namespace

ClipboardService::ClipboardService()
    : ClipboardService(std::make_unique<QtClipboardBackend>())
{
}

ClipboardService::ClipboardService(std::unique_ptr<ClipboardBackend> backend)
    : m_backend(std::move(backend))
{
}

ClipboardService::~ClipboardService() = default;

bool ClipboardService::hasImage() const
{
    QString ignored;
    if (!checkApplicationAndThread(&ignored))
        return false;
    if (!m_backend)
        return false;
    return m_backend->hasImage();
}

bool ClipboardService::readImage(QImage *out, QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();
    if (!out) {
        *err = QStringLiteral("内部错误：未提供图像缓冲区。");
        return false;
    }
    *out = QImage();
    if (!checkApplicationAndThread(err))
        return false;
    if (!m_backend) {
        *err = QStringLiteral("读取剪贴板失败：剪贴板服务未配置后端。");
        return false;
    }

    QImage image;
    QString backendError;
    if (!m_backend->readImage(&image, &backendError)) {
        *err = backendError.trimmed().isEmpty() ? QStringLiteral("读取剪贴板图片失败。")
                                                : backendError.trimmed();
        return false;
    }
    if (image.isNull()) {
        *err = QStringLiteral("剪贴板中的图片为空或已损坏。");
        return false;
    }
    *out = image;
    err->clear();
    return true;
}

bool ClipboardService::writeImage(const QImage &image, QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();
    if (!checkApplicationAndThread(err))
        return false;
    if (!m_backend) {
        *err = QStringLiteral("写入剪贴板失败：剪贴板服务未配置后端。");
        return false;
    }
    if (image.isNull()) {
        *err = QStringLiteral("无法写入剪贴板：图像为空。");
        return false;
    }

    QString writeError;
    if (!m_backend->writeImage(image, &writeError)) {
        const QString detail = writeError.trimmed().isEmpty()
                                   ? QStringLiteral("剪贴板可能被其他程序占用，请重试。")
                                   : writeError.trimmed();
        *err = QStringLiteral("写入剪贴板失败：%1").arg(detail);
        return false;
    }

    // Read back and verify decoded pixels (size + ARGB32 content, alpha
    // included). Format, metadata and devicePixelRatio are intentionally not
    // compared; the clipboard may normalize representation.
    QImage readBack;
    QString readError;
    if (!m_backend->readImage(&readBack, &readError)) {
        const QString detail = readError.trimmed().isEmpty()
                                   ? QStringLiteral("无法读取刚写入的图片。")
                                   : readError.trimmed();
        *err = QStringLiteral("写入剪贴板后回读校验失败：%1").arg(detail);
        return false;
    }
    if (!pixelsEqual(image, readBack)) {
        *err = QStringLiteral("写入剪贴板后校验失败：回读的图片与写入内容不一致（剪贴板可能被其他程序同时修改，或图像转换失败）。");
        return false;
    }
    err->clear();
    return true;
}

bool ClipboardService::pixelsEqual(const QImage &a, const QImage &b)
{
    if (a.isNull() || b.isNull())
        return false;
    if (a.size() != b.size())
        return false;
    const QImage left = a.format() == QImage::Format_ARGB32 ? a
                                                            : a.convertToFormat(QImage::Format_ARGB32);
    const QImage right = b.format() == QImage::Format_ARGB32 ? b
                                                             : b.convertToFormat(QImage::Format_ARGB32);
    if (left.isNull() || right.isNull())
        return false;
    if (left.width() <= 0 || left.height() <= 0)
        return false;

    const qsizetype rowBytes = qsizetype(left.width()) * 4;
    for (int y = 0; y < left.height(); ++y) {
        if (std::memcmp(left.constScanLine(y), right.constScanLine(y),
                        static_cast<size_t>(rowBytes)) != 0) {
            return false;
        }
    }
    return true;
}

} // namespace qtshot
