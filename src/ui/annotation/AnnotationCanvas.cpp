#include "ui/annotation/AnnotationCanvas.h"

#include "annotation/AnnotationText.h"
#include "compositing/Compositor.h"

#include <QApplication>
#include <QFocusEvent>
#include <QFont>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShowEvent>
#include <QStyleOptionGraphicsItem>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QtMath>

namespace qtshot {
namespace {

constexpr qreal kMinObjectSize = 8.0;
constexpr qreal kTextWrapLimit = 600.0;

QRectF selectionOutlineRect(const AnnotationObject &obj)
{
    QRectF r = objectVisualBounds(obj);
    if (obj.kind == AnnotationObject::Kind::Arrow) {
        // objectVisualBounds already unions start/end; give a small margin so the dashed box hugs the line.
        r = r.adjusted(-2, -2, 2, 2);
    }
    return r;
}

QColor handleFill()
{
    return QColor(255, 255, 255, 245);
}

QColor accentColor()
{
    return QColor(0, 122, 255, 230);
}

void paintSelectionChrome(QPainter *painter, const AnnotationObject &obj, bool selected, bool hovered)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setBrush(Qt::NoBrush);
    if (selected) {
        QPen pen(accentColor(), 1.4);
        pen.setStyle(Qt::DashLine);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawRect(selectionOutlineRect(obj).adjusted(-2, -2, 2, 2));
        if (objectHasResizeHandles(obj)) {
            const qreal hs = 4.0; // half-size of handle square in logical pixels
            painter->setPen(QPen(accentColor(), 1.2));
            painter->setBrush(handleFill());
            const auto handles = objectHandles(obj);
            for (const auto &h : handles) {
                QRectF hr(h.second.x() - hs, h.second.y() - hs, hs * 2.0, hs * 2.0);
                if (obj.kind == AnnotationObject::Kind::Arrow) {
                    painter->setBrush(accentColor());
                    painter->drawEllipse(hr);
                } else {
                    painter->drawRect(hr);
                }
            }
        }
    } else if (hovered) {
        QPen pen(QColor(255, 255, 255, 200), 3.0);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawRect(selectionOutlineRect(obj).adjusted(-3, -3, 3, 3));
        QPen pen2(accentColor(), 1.2);
        pen2.setCosmetic(true);
        painter->setPen(pen2);
        painter->drawRect(selectionOutlineRect(obj).adjusted(-3, -3, 3, 3));
    }
    painter->restore();
}

Qt::CursorShape cursorForHandle(Handle h)
{
    switch (h) {
    case Handle::TopLeft:
    case Handle::BottomRight:
        return Qt::SizeFDiagCursor;
    case Handle::TopRight:
    case Handle::BottomLeft:
        return Qt::SizeBDiagCursor;
    case Handle::Top:
    case Handle::Bottom:
        return Qt::SizeVerCursor;
    case Handle::Left:
    case Handle::Right:
        return Qt::SizeHorCursor;
    case Handle::ArrowStart:
    case Handle::ArrowEnd:
        return Qt::SizeAllCursor;
    default:
        return Qt::ArrowCursor;
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------
// CanvasObjectItem
// ---------------------------------------------------------------------------------------------

CanvasObjectItem::CanvasObjectItem(AnnotationCanvas *canvas, const AnnotationObject &object)
    : m_canvas(canvas)
    , m_object(object)
{
    setAcceptedMouseButtons(Qt::NoButton);
    setAcceptHoverEvents(false);
}

void CanvasObjectItem::setObject(const AnnotationObject &object)
{
    prepareGeometryChange();
    m_object = object;
    update();
}

QRectF CanvasObjectItem::boundingRect() const
{
    return objectVisualBounds(m_object).adjusted(-10, -10, 10, 10);
}

void CanvasObjectItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *)
{
    if (!m_canvas || m_object.isOcclusion())
        return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);
    Compositor::paintAnnotation(*painter, m_object);
    painter->restore();

    const AnnotationState *st = m_canvas->state();
    const bool pointerMode = st && st->tool == AnnotationTool::Pointer;
    const bool selected = pointerMode && m_canvas->isSelected(m_object.id);
    const bool hovered = pointerMode && m_canvas->hoveredId() == m_object.id && !selected;
    if (selected || hovered) {
        paintSelectionChrome(painter, m_object, selected, hovered);
    }
}

// ---------------------------------------------------------------------------------------------
// OcclusionProxyItem
// ---------------------------------------------------------------------------------------------

OcclusionProxyItem::OcclusionProxyItem(AnnotationCanvas *canvas, const AnnotationObject &object)
    : m_canvas(canvas)
    , m_object(object)
{
    setAcceptedMouseButtons(Qt::NoButton);
    setAcceptHoverEvents(false);
}

void OcclusionProxyItem::setObject(const AnnotationObject &object)
{
    m_patch = QImage();
    m_patchRect = QRect();
    prepareGeometryChange();
    m_object = object;
    update();
}

QRectF OcclusionProxyItem::boundingRect() const
{
    return objectVisualBounds(m_object).adjusted(-10, -10, 10, 10);
}

void OcclusionProxyItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *)
{
    if (!m_canvas)
        return;
    const AnnotationState *st = m_canvas->state();
    if (!st || st->snapshot.basePixels.isNull())
        return;

    const QImage &base = st->snapshot.basePixels;
    if (m_patch.isNull() || m_patchBaseKey != base.cacheKey() || m_patchBaseSize != base.size()) {
        const OcclusionPatch patch = Compositor::occlusionPatch(st->snapshot, m_object);
        m_patch = patch.image;
        m_patchRect = patch.physicalRect;
        m_patchBaseKey = base.cacheKey();
        m_patchBaseSize = base.size();
    }
    if (m_patch.isNull())
        return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    Compositor::paintOcclusionPatch(*painter, m_patch, m_patchRect, st->snapshot.scaleX, st->snapshot.scaleY);
    painter->restore();

    const bool pointerMode = st->tool == AnnotationTool::Pointer;
    const bool selected = pointerMode && m_canvas->isSelected(m_object.id);
    const bool hovered = pointerMode && m_canvas->hoveredId() == m_object.id && !selected;
    if (selected || hovered)
        paintSelectionChrome(painter, m_object, selected, hovered);
}

// ---------------------------------------------------------------------------------------------
// InlineTextItem
// ---------------------------------------------------------------------------------------------

InlineTextItem::InlineTextItem(AnnotationCanvas *canvas)
    : m_canvas(canvas)
{
}

void InlineTextItem::keyPressEvent(QKeyEvent *event)
{
    if (!m_canvas) {
        QGraphicsTextItem::keyPressEvent(event);
        return;
    }
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    const bool controlOrAlt = event->modifiers().testFlag(Qt::ControlModifier) || event->modifiers().testFlag(Qt::AltModifier);
    if (event->key() == Qt::Key_Escape) {
        // Let the controller's ordered Escape handling cancel this edit (dialog stays open).
        m_canvas->state()->controller->handleEscape();
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !shift && !controlOrAlt) {
        m_canvas->commitInlineText();
        event->accept();
        return;
    }
    // Everything else (IME keys, digits, Ctrl+C/V/A, Shift+Enter, arrows, ...) is handled by the
    // Qt text control, which supports QInputMethodEvent for composition and commit strings.
    QGraphicsTextItem::keyPressEvent(event);
}

// ---------------------------------------------------------------------------------------------
// AnnotationCanvas
// ---------------------------------------------------------------------------------------------

AnnotationCanvas::AnnotationCanvas(AnnotationState *state, QWidget *parent)
    : QGraphicsView(parent)
    , m_state(state)
{
    setObjectName(QStringLiteral("qtshotAnnotationCanvas"));
    m_scene = new QGraphicsScene(this);
    m_scene->setSceneRect(QRectF());
    m_scene->setBackgroundBrush(Qt::NoBrush);
    m_scene->setItemIndexMethod(QGraphicsScene::NoIndex);
    setScene(m_scene);

    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setAlignment(Qt::AlignLeft | Qt::AlignTop);
    setRenderHint(QPainter::Antialiasing, true);
    setRenderHint(QPainter::TextAntialiasing, true);
    setRenderHint(QPainter::SmoothPixmapTransform, false);
    setOptimizationFlag(QGraphicsView::DontSavePainterState, true);
    setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    setDragMode(QGraphicsView::NoDrag);
    setInteractive(true);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    setAutoFillBackground(false);
    viewport()->setAutoFillBackground(false);
    setAttribute(Qt::WA_TranslucentBackground, true);
    viewport()->setAttribute(Qt::WA_TranslucentBackground, true);
    setBackgroundBrush(Qt::NoBrush);
    setStyleSheet(QStringLiteral("QGraphicsView { background: transparent; border: none; }"));
    viewport()->setStyleSheet(QStringLiteral("background: transparent;"));
    setCursor(Qt::ArrowCursor);
    viewport()->setCursor(Qt::ArrowCursor);
    setProperty("currentTool", static_cast<int>(AnnotationTool::Pointer));
}

AnnotationCanvas::~AnnotationCanvas()
{
    // Scene children are deleted with the scene (child of this view). Text item is parented to the scene.
    m_textItem = nullptr;
    m_draftItem = nullptr;
}

void AnnotationCanvas::syncDocument()
{
    clearDraft();
    for (CanvasObjectItem *item : std::as_const(m_items)) {
        if (item->scene())
            m_scene->removeItem(item);
        delete item;
    }
    m_items.clear();
    for (OcclusionProxyItem *item : std::as_const(m_proxies)) {
        if (item->scene())
            m_scene->removeItem(item);
        delete item;
    }
    m_proxies.clear();
    if (!m_state)
        return;

    const QSizeF logical = m_state->snapshot.logicalSize;
    const bool validLogical = logical.width() > 0.0 && logical.height() > 0.0;
    m_scene->setSceneRect(validLogical ? QRectF(QPointF(0, 0), logical) : QRectF());
    updateViewTransform();

    for (const AnnotationObject &obj : std::as_const(m_state->objects)) {
        if (obj.isOcclusion()) {
            auto *proxy = new OcclusionProxyItem(this, obj);
            proxy->setZValue(1.0);
            m_scene->addItem(proxy);
            m_proxies.insert(obj.id, proxy);
        } else {
            auto *item = new CanvasObjectItem(this, obj);
            item->setZValue(2.0);
            if (m_textItem && m_editingId == obj.id && obj.kind == AnnotationObject::Kind::Text)
                item->setVisible(false);
            m_scene->addItem(item);
            m_items.insert(obj.id, item);
        }
    }
    invalidateVisuals();
}

void AnnotationCanvas::invalidateVisuals()
{
    if (m_scene)
        m_scene->update();
    viewport()->update();
}

void AnnotationCanvas::onStateChanged()
{
    if (!m_state)
        return;
    setProperty("currentTool", static_cast<int>(m_state->tool));
    const AnnotationTool tool = m_state->tool;
    if (tool != AnnotationTool::Pointer) {
        if (m_hoverId != 0) {
            m_hoverId = 0;
            if (m_scene)
                m_scene->update();
        }
        if (!m_textItem)
            viewport()->setCursor(Qt::CrossCursor);
    } else {
        if (!m_textItem)
            updateCursorFor(m_scenePos);
    }
    invalidateVisuals();
}

void AnnotationCanvas::clearDraft()
{
    if (m_draftItem) {
        if (m_draftItem->scene())
            m_scene->removeItem(m_draftItem);
        delete m_draftItem;
        m_draftItem = nullptr;
    }
    m_draftIsOcclusion = false;
}

QRectF AnnotationCanvas::canvasRect() const
{
    return QRectF(QPointF(0, 0), m_state ? m_state->snapshot.logicalSize : QSizeF());
}

QPointF AnnotationCanvas::clampToCanvas(const QPointF &p) const
{
    return clampPointToCanvas(p, m_state ? m_state->snapshot.logicalSize : QSizeF());
}

int AnnotationCanvas::hitTestObject(const QPointF &scenePos) const
{
    if (!m_state)
        return 0;
    // Topmost normal annotation first (document order == z order among normal objects)...
    for (int i = m_state->objects.size() - 1; i >= 0; --i) {
        const AnnotationObject &obj = m_state->objects.at(i);
        if (obj.isOcclusion())
            continue;
        if (objectHitTest(obj, scenePos, 4.0))
            return obj.id;
    }
    // ...then occlusions, topmost first.
    for (int i = m_state->objects.size() - 1; i >= 0; --i) {
        const AnnotationObject &obj = m_state->objects.at(i);
        if (!obj.isOcclusion())
            continue;
        if (objectHitTest(obj, scenePos, 3.0))
            return obj.id;
    }
    return 0;
}

Handle AnnotationCanvas::hitTestHandle(const QPointF &scenePos) const
{
    if (!m_state || m_state->tool != AnnotationTool::Pointer || m_state->selectedId == 0)
        return Handle::None;
    const AnnotationObject *obj = m_state->find(m_state->selectedId);
    if (!obj || !objectHasResizeHandles(*obj))
        return Handle::None;
    const qreal tolerance = 9.0 / qMax<qreal>(0.2, m_viewScale);
    return objectHandleAt(*obj, scenePos, tolerance);
}

void AnnotationCanvas::updateCursorFor(const QPointF &scenePos)
{
    if (!m_state)
        return;
    if (m_state->tool != AnnotationTool::Pointer) {
        viewport()->setCursor(Qt::CrossCursor);
        return;
    }
    const Handle h = hitTestHandle(scenePos);
    if (h != Handle::None) {
        viewport()->setCursor(cursorForHandle(h));
        m_scenePos = scenePos;
        return;
    }
    const int hovered = hitTestObject(scenePos);
    if (hovered != m_hoverId) {
        m_hoverId = hovered;
        invalidateVisuals();
    }
    viewport()->setCursor(hovered != 0 ? Qt::SizeAllCursor : Qt::ArrowCursor);
}

void AnnotationCanvas::updateViewTransform()
{
    const QRectF r = m_scene->sceneRect();
    const qreal vw = viewport()->width();
    const qreal vh = viewport()->height();
    if (!r.isEmpty() && vw > 0.0 && vh > 0.0
        && (qAbs(vw - r.width()) > 0.5 || qAbs(vh - r.height()) > 0.5)) {
        // The host sized the widget differently from the logical scene (e.g. a HiDPI widget that
        // is already expressed in logical pixels). Fit the logical snapshot into the widget.
        fitInView(r, Qt::IgnoreAspectRatio);
    } else {
        resetTransform();
    }
    m_viewScale = transform().m11();
}

void AnnotationCanvas::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    updateViewTransform();
}

void AnnotationCanvas::showEvent(QShowEvent *event)
{
    QGraphicsView::showEvent(event);
    updateViewTransform();
}

bool AnnotationCanvas::focusNextPrevChild(bool)
{
    // Never move focus to hidden overlay widgets while the canvas has focus.
    return false;
}

bool AnnotationCanvas::isSelected(int id) const
{
    return m_state && id != 0 && m_state->selectedId == id;
}

void AnnotationCanvas::setEditingUi(bool editing)
{
    if (!m_state)
        return;
    m_state->editing = editing;
    m_state->notifyEditingChanged();
    m_state->syncUiState();
}

namespace {

void configureTextItem(QGraphicsTextItem *item, const QString &text, const QFont &font, const QColor &color, qreal wrap)
{
    item->setPlainText(text);
    item->setFont(font);
    item->setDefaultTextColor(color);
    item->document()->setDocumentMargin(0.0);
    item->setTextWidth(wrap);
    item->setTextInteractionFlags(Qt::TextEditorInteraction);
    item->setFlag(QGraphicsItem::ItemAcceptsInputMethod, true);
    item->setFlag(QGraphicsItem::ItemIsFocusable, true);
    item->setZValue(1000.0);
    item->setAcceptedMouseButtons(Qt::LeftButton);
}

} // namespace

bool AnnotationCanvas::beginNewText(const QPointF &scenePos)
{
    if (!m_state)
        return false;
    if (m_textItem) {
        if (!commitInlineText())
            return false;
        if (m_textItem)
            return false;
    }
    const QSizeF logical = m_state->snapshot.logicalSize;
    if (logical.width() < 1.0 || logical.height() < 1.0)
        return false;

    const qreal margin = 2.0;
    qreal x = qBound<qreal>(0.0, scenePos.x(), qMax<qreal>(0.0, logical.width() - 48.0));
    if (logical.width() <= 48.0)
        x = 0.0;
    const qreal y = qBound<qreal>(0.0, scenePos.y(), qMax<qreal>(0.0, logical.height() - 26.0));
    qreal wrap = qMin(kTextWrapLimit, logical.width() - x - margin);
    if (wrap < 24.0)
        wrap = qMax<qreal>(8.0, logical.width() - x - margin);

    m_editingId = 0;
    m_editOriginalText.clear();
    m_editPos = QPointF(x, y);
    m_editWrapWidth = wrap;
    m_editColor = m_state->defaults.color;
    m_editFontSize = m_state->defaults.fontSize;

    auto *item = new InlineTextItem(this);
    configureTextItem(item, QString(), AnnotationText::fontForSize(m_editFontSize), m_editColor, m_editWrapWidth);
    m_textItem = item;
    m_scene->addItem(item);
    item->setPos(m_editPos);

    setEditingUi(true);
    setFocus(Qt::OtherFocusReason);
    item->setFocus(Qt::MouseFocusReason);
    return true;
}

bool AnnotationCanvas::beginReeditText(int id)
{
    if (!m_state)
        return false;
    const AnnotationObject *obj = m_state->find(id);
    if (!obj || obj->kind != AnnotationObject::Kind::Text)
        return false;
    if (m_textItem) {
        if (!commitInlineText())
            return false;
        if (m_textItem)
            return false;
        obj = m_state->find(id);
        if (!obj)
            return false;
    }
    const QSizeF logical = m_state->snapshot.logicalSize;
    m_editingId = id;
    m_editOriginalText = obj->text;
    m_editPos = obj->rect.topLeft();
    qreal wrap = obj->textWrapWidth;
    if (wrap <= 0.0)
        wrap = qMax<qreal>(24.0, qMin(kTextWrapLimit, logical.width() - m_editPos.x()));
    m_editWrapWidth = wrap;
    m_editColor = obj->color;
    m_editFontSize = obj->fontSize;

    auto *item = new InlineTextItem(this);
    configureTextItem(item, obj->text, AnnotationText::fontForSize(m_editFontSize), m_editColor, m_editWrapWidth);
    m_textItem = item;
    m_scene->addItem(item);
    item->setPos(m_editPos);
    QTextCursor cursor = item->textCursor();
    cursor.movePosition(QTextCursor::End);
    item->setTextCursor(cursor);

    if (CanvasObjectItem *existing = m_items.value(id))
        existing->setVisible(false);

    setEditingUi(true);
    setFocus(Qt::OtherFocusReason);
    item->setFocus(Qt::MouseFocusReason);
    invalidateVisuals();
    return true;
}

bool AnnotationCanvas::commitInlineText()
{
    if (!m_state || !m_textItem || m_committing)
        return true;
    m_committing = true;

    const QString raw = m_textItem->toPlainText();
    const QString text = raw;
    const int editId = m_editingId;
    const QPointF pos = m_editPos;
    const qreal wrap = m_editWrapWidth;
    const int fontSize = m_editFontSize;
    const QColor color = m_editColor;

    auto finishEditing = [this]() {
        QGraphicsTextItem *item = m_textItem;
        m_textItem = nullptr;
        const int id = m_editingId;
        m_editingId = 0;
        if (item) {
            item->clearFocus();
            if (item->scene())
                m_scene->removeItem(item);
            item->setVisible(false);
            item->deleteLater();
        }
        if (m_state) {
            m_state->editing = false;
            m_state->notifyEditingChanged();
            if (id != 0) {
                if (CanvasObjectItem *existing = m_items.value(id))
                    existing->setVisible(true);
            }
            m_state->syncUiState();
        }
        if (!m_committingFromFocus)
            setFocus(Qt::OtherFocusReason);
    };

    if (text.trimmed().isEmpty()) {
        // Empty / whitespace-only text is discarded; a re-edit keeps the previous content.
        finishEditing();
        if (editId != 0)
            m_state->notifyNotice(QStringLiteral("文本为空，已恢复原内容。"));
        m_committing = false;
        return true;
    }

    const QSizeF size = AnnotationText::measure(text, fontSize, wrap);
    const QSizeF logical = m_state->snapshot.logicalSize;
    const qreal eps = 0.01;
    if (pos.x() < -eps || pos.y() < -eps || pos.x() + size.width() > logical.width() + eps
        || pos.y() + size.height() > logical.height() + eps) {
        m_state->notifyNotice(QStringLiteral("文本超出选区范围，无法提交。请精简内容或调整位置后再按 Enter。"));
        m_committing = false;
        return false;
    }

    finishEditing();

    if (editId != 0) {
        const AnnotationObject *current = m_state->find(editId);
        if (current) {
            AnnotationObject before = *current;
            AnnotationObject after = before;
            after.text = text;
            after.textWrapWidth = wrap;
            after.rect = QRectF(pos, size);
            m_state->pushModify(before, after, QStringLiteral("编辑文本"));
        }
    } else {
        AnnotationObject obj = makeProtoObject(m_state->nextId, AnnotationTool::Text, pos, m_state->defaults);
        obj.id = m_state->nextId;
        obj.kind = AnnotationObject::Kind::Text;
        obj.rect = QRectF(pos, size);
        obj.text = text;
        obj.textWrapWidth = wrap;
        obj.color = color;
        obj.fontSize = fontSize;
        m_state->pushAdd(obj);
    }
    m_committing = false;
    return true;
}

bool AnnotationCanvas::cancelInlineText()
{
    if (!m_state || !m_textItem || m_committing)
        return false;
    m_committing = true;
    const int editId = m_editingId;
    QGraphicsTextItem *item = m_textItem;
    m_textItem = nullptr;
    m_editingId = 0;
    if (item) {
        item->clearFocus();
        if (item->scene())
            m_scene->removeItem(item);
        item->setVisible(false);
        item->deleteLater();
    }
    m_state->editing = false;
    m_state->notifyEditingChanged();
    if (editId != 0) {
        if (CanvasObjectItem *existing = m_items.value(editId))
            existing->setVisible(true);
    }
    m_state->syncUiState();
    if (!m_committingFromFocus)
        setFocus(Qt::OtherFocusReason);
    invalidateVisuals();
    m_committing = false;
    return true;
}

void AnnotationCanvas::focusOutEvent(QFocusEvent *event)
{
    QGraphicsView::focusOutEvent(event);
    if (m_textItem && !m_committing) {
        m_committingFromFocus = true;
        const bool ok = commitInlineText();
        m_committingFromFocus = false;
        if (!ok && m_textItem && isVisible()) {
            // Commit was refused (text overflows): keep editing and take focus back.
            QTimer::singleShot(0, this, [this]() {
                if (m_textItem) {
                    setFocus(Qt::OtherFocusReason);
                    m_textItem->setFocus(Qt::MouseFocusReason);
                }
            });
        }
    }
}

void AnnotationCanvas::leaveEvent(QEvent *event)
{
    if (m_hoverId != 0) {
        m_hoverId = 0;
        invalidateVisuals();
    }
    if (!m_textItem && m_state && m_state->tool == AnnotationTool::Pointer)
        viewport()->setCursor(Qt::ArrowCursor);
    QGraphicsView::leaveEvent(event);
}

void AnnotationCanvas::keyPressEvent(QKeyEvent *event)
{
    if (!m_state) {
        QGraphicsView::keyPressEvent(event);
        return;
    }
    if (m_textItem) {
        // Forward to the inline text item (focus item): handles Enter, Shift+Enter, IME, clipboard.
        QGraphicsView::keyPressEvent(event);
        return;
    }
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)
        && m_state->tool == AnnotationTool::Pointer && m_state->selectedId != 0 && m_drag == DragNone) {
        m_state->deleteSelected();
        event->accept();
        return;
    }
    // Escape is intentionally not consumed here: the host asks AnnotationController::handleEscape()
    // so that the ordered cancel/tool/selection/session logic stays authoritative.
    if (event->key() == Qt::Key_Escape) {
        event->ignore();
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void AnnotationCanvas::mousePressEvent(QMouseEvent *event)
{
    if (!m_state) {
        QGraphicsView::mousePressEvent(event);
        return;
    }
    const QPointF pos = mapToScene(event->position().toPoint());
    m_scenePos = pos;

    if (m_textItem) {
        if (m_textItem->sceneBoundingRect().adjusted(-2, -2, 2, 2).contains(pos)) {
            // Let Qt place the text cursor inside the inline editor.
            QGraphicsView::mousePressEvent(event);
            return;
        }
        if (!commitInlineText()) {
            event->accept();
            return;
        }
    }

    if (event->button() != Qt::LeftButton) {
        QGraphicsView::mousePressEvent(event);
        return;
    }
    setFocus(Qt::MouseFocusReason);

    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    m_pressPos = clampToCanvas(pos);

    switch (m_state->tool) {
    case AnnotationTool::Pointer:
        handlePointerPress(pos, shift);
        break;
    case AnnotationTool::Text:
        beginNewText(clampToCanvas(pos));
        break;
    case AnnotationTool::Number: {
        // Sequence stamps are placed with a single click; the new number is max(existing) + 1.
        const QPointF p = clampToCanvas(pos);
        const QSizeF logical = m_state->snapshot.logicalSize;
        AnnotationObject obj = makeProtoObject(m_state->nextId, AnnotationTool::Number, p, m_state->defaults);
        const qreal d = qMax<qreal>(8.0, obj.numberDiameter > 0 ? obj.numberDiameter : 28.0);
        QPointF topLeft(p.x() - d / 2.0, p.y() - d / 2.0);
        topLeft.setX(qBound<qreal>(0.0, topLeft.x(), qMax<qreal>(0.0, logical.width() - d)));
        topLeft.setY(qBound<qreal>(0.0, topLeft.y(), qMax<qreal>(0.0, logical.height() - d)));
        obj.rect = QRectF(topLeft, QSizeF(d, d));
        obj.numberDiameter = d;
        obj.number = m_state->maxNumber() + 1;
        m_state->pushAdd(obj);
        break;
    }
    default:
        startCreate(pos, shift);
        break;
    }
    event->accept();
}

void AnnotationCanvas::handlePointerPress(const QPointF &scenePos, bool)
{
    const Handle handle = hitTestHandle(scenePos);
    if (handle != Handle::None && m_state->selectedId != 0) {
        const AnnotationObject *obj = m_state->find(m_state->selectedId);
        if (obj) {
            m_drag = DragHandle;
            m_dragHandle = handle;
            m_dragOriginal = *obj;
            m_dragCurrent = *obj;
            m_pressPos = clampToCanvas(scenePos);
            return;
        }
    }
    const int id = hitTestObject(scenePos);
    if (id != 0) {
        m_state->selectObject(id);
        const AnnotationObject *obj = m_state->find(id);
        if (obj) {
            m_drag = DragMove;
            m_dragOriginal = *obj;
            m_dragCurrent = *obj;
            m_pressPos = clampToCanvas(scenePos);
        }
    } else {
        m_state->clearSelection();
    }
}

void AnnotationCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_state) {
        QGraphicsView::mouseMoveEvent(event);
        return;
    }
    const QPointF pos = mapToScene(event->position().toPoint());
    m_scenePos = pos;
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);

    if (m_drag == DragNone) {
        if (m_textItem) {
            QGraphicsView::mouseMoveEvent(event);
            return;
        }
        if (m_state->tool == AnnotationTool::Pointer)
            updateCursorFor(pos);
        else
            viewport()->setCursor(Qt::CrossCursor);
        event->accept();
        return;
    }
    if (m_drag == DragCreate)
        updateCreate(pos, shift);
    else
        updateDrag(pos, shift);
    event->accept();
}

void AnnotationCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_state) {
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }
    if (m_textItem) {
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }
    const QPointF releasePos = mapToScene(event->position().toPoint());
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    if (m_drag == DragCreate) {
        updateCreate(releasePos, shift);
        finishCreate();
    } else if (m_drag == DragMove || m_drag == DragHandle) {
        updateDrag(releasePos, shift);
        finishDrag();
    }
    event->accept();
}

void AnnotationCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!m_state) {
        QGraphicsView::mouseDoubleClickEvent(event);
        return;
    }
    if (m_textItem) {
        QGraphicsView::mouseDoubleClickEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton && m_state->tool == AnnotationTool::Pointer) {
        const QPointF pos = mapToScene(event->position().toPoint());
        const int id = hitTestObject(pos);
        if (id != 0) {
            const AnnotationObject *obj = m_state->find(id);
            if (obj && obj->kind == AnnotationObject::Kind::Text) {
                m_state->selectObject(id);
                beginReeditText(id);
                event->accept();
                return;
            }
        }
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void AnnotationCanvas::startCreate(const QPointF &scenePos, bool shift)
{
    const AnnotationTool tool = m_state->tool;
    const QPointF start = clampToCanvas(scenePos);
    m_pressPos = start;
    m_dragPointer = start;
    m_drag = DragCreate;
    m_dragOriginal = makeProtoObject(m_state->nextId, tool, start, m_state->defaults);
    m_dragCurrent = m_dragOriginal;
    const auto createHandle = [](const QPointF &anchor, const QPointF &pointer) {
        const bool left = pointer.x() < anchor.x();
        const bool top = pointer.y() < anchor.y();
        if (top)
            return left ? Handle::TopLeft : Handle::TopRight;
        return left ? Handle::BottomLeft : Handle::BottomRight;
    };
    const Handle dragHandle = tool == AnnotationTool::Arrow ? Handle::ArrowEnd : createHandle(start, start);
    if (shift)
        applyHandleDrag(m_dragCurrent, dragHandle, start, start, m_state->snapshot.logicalSize, true);

    clearDraft();
    m_draftIsOcclusion = m_dragCurrent.isOcclusion();
    if (m_draftIsOcclusion)
        m_draftItem = new OcclusionProxyItem(this, m_dragCurrent);
    else
        m_draftItem = new CanvasObjectItem(this, m_dragCurrent);
    m_draftItem->setZValue(50.0);
    m_scene->addItem(m_draftItem);
    invalidateVisuals();
}

void AnnotationCanvas::updateCreate(const QPointF &scenePos, bool shift)
{
    const AnnotationTool tool = m_state->tool;
    const QPointF pointer = clampToCanvas(scenePos);
    m_dragPointer = pointer;
    AnnotationObject obj = makeProtoObject(m_state->nextId, tool, m_dragOriginal.start, m_state->defaults);
    // Shapes/occlusions can be dragged in any direction: pick the corner handle opposite
    // to the drag so the rectangle always spans the pressed point and the pointer.
    Handle dragHandle = Handle::ArrowEnd;
    if (tool != AnnotationTool::Arrow) {
        const QPointF anchor = m_dragOriginal.start;
        const bool left = pointer.x() < anchor.x();
        const bool top = pointer.y() < anchor.y();
        if (top)
            dragHandle = left ? Handle::TopLeft : Handle::TopRight;
        else
            dragHandle = left ? Handle::BottomLeft : Handle::BottomRight;
    }
    applyHandleDrag(obj, dragHandle, pointer, m_dragOriginal.start, m_state->snapshot.logicalSize, shift);
    m_dragCurrent = obj;
    if (m_draftItem) {
        if (m_draftIsOcclusion)
            static_cast<OcclusionProxyItem *>(m_draftItem)->setObject(m_dragCurrent);
        else
            static_cast<CanvasObjectItem *>(m_draftItem)->setObject(m_dragCurrent);
    }
}

void AnnotationCanvas::finishCreate()
{
    if (!m_state || m_drag != DragCreate) {
        m_drag = DragNone;
        return;
    }
    const AnnotationObject obj = m_dragCurrent;
    m_drag = DragNone;
    clearDraft();

    // A plain click (or a 1-2px jitter) must not create a tiny object. Real drags are
    // clamped to the 8x8 minimum by applyHandleDrag; here we only decide whether the
    // gesture was a drag at all (at least 3 logical px in both axes / in length).
    constexpr qreal kDragThreshold = 3.0;
    const QPointF dragDelta = m_dragPointer - m_pressPos;
    bool bigEnough = false;
    if (obj.kind == AnnotationObject::Kind::Arrow)
        bigEnough = QLineF(m_pressPos, m_dragPointer).length() >= kDragThreshold - 1e-6;
    else
        bigEnough = std::abs(dragDelta.x()) >= kDragThreshold - 1e-6
                    && std::abs(dragDelta.y()) >= kDragThreshold - 1e-6;
    if (!bigEnough) {
        invalidateVisuals();
        return;
    }
    m_state->pushAdd(obj);
}

void AnnotationCanvas::updateDrag(const QPointF &scenePos, bool shift)
{
    if (!m_state)
        return;
    if (m_drag == DragCreate)
        return; // handled by updateCreate
    if (m_drag == DragMove) {
        AnnotationObject obj = m_dragOriginal;
        const QPointF delta = clampToCanvas(scenePos) - m_pressPos;
        moveObject(obj, delta, m_state->snapshot.logicalSize);
        m_dragCurrent = obj;
    } else if (m_drag == DragHandle) {
        AnnotationObject obj = m_dragOriginal;
        applyHandleDrag(obj, m_dragHandle, clampToCanvas(scenePos), m_pressPos,
                        m_state->snapshot.logicalSize, shift);
        m_dragCurrent = obj;
    } else {
        return;
    }
    const int id = m_dragOriginal.id;
    if (OcclusionProxyItem *proxy = m_proxies.value(id)) {
        proxy->setObject(m_dragCurrent);
    } else if (CanvasObjectItem *item = m_items.value(id)) {
        item->setObject(m_dragCurrent);
    }
    m_scene->update();
}

void AnnotationCanvas::finishDrag()
{
    if (!m_state) {
        m_drag = DragNone;
        return;
    }
    const DragKind kind = m_drag;
    m_drag = DragNone;
    if (!sameGeometry(m_dragOriginal, m_dragCurrent)) {
        m_state->pushModify(m_dragOriginal, m_dragCurrent,
                            kind == DragMove ? QStringLiteral("移动标注") : QStringLiteral("调整标注"));
    } else {
        // Nothing changed: restore live visuals from the document copy.
        const int id = m_dragOriginal.id;
        if (OcclusionProxyItem *proxy = m_proxies.value(id))
            proxy->setObject(m_dragOriginal);
        else if (CanvasObjectItem *item = m_items.value(id))
            item->setObject(m_dragOriginal);
    }
}

} // namespace qtshot
