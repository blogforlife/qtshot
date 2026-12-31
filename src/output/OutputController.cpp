#include "contracts/Canvas.h"

#include <QDir>
#include <QFileInfo>

namespace qtshot {
namespace {

void setMessage(QString *message, const QString &text)
{
    if (message)
        *message = text;
}

} // namespace

OutputController::OutputController(ImageOutputService *service, QObject *parent)
    : QObject(parent)
    , m_service(service)
{
}

OutputController::~OutputController() = default;

bool OutputController::copyImage(const QImage &image, QString *message)
{
    setMessage(message, QString());
    if (!m_service) {
        const QString error = QStringLiteral("输出服务不可用。请重新启动 QtShot 后再试。");
        setMessage(message, error);
        emit failed(error);
        return false;
    }
    QString error;
    if (m_service->copyImage(image, &error)) {
        const QString detail = QStringLiteral("已复制到剪贴板，可直接粘贴。");
        setMessage(message, detail);
        emit succeeded(detail);
        return true;
    }
    if (error.trimmed().isEmpty())
        error = QStringLiteral("复制到剪贴板失败。请确认系统剪贴板可用后重试。");
    setMessage(message, error);
    emit failed(error);
    return false;
}

bool OutputController::saveImageAs(const QImage &image, QWidget *dialogParent, QString *message)
{
    setMessage(message, QString());
    if (!m_service) {
        const QString error = QStringLiteral("输出服务不可用。请重新启动 QtShot 后再试。");
        setMessage(message, error);
        emit failed(error);
        return false;
    }
    QString path;
    QString error;
    if (m_service->saveImageAs(image, dialogParent, &path, &error)) {
        QString detail = QStringLiteral("已保存到：%1").arg(QDir::toNativeSeparators(path));
        if (m_service->property("saveDirectoryFallback").toBool()) {
            const QString reason = m_service->property("saveDirectoryFallbackReason").toString();
            if (reason == QLatin1String("last"))
                detail += QStringLiteral("（上次保存目录不可用，已改用默认图片目录）");
            else
                detail += QStringLiteral("（默认图片目录不可写，已自动改用可写目录）");
        }
        setMessage(message, detail);
        emit succeeded(detail);
        return true;
    }
    if (error.trimmed().isEmpty()) {
        // User cancelled the save dialog: not an error, no signal, empty message.
        setMessage(message, QString());
        return false;
    }
    setMessage(message, error);
    emit failed(error);
    return false;
}

bool OutputController::quickSave(const QImage &image, QString *message)
{
    setMessage(message, QString());
    if (!m_service) {
        const QString error = QStringLiteral("输出服务不可用。请重新启动 QtShot 后再试。");
        setMessage(message, error);
        emit failed(error);
        return false;
    }
    QString path;
    QString error;
    if (m_service->quickSave(image, &path, &error)) {
        const QString detail = QStringLiteral("已快速保存到：%1").arg(QDir::toNativeSeparators(path));
        setMessage(message, detail);
        emit succeeded(detail);
        return true;
    }
    if (error.trimmed().isEmpty())
        error = QStringLiteral("快速保存失败。请检查保存目录设置后重试。");
    setMessage(message, error);
    emit failed(error);
    return false;
}

} // namespace qtshot
