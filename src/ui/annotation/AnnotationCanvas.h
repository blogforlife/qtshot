#pragma once

// Transparent interactive canvas: a QGraphicsView + QGraphicsScene that renders the
// document model (never the base image) and turns mouse / keyboard / IME input into
// undoable edits on AnnotationState.

#include "annotation/AnnotationInternal.h"

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QHash>
#include <QPointer>

namespace qtshot {

class CanvasObjectItem : public QGraphicsItem {
public:
    CanvasObjectItem(AnnotationCanvas *canvas, const AnnotationObject &object);
    void setObject(const AnnotationObject &object);
    const AnnotationObject &object() const { return m_object; }
    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

private:
    AnnotationCanvas *m_canvas = nullptr;
    AnnotationObject m_object;
};

class OcclusionProxyItem : public QGraphicsItem {
public:
    OcclusionProxyItem(AnnotationCanvas *canvas, const AnnotationObject &object);
    void setObject(const AnnotationObject &object);
    const AnnotationObject &object() const { return m_object; }
    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

private:
    AnnotationCanvas *m_canvas = nullptr;
    AnnotationObject m_object;
    QImage m_patch;
    QRect m_patchRect;
    QSize m_patchBaseSize;
    quint64 m_patchBaseKey = 0;
};

class InlineTextItem : public QGraphicsTextItem {
public:
    explicit InlineTextItem(AnnotationCanvas *canvas);
    void keyPressEvent(QKeyEvent *event) override;

private:
    AnnotationCanvas *m_canvas = nullptr;
};

class AnnotationCanvas : public QGraphicsView {
public:
    explicit AnnotationCanvas(AnnotationState *state, QWidget *parent = nullptr);
    ~AnnotationCanvas() override;

    void syncDocument();          // rebuild graphics items from the document
    void onStateChanged();        // tool/selection/editing changed: cursor, overlay visuals
    void invalidateVisuals();
    bool isDragging() const { return m_drag != DragNone; }

    // text editing (called from the controller / toolbar)
    bool beginNewText(const QPointF &scenePos);
    bool beginReeditText(int id);
    bool commitInlineText();
    bool cancelInlineText();
    bool isInlineEditing() const { return m_textItem != nullptr; }
    int editingTextId() const { return m_editingId; }

    bool isSelected(int id) const;
    int hoveredId() const { return m_hoverId; }
    AnnotationState *state() const { return m_state; }

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    enum DragKind { DragNone, DragMove, DragHandle, DragCreate };

    QPointF clampToCanvas(const QPointF &p) const;
    QRectF canvasRect() const;
    int hitTestObject(const QPointF &scenePos) const;
    Handle hitTestHandle(const QPointF &scenePos) const;
    void updateCursorFor(const QPointF &scenePos);
    void updateViewTransform();
    void clearDraft();
    void startCreate(const QPointF &scenePos, bool shift);
    void updateCreate(const QPointF &scenePos, bool shift);
    void finishCreate();
    void handlePointerPress(const QPointF &scenePos, bool shift);
    void updateDrag(const QPointF &scenePos, bool shift);
    void finishDrag();
    void setEditingUi(bool editing);

    AnnotationState *m_state = nullptr;
    QGraphicsScene *m_scene = nullptr;
    QHash<int, CanvasObjectItem *> m_items;
    QHash<int, OcclusionProxyItem *> m_proxies;

    QGraphicsTextItem *m_textItem = nullptr;
    int m_editingId = 0;
    bool m_committing = false;
    QPointF m_editPos;
    qreal m_editWrapWidth = 0.0;
    QColor m_editColor;
    int m_editFontSize = 22;
    QString m_editOriginalText;

    DragKind m_drag = DragNone;
    Handle m_dragHandle = Handle::None;
    QPointF m_pressPos;
    QPointF m_dragPointer;
    QPointF m_scenePos;
    AnnotationObject m_dragOriginal;
    AnnotationObject m_dragCurrent;
    QGraphicsItem *m_draftItem = nullptr;
    bool m_draftIsOcclusion = false;
    int m_hoverId = 0;
    qreal m_viewScale = 1.0;
    bool m_committingFromFocus = false;
};

} // namespace qtshot
