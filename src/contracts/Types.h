#pragma once

#include <QColor>
#include <QImage>
#include <QKeySequence>
#include <QMetaType>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

namespace qtshot {

inline constexpr int kMaxActivePins = 50;
inline constexpr int kMinHistoryLimit = 10;
inline constexpr int kMaxHistoryLimit = 500;
inline constexpr int kUndoLimit = 50;

enum class HotkeyAction {
    Screenshot = 0,
    PinClipboard = 1,
    RestoreLastPin = 2,
};

enum class TriggerOrigin {
    Hotkey,
    Tray,
    Other,
};

enum class PinSource {
    Screenshot,
    Clipboard,
};

enum class ImageFormat {
    Png,
    Jpeg,
};

enum class AnnotationTool {
    Pointer,
    Rect,
    Ellipse,
    Arrow,
    Text,
    Number,
    Mosaic,
    Blur,
    Solid,
};

enum class OutputAction {
    Copy,
    Save,
    QuickSave,
    Pin,
    Cancel,
    Undo,
    Redo,
};

// Geometry is in Qt logical coordinates unless a field name ends in "Pixels".
struct MonitorInfo {
    QString id;                    // Stable for the lifetime of one capture request.
    QString displayName;
    QRectF logicalGeometry;        // Global Qt virtual-desktop logical geometry.
    QRect physicalRect;            // Native monitor rectangle in physical pixels.
    qreal scaleX = 1.0;
    qreal scaleY = 1.0;
    bool primary = false;
};

struct FrozenFrame {
    QImage pixels;                 // Full physical-pixel frame of the target monitor.
    QRectF logicalGeometry;        // Target-monitor geometry in Qt logical coordinates.
    qreal scaleX = 1.0;
    qreal scaleY = 1.0;
    QString monitorId;
};

// Coordinates of logicalRect are overlay-local logical coordinates.
// basePixels is the exact physical-pixel crop; annotation geometry starts at its top-left.
struct SelectionSnapshot {
    QRectF logicalRect;
    QImage basePixels;
    QSizeF logicalSize;
    qreal scaleX = 1.0;
    qreal scaleY = 1.0;
};

struct StoredImage {
    QImage pixels;                 // Native stored pixels. Display transforms never write here.
    QSizeF logicalSize;            // Logical size at 100% display scale.
};

struct PinCreateRequest {
    StoredImage image;
    QPointF topLeftLogical;        // Global logical screen coordinates.
    PinSource source = PinSource::Screenshot;
};

struct WindowCandidate {
    quintptr hwnd = 0;
    QString title;
    QRectF logicalGeometry;        // Global logical screen coordinates.
};

struct StyleDefaults {
    QColor color = QColor(255, 59, 48);
    QColor solidColor = QColor(0, 0, 0);
    int lineWidth = 4;             // 2, 4 or 6 logical pixels.
    int fontSize = 22;             // 16, 22 or 28 logical pixels.
    int numberDiameter = 28;       // 24, 28 or 32 logical pixels.
    int mosaicBlock = 16;          // Fixed logical pixels.
    int blurRadius = 16;           // Fixed logical pixels.
};

struct AppSettings {
    QKeySequence hotkeyScreenshot = QKeySequence(QStringLiteral("Ctrl+1"));
    QKeySequence hotkeyPinClipboard = QKeySequence(QStringLiteral("Ctrl+2"));
    QKeySequence hotkeyRestorePin = QKeySequence(QStringLiteral("Ctrl+3"));
    bool autoStart = false;
    bool onboarded = false;
    bool magnifier = true;
    bool restoreOnStartup = true;
    bool rememberSaveDir = true;
    int historyLimit = 100;        // Clamped by SettingsStore to 10..500.
    QString quickSaveDir;          // Empty asks the settings store to resolve its default.
    QString lastSaveDir;
    ImageFormat quickSaveFormat = ImageFormat::Png;
    StyleDefaults style;
};

} // namespace qtshot

Q_DECLARE_METATYPE(qtshot::HotkeyAction)
Q_DECLARE_METATYPE(qtshot::FrozenFrame)
Q_DECLARE_METATYPE(qtshot::SelectionSnapshot)
Q_DECLARE_METATYPE(qtshot::AppSettings)
