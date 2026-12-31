#include "platform/win/WinCaptureBackend.h"

#include <QImage>
#include <QString>

#include <windows.h>

namespace qtshot {
namespace {

QString systemMessage(DWORD code)
{
    wchar_t *buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    QString text;
    if (length > 0 && buffer)
        text = QString::fromWCharArray(buffer, static_cast<int>(length));
    if (buffer)
        LocalFree(buffer);
    return text.simplified();
}

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

QString withSystemText(const QString &prefix, DWORD code)
{
    const QString system = systemMessage(code);
    if (!system.isEmpty())
        return QStringLiteral("%1（Win32 错误 %2：%3）。").arg(prefix).arg(code).arg(system);
    return QStringLiteral("%1（Win32 错误 %2）。").arg(prefix).arg(code);
}

} // namespace

QString captureErrorMessageForWin32Error(quint32 win32Error)
{
    switch (win32Error) {
    case ERROR_SUCCESS:
        return QStringLiteral("屏幕截取失败：系统未返回错误码，目标显示器可能已断开或处于受保护状态。");
    case ERROR_ACCESS_DENIED:
        return QStringLiteral("屏幕截取失败：系统拒绝访问当前桌面（可能处于锁屏、UAC 安全桌面，或安全软件拦截）。");
    case ERROR_INVALID_HANDLE:
        return QStringLiteral("屏幕截取失败：桌面显示设备或捕获上下文已失效，请重试。");
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        return QStringLiteral("屏幕截取失败：内存不足，无法创建截图缓冲区。");
    case ERROR_INVALID_PARAMETER:
        return QStringLiteral("屏幕截取失败：截图区域无效或超出当前桌面范围。");
    case ERROR_GEN_FAILURE:
        return QStringLiteral("屏幕截取失败：目标显示器可能已断开或处于受保护状态。");
    case ERROR_BUSY:
        return QStringLiteral("屏幕截取失败：显示设备正忙，请稍后重试。");
    default:
        return withSystemText(QStringLiteral("屏幕截取失败"), win32Error);
    }
}

bool WinCaptureBackend::capture(const QRect &physicalRect, QImage *image, QString *error)
{
    if (error)
        error->clear();
    if (!image) {
        setError(error, QStringLiteral("内部错误：未提供截图输出缓冲区。"));
        return false;
    }
    *image = QImage();

    if (physicalRect.isEmpty() || physicalRect.width() <= 0 || physicalRect.height() <= 0) {
        setError(error, QStringLiteral("屏幕截取失败：截图区域无效（宽度或高度为 0）。"));
        return false;
    }

    const int width = physicalRect.width();
    const int height = physicalRect.height();

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) {
        const DWORD code = GetLastError();
        setError(error, QLatin1String("屏幕截取失败：无法访问桌面显示设备。")
                            + QStringLiteral(" ") + withSystemText(QStringLiteral("错误"), code));
        return false;
    }
    HDC memoryDc = CreateCompatibleDC(screenDc);
    if (!memoryDc) {
        const DWORD code = GetLastError();
        ReleaseDC(nullptr, screenDc);
        setError(error, withSystemText(QStringLiteral("屏幕截取失败：无法创建内存设备上下文"), code));
        return false;
    }

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = width;
    bitmapInfo.bmiHeader.biHeight = -height; // top-down DIB
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(memoryDc, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        const DWORD code = GetLastError();
        DeleteDC(memoryDc);
        ReleaseDC(nullptr, screenDc);
        setError(error, withSystemText(QStringLiteral("屏幕截取失败：无法分配截图缓冲区（可能内存不足）"), code));
        return false;
    }

    HGDIOBJ oldObject = SelectObject(memoryDc, dib);
    SetLastError(ERROR_SUCCESS);
    // SRCCOPY|CAPTUREBLT: copies the visible desktop content without the mouse
    // cursor (BitBlt never includes it). DRM/secure surfaces may come back
    // black; that cannot be detected reliably and is not treated as an error.
    const BOOL copied = BitBlt(memoryDc, 0, 0, width, height, screenDc,
                               physicalRect.x(), physicalRect.y(), SRCCOPY | CAPTUREBLT);
    const DWORD bltError = copied ? ERROR_SUCCESS : GetLastError();
    GdiFlush();

    if (!copied) {
        if (oldObject)
            SelectObject(memoryDc, oldObject);
        DeleteObject(dib);
        DeleteDC(memoryDc);
        ReleaseDC(nullptr, screenDc);
        setError(error, captureErrorMessageForWin32Error(bltError));
        return false;
    }

    // The DIB stores B,G,R,unused bytes; QImage::Format_RGB32 has the same
    // byte order on little-endian Windows. Force the alpha byte to 0xff so the
    // frame is unambiguously opaque and never carries whatever the DIB had.
    QImage captured(width, height, QImage::Format_RGB32);
    if (captured.isNull()) {
        if (oldObject)
            SelectObject(memoryDc, oldObject);
        DeleteObject(dib);
        DeleteDC(memoryDc);
        ReleaseDC(nullptr, screenDc);
        setError(error, QStringLiteral("屏幕截取失败：内存不足，无法创建图像。"));
        return false;
    }
    const auto *sourceBits = static_cast<const uchar *>(bits);
    for (int y = 0; y < height; ++y) {
        const uchar *source = sourceBits + qsizetype(y) * width * 4;
        auto *destination = reinterpret_cast<QRgb *>(captured.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const uchar *pixel = source + qsizetype(x) * 4;
            destination[x] = qRgb(pixel[2], pixel[1], pixel[0]);
        }
    }
    captured.setDevicePixelRatio(1.0);

    if (oldObject)
        SelectObject(memoryDc, oldObject);
    DeleteObject(dib);
    DeleteDC(memoryDc);
    ReleaseDC(nullptr, screenDc);

    *image = captured;
    return true;
}

} // namespace qtshot
