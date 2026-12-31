#pragma once

#include <QImage>
#include <QRect>
#include <QString>

namespace qtshot {

// Replaceable screen-capture backend. All calls happen on the GUI/main thread.
class ICaptureBackend {
public:
    virtual ~ICaptureBackend() = default;

    // Captures an opaque 32-bit QImage (QImage::Format_RGB32) of `physicalRect`,
    // expressed in native virtual-screen physical pixels. Must not include the
    // mouse cursor and must not scale the result. On failure returns false,
    // clears *image and writes a readable Chinese reason to `error`.
    virtual bool capture(const QRect &physicalRect, QImage *image, QString *error) = 0;
};

// Default BitBlt backend (GDI, SRCCOPY | CAPTUREBLT).
//
// Notes:
// - BitBlt never draws the mouse cursor, so the frozen frame is cursor-free.
// - Protected/DRM content (and the secure desktop) may come back black or the
//   call may fail with an access error. We never try to bypass that protection.
//   A successful capture of a legitimately black screen is indistinguishable
//   from protected content, so no "black frame = failure" heuristic is applied.
class WinCaptureBackend final : public ICaptureBackend {
public:
    WinCaptureBackend() = default;
    ~WinCaptureBackend() override = default;
    bool capture(const QRect &physicalRect, QImage *image, QString *error) override;
};

// Classifies a Win32 error from the capture path into a readable Chinese
// message. Exposed for unit tests. `win32Error` == 0 means BitBlt failed
// without setting a last error.
QString captureErrorMessageForWin32Error(quint32 win32Error);

} // namespace qtshot
