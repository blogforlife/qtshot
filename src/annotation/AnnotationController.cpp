#include "contracts/Canvas.h"

#include "annotation/AnnotationInternal.h"
#include "compositing/Compositor.h"
#include "ui/annotation/AnnotationCanvas.h"
#include "ui/annotation/AnnotationToolBar.h"

#include <QHash>
#include <QPointer>
#include <QUndoCommand>
#include <QUndoStack>

namespace qtshot {
namespace {

QHash<const AnnotationController *, AnnotationState *> &registry()
{
    static QHash<const AnnotationController *, AnnotationState *> instance;
    return instance;
}

QString commandNameForKind(AnnotationObject::Kind kind)
{
    switch (kind) {
    case AnnotationObject::Kind::Rect: return QStringLiteral("矩形");
    case AnnotationObject::Kind::Ellipse: return QStringLiteral("椭圆");
    case AnnotationObject::Kind::Arrow: return QStringLiteral("箭头");
    case AnnotationObject::Kind::Text: return QStringLiteral("文本");
    case AnnotationObject::Kind::Number: return QStringLiteral("序号");
    case AnnotationObject::Kind::Mosaic: return QStringLiteral("马赛克遮挡");
    case AnnotationObject::Kind::Blur: return QStringLiteral("模糊遮挡");
    case AnnotationObject::Kind::Solid: return QStringLiteral("纯色遮挡");
    }
    return QStringLiteral("标注");
}

class AddObjectCommand : public QUndoCommand {
public:
    AddObjectCommand(AnnotationState *state, const AnnotationObject &object)
        : QUndoCommand(QStringLiteral("添加%1").arg(commandNameForKind(object.kind)))
        , m_state(state)
        , m_object(object)
    {
    }
    void redo() override
    {
        if (m_state)
            m_state->applyDirectAdd(m_object);
    }
    void undo() override
    {
        if (m_state)
            m_state->applyDirectRemove(m_object.id);
    }

private:
    AnnotationState *m_state = nullptr;
    AnnotationObject m_object;
};

class RemoveObjectCommand : public QUndoCommand {
public:
    RemoveObjectCommand(AnnotationState *state, const AnnotationObject &object, int index)
        : QUndoCommand(QStringLiteral("删除%1").arg(commandNameForKind(object.kind)))
        , m_state(state)
        , m_object(object)
        , m_index(index)
    {
    }
    void redo() override
    {
        if (m_state)
            m_state->applyDirectRemove(m_object.id);
    }
    void undo() override
    {
        if (m_state)
            m_state->applyDirectInsert(m_object, m_index);
    }

private:
    AnnotationState *m_state = nullptr;
    AnnotationObject m_object;
    int m_index = -1;
};

class ModifyObjectCommand : public QUndoCommand {
public:
    ModifyObjectCommand(AnnotationState *state, const AnnotationObject &before, const AnnotationObject &after,
                        const QString &text)
        : QUndoCommand(text.isEmpty() ? QStringLiteral("修改标注") : text)
        , m_state(state)
        , m_before(before)
        , m_after(after)
    {
    }
    void redo() override
    {
        if (m_state)
            m_state->applyDirectReplace(m_after);
    }
    void undo() override
    {
        if (m_state)
            m_state->applyDirectReplace(m_before);
    }

private:
    AnnotationState *m_state = nullptr;
    AnnotationObject m_before;
    AnnotationObject m_after;
};

} // namespace

// ---------------------------------------------------------------------------------------------
// AnnotationState
// ---------------------------------------------------------------------------------------------

int AnnotationState::indexOf(int id) const
{
    if (id == 0)
        return -1;
    for (int i = 0; i < objects.size(); ++i) {
        if (objects.at(i).id == id)
            return i;
    }
    return -1;
}

const AnnotationObject *AnnotationState::find(int id) const
{
    const int i = indexOf(id);
    return i >= 0 ? &objects.at(i) : nullptr;
}

AnnotationObject *AnnotationState::findMutable(int id)
{
    const int i = indexOf(id);
    return i >= 0 ? &objects[i] : nullptr;
}

int AnnotationState::maxNumber() const
{
    int maximum = 0;
    for (const AnnotationObject &obj : objects) {
        if (obj.kind == AnnotationObject::Kind::Number)
            maximum = qMax(maximum, obj.number);
    }
    return maximum;
}

void AnnotationState::applyDirectAdd(const AnnotationObject &obj)
{
    objects.append(obj);
    nextId = qMax(nextId, obj.id + 1);
    if (canvas)
        canvas->syncDocument();
    syncUiState();
}

void AnnotationState::applyDirectInsert(const AnnotationObject &obj, int index)
{
    // Undo of a deletion must restore the object at its original z-order position.
    if (indexOf(obj.id) >= 0)
        return;
    const int at = qBound(0, index, objects.size());
    objects.insert(at, obj);
    nextId = qMax(nextId, obj.id + 1);
    if (canvas)
        canvas->syncDocument();
    syncUiState();
}

void AnnotationState::applyDirectRemove(int id)
{
    const int i = indexOf(id);
    if (i < 0)
        return;
    objects.removeAt(i);
    if (selectedId == id)
        selectedId = 0;
    if (canvas)
        canvas->syncDocument();
    syncUiState();
}

void AnnotationState::applyDirectReplace(const AnnotationObject &obj)
{
    const int i = indexOf(obj.id);
    if (i < 0)
        return;
    objects[i] = obj;
    if (canvas)
        canvas->syncDocument();
    syncUiState();
}

void AnnotationState::pushAdd(const AnnotationObject &obj)
{
    if (undoStack)
        undoStack->push(new AddObjectCommand(this, obj));
}

void AnnotationState::pushRemove(int id)
{
    const AnnotationObject *obj = find(id);
    if (!obj || !undoStack)
        return;
    const AnnotationObject copy = *obj;
    const int index = indexOf(id);
    undoStack->push(new RemoveObjectCommand(this, copy, index));
}

void AnnotationState::pushModify(const AnnotationObject &before, const AnnotationObject &after, const QString &text)
{
    if (!undoStack)
        return;
    if (before.id != after.id || before.id == 0)
        return;
    undoStack->push(new ModifyObjectCommand(this, before, after, text));
}

void AnnotationState::deleteSelected()
{
    if (editing || selectedId == 0)
        return;
    pushRemove(selectedId);
}

void AnnotationState::syncUiState()
{
    if (!controller)
        return;
    const int count = objects.size();
    if (count != lastCount) {
        lastCount = count;
        emit controller->objectCountChanged(count);
    }
    const bool undoAvailable = undoStack && undoStack->canUndo();
    if (undoAvailable != lastCanUndo) {
        lastCanUndo = undoAvailable;
        emit controller->canUndoChanged(undoAvailable);
    }
    const bool redoAvailable = undoStack && undoStack->canRedo();
    if (redoAvailable != lastCanRedo) {
        lastCanRedo = redoAvailable;
        emit controller->canRedoChanged(redoAvailable);
    }
    controller->setProperty("currentTool", static_cast<int>(tool));
    if (toolbar)
        toolbar->syncFromState();
    if (canvas)
        canvas->onStateChanged();
}

void AnnotationState::selectObject(int id)
{
    if (editing)
        return;
    if (indexOf(id) < 0) {
        clearSelection();
        return;
    }
    if (selectedId == id) {
        syncUiState();
        return;
    }
    selectedId = id;
    syncUiState();
}

void AnnotationState::clearSelection()
{
    if (selectedId == 0)
        return;
    selectedId = 0;
    syncUiState();
}

void AnnotationState::notifyEditingChanged()
{
    if (controller)
        emit controller->textEditingChanged(editing);
}

void AnnotationState::notifyAction(OutputAction action)
{
    if (controller)
        emit controller->actionRequested(action);
}

void AnnotationState::notifyNotice(const QString &message)
{
    if (controller)
        emit controller->notice(message);
}

AnnotationState *stateFor(const AnnotationController *controller)
{
    return registry().value(controller, nullptr);
}

// ---------------------------------------------------------------------------------------------
// AnnotationController
// ---------------------------------------------------------------------------------------------

AnnotationController::AnnotationController(QObject *parent)
    : QObject(parent)
{
    auto *st = new AnnotationState;
    st->controller = this;
    st->undoStack = new QUndoStack(this);
    st->undoStack->setUndoLimit(kUndoLimit);
    st->defaults = StyleDefaults();
    st->tool = AnnotationTool::Pointer;
    st->toolbar = new AnnotationToolBar(st, nullptr);
    st->canvas = new AnnotationCanvas(st, nullptr);
    registry().insert(this, st);

    connect(st->undoStack, &QUndoStack::canUndoChanged, this, [st](bool) { st->syncUiState(); });
    connect(st->undoStack, &QUndoStack::canRedoChanged, this, [st](bool) { st->syncUiState(); });
    setProperty("currentTool", static_cast<int>(AnnotationTool::Pointer));
    st->syncUiState();
}

AnnotationController::~AnnotationController()
{
    auto it = registry().find(this);
    if (it == registry().end())
        return;
    AnnotationState *st = it.value();
    registry().erase(it);
    st->controller = nullptr;
    if (st->undoStack) {
        QObject::disconnect(st->undoStack, nullptr, this, nullptr);
        st->undoStack->clear();
    }
    if (st->canvas)
        delete st->canvas.data();
    if (st->toolbar)
        delete st->toolbar.data();
    if (st->undoStack)
        delete st->undoStack;
    st->undoStack = nullptr;
    delete st;
}

void AnnotationController::setStyleDefaults(const StyleDefaults &defaults)
{
    AnnotationState *st = stateFor(this);
    if (!st)
        return;
    if (defaults.color.isValid())
        st->defaults.color = defaults.color;
    if (defaults.solidColor.isValid())
        st->defaults.solidColor = defaults.solidColor;
    if (defaults.lineWidth > 0)
        st->defaults.lineWidth = defaults.lineWidth;
    if (defaults.fontSize > 0)
        st->defaults.fontSize = defaults.fontSize;
    if (defaults.numberDiameter > 0)
        st->defaults.numberDiameter = defaults.numberDiameter;
    if (defaults.mosaicBlock > 0)
        st->defaults.mosaicBlock = defaults.mosaicBlock;
    if (defaults.blurRadius > 0)
        st->defaults.blurRadius = defaults.blurRadius;
    st->syncUiState();
}

void AnnotationController::setSnapshot(const SelectionSnapshot &snapshot)
{
    AnnotationState *st = stateFor(this);
    if (!st)
        return;

    // Any uncommitted inline text belongs to the previous snapshot and is discarded.
    if (st->canvas && st->canvas->isInlineEditing())
        st->canvas->cancelInlineText();

    if (st->undoStack)
        st->undoStack->clear();
    st->snapshot = snapshot;
    st->objects.clear();
    st->nextId = 1;
    st->selectedId = 0;
    st->editing = false;
    st->tool = AnnotationTool::Pointer;

    if (st->canvas) {
        st->canvas->syncDocument();
        st->canvas->onStateChanged();
    }
    st->syncUiState();
}

const SelectionSnapshot &AnnotationController::snapshot() const
{
    static const SelectionSnapshot empty;
    const AnnotationState *st = stateFor(this);
    return st ? st->snapshot : empty;
}

QWidget *AnnotationController::canvasWidget() const
{
    const AnnotationState *st = stateFor(this);
    return st ? static_cast<QWidget *>(st->canvas.data()) : nullptr;
}

QWidget *AnnotationController::toolbarWidget() const
{
    const AnnotationState *st = stateFor(this);
    return st ? static_cast<QWidget *>(st->toolbar.data()) : nullptr;
}

bool AnnotationController::hasObjects() const
{
    const AnnotationState *st = stateFor(this);
    return st && !st->objects.isEmpty();
}

int AnnotationController::objectCount() const
{
    const AnnotationState *st = stateFor(this);
    return st ? st->objects.size() : 0;
}

bool AnnotationController::isEditingText() const
{
    const AnnotationState *st = stateFor(this);
    return st && (st->editing || (st->canvas && st->canvas->isInlineEditing()));
}

bool AnnotationController::canUndo() const
{
    const AnnotationState *st = stateFor(this);
    return st && st->undoStack && st->undoStack->canUndo();
}

bool AnnotationController::canRedo() const
{
    const AnnotationState *st = stateFor(this);
    return st && st->undoStack && st->undoStack->canRedo();
}

QImage AnnotationController::renderComposite() const
{
    const AnnotationState *st = stateFor(this);
    if (!st)
        return QImage();
    return Compositor::render(st->snapshot, st->objects);
}

bool AnnotationController::handleEscape()
{
    AnnotationState *st = stateFor(this);
    if (!st)
        return false;
    // 1. Cancel an in-progress text edit (uncommitted text is discarded, a re-edit is restored).
    if (st->canvas && st->canvas->isInlineEditing()) {
        st->canvas->cancelInlineText();
        return true;
    }
    if (st->editing) {
        st->editing = false;
        st->notifyEditingChanged();
        st->syncUiState();
        return true;
    }
    // 2. Leave the current drawing tool.
    if (st->tool != AnnotationTool::Pointer) {
        setTool(AnnotationTool::Pointer);
        return true;
    }
    // 3. Clear the selection.
    if (st->selectedId != 0) {
        st->clearSelection();
        return true;
    }
    // 4. Nothing left for the canvas: the host may now cancel the whole session.
    return false;
}

void AnnotationController::undo()
{
    AnnotationState *st = stateFor(this);
    if (!st || !st->undoStack)
        return;
    if (st->canvas && st->canvas->isInlineEditing()) {
        if (!st->canvas->commitInlineText())
            return;
    }
    if (st->undoStack->canUndo())
        st->undoStack->undo();
}

void AnnotationController::redo()
{
    AnnotationState *st = stateFor(this);
    if (!st || !st->undoStack)
        return;
    if (st->canvas && st->canvas->isInlineEditing()) {
        if (!st->canvas->commitInlineText())
            return;
    }
    if (st->undoStack->canRedo())
        st->undoStack->redo();
}

void AnnotationController::setTool(AnnotationTool tool)
{
    AnnotationState *st = stateFor(this);
    if (!st)
        return;
    if (st->canvas && st->canvas->isInlineEditing()) {
        // Leaving the text tool commits the current edit; an overflowing edit keeps editing active.
        if (!st->canvas->commitInlineText()) {
            st->syncUiState();
            return;
        }
        if (st->canvas && st->canvas->isInlineEditing()) {
            st->syncUiState();
            return;
        }
    }
    if (st->tool == tool) {
        st->syncUiState();
        return;
    }
    st->tool = tool;
    st->selectedId = 0; // changing tools never alters objects and never creates an undo step
    st->syncUiState();
}

} // namespace qtshot
