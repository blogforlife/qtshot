#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

#include "PinRecord.h"
#include "contracts/Types.h"

namespace qtshot {
class ImageOutputService;
}

// Frameless top-level window showing one stored image. It never modifies the
// stored pixels: zoom / rotation / flip / opacity / locked badge live only in
// the paint layer. Qt::Window (not Qt::Tool) keeps a taskbar entry, so a pin
// with "保持置顶" turned off can still be found again.
class PinWindow : public QWidget {
    Q_OBJECT
public:
    // Called synchronously before a display-state change is applied. The
    // PinManager commits the desired record to SQLite. Returning false makes
    // the window keep its previous state and show the error.
    using PersistCallback = std::function<bool(const PinRecord &desired, QString *error)>;

    explicit PinWindow(const PinRecord &record, const QImage &pixels, QWidget *parent = nullptr);
    ~PinWindow() override;

    QString pinId() const;
    PinRecord record() const;
    const qtshot::StoredImage &storedImage() const; // original pixels + logical size
    const QImage &originalPixels() const;

    qreal zoom() const;
    int rotation() const;
    bool flipH() const;
    bool flipV() const;
    qreal opacity() const;
    bool topmost() const;
    bool locked() const;
    bool hasActiveModalDialog() const;

    // Current window size for the display transform (rotation 90/270 swaps w/h).
    QSize displaySize() const;
    static QSize displaySizeFor(const QSizeF &logicalSize, qreal zoom, int rotation);

    void setOutputService(qtshot::ImageOutputService *output);
    void setPersistCallback(PersistCallback callback);

    // Work areas used for the 48x48 visibility guard. When empty (the normal
    // case) QGuiApplication screens' availableGeometry() are used.
    void setWorkAreaOverride(const QVector<QRect> &workAreas);
    // Clamps the window into the nearest work area and persists the clamped
    // logical position. Returns true when the position changed.
    bool ensureVisibleOnScreens();

    void showAndActivate();
    // Called by PinManager after it has committed the record removal: accepts
    // the next close() even if the pin is locked, then hides the window.
    void closeForManager();

    // Position that keeps at least min(48, width) x min(48, height) visible in
    // one of the work areas; the nearest such position to topLeft.
    static QPoint clampTopLeftToWorkAreas(const QPoint &topLeft, const QSize &size,
                                          const QVector<QRect> &workAreas);

signals:
    void closeRequested(const QString &id);
    void destroyRequested(const QString &id);
    void noticeRequested(const QString &message);
    void errorOccurred(const QString &message);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct Private;
    Private *d = nullptr;

    Q_DISABLE_COPY(PinWindow)
};
