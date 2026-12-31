#pragma once

#include "Platform.h"
#include "Types.h"

#include <QImage>
#include <QObject>
#include <QString>

class QWidget;

namespace qtshot {

// Canvas owns the annotation document, undo stack and both widgets it creates.
// canvasWidget() is transparent and is reparented over the selection rectangle by Overlay.
// toolbarWidget() is positioned by Overlay. Neither widget is ever captured into output.
class AnnotationController : public QObject {
    Q_OBJECT
public:
    explicit AnnotationController(QObject *parent = nullptr);
    ~AnnotationController() override;

    void setStyleDefaults(const StyleDefaults &defaults);
    void setSnapshot(const SelectionSnapshot &snapshot);
    const SelectionSnapshot &snapshot() const;

    QWidget *canvasWidget() const;
    QWidget *toolbarWidget() const;

    bool hasObjects() const;
    int objectCount() const;
    bool isEditingText() const;
    bool canUndo() const;
    bool canRedo() const;

    // Re-renders all objects from the original basePixels at physical pixel size.
    // Returns an empty image when no snapshot is set.
    QImage renderComposite() const;

public slots:
    // Returns true when Escape was consumed: cancel text edit, leave active drawing tool,
    // or clear current selection. False means the session itself should be cancelled.
    bool handleEscape();
    void undo();
    void redo();
    void setTool(qtshot::AnnotationTool tool);

signals:
    void objectCountChanged(int count);
    void textEditingChanged(bool editing);
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);
    void actionRequested(qtshot::OutputAction action);
    void notice(const QString &message);
};

// Synchronous image output service shared by screenshot output and pin output.
// Only PNG and JPEG are supported. saveImageAs uses a native QFileDialog with parent.
class ImageOutputService : public QObject {
    Q_OBJECT
public:
    explicit ImageOutputService(IClipboardService *clipboard,
                                const QString &quickSaveDir,
                                QObject *parent = nullptr);
    ~ImageOutputService() override;

    bool copyImage(const QImage &image, QString *error = nullptr);
    bool saveImageAs(const QImage &image, QWidget *parent, QString *savedPath = nullptr,
                     QString *error = nullptr);
    bool quickSave(const QImage &image, QString *savedPath = nullptr, QString *error = nullptr);
    bool saveImageTo(const QImage &image, const QString &path, QString *error = nullptr);

    void setQuickSaveDir(const QString &dir);
    void setLastSaveDir(const QString &dir);
    void setQuickSaveFormat(ImageFormat format);
    QString quickSaveDir() const;
    QString lastSaveDir() const;
    ImageFormat quickSaveFormat() const;

signals:
    void saved(const QString &path);
    void failed(const QString &error);

private:
    class Private;
    Private *d = nullptr;
};

// Thin screenshot-side facade. It guarantees that callers obtain a single success/failure
// result and a user-readable message; the actual encoding/writing is done by ImageOutputService.
class OutputController : public QObject {
    Q_OBJECT
public:
    explicit OutputController(ImageOutputService *service, QObject *parent = nullptr);
    ~OutputController() override;

    bool copyImage(const QImage &image, QString *message = nullptr);
    bool saveImageAs(const QImage &image, QWidget *dialogParent, QString *message = nullptr);
    bool quickSave(const QImage &image, QString *message = nullptr);

signals:
    void succeeded(const QString &detail);
    void failed(const QString &error);

private:
    ImageOutputService *m_service = nullptr;
};

} // namespace qtshot
