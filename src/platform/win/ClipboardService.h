#pragma once

#include "contracts/Platform.h"

#include <memory>

namespace qtshot {

// Backend seam for ClipboardService. The default backend talks to QClipboard on
// the GUI thread and only ever touches image data (never text). Unit tests
// inject fakes to exercise error paths without touching the real clipboard.
class ClipboardBackend {
public:
    virtual ~ClipboardBackend() = default;

    // True only when image data is available. Implementations must not read or
    // expose clipboard text.
    virtual bool hasImage() const = 0;

    // Reads image data. On failure returns false, clears *out and writes a
    // readable Chinese reason to `error`.
    virtual bool readImage(QImage *out, QString *error) = 0;

    // Places the image on the clipboard (no verification here; the service
    // verifies by reading it back).
    virtual bool writeImage(const QImage &image, QString *error) = 0;
};

// IClipboardService implementation for the Windows clipboard.
//
// - GUI thread only; a call from another thread fails with a Chinese error.
// - readImage() only accepts clipboards that expose image data. Text-only
//   clipboards report "no image" and their text is never inspected.
// - writeImage() writes the image unchanged (including any
//   devicePixelRatio already set on it), then reads it back and verifies size
//   and decoded pixels. It does not mutate the caller's image.
// - Every failure has a readable Chinese reason; `error` is cleared on success.
class ClipboardService final : public IClipboardService {
public:
    ClipboardService();
    // Test seam; takes ownership of `backend`.
    explicit ClipboardService(std::unique_ptr<ClipboardBackend> backend);
    ~ClipboardService() override;

    bool hasImage() const override;
    bool readImage(QImage *out, QString *error) override;
    bool writeImage(const QImage &image, QString *error) override;

    // Pure helper: same size and identical decoded ARGB32 pixels (alpha
    // included). Format, devicePixelRatio and metadata are not compared.
    static bool pixelsEqual(const QImage &a, const QImage &b);

private:
    std::unique_ptr<ClipboardBackend> m_backend;
};

} // namespace qtshot
