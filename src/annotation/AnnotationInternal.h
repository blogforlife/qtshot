#pragma once

// Internal bridge between the controller, the canvas widget and the toolbar widget.
// Not part of the contract: the outside world only sees contracts/Canvas.h.

#include "contracts/Canvas.h"
#include "annotation/AnnotationTypes.h"

#include <QHash>
#include <QPointer>
#include <QVector>

class QUndoStack;

namespace qtshot {

class AnnotationCanvas;
class AnnotationToolBar;

struct AnnotationState {
    AnnotationController *controller = nullptr;
    SelectionSnapshot snapshot;

    QVector<AnnotationObject> objects;
    int nextId = 1;
    QUndoStack *undoStack = nullptr;

    QPointer<AnnotationCanvas> canvas;
    QPointer<AnnotationToolBar> toolbar;

    StyleDefaults defaults;
    AnnotationTool tool = AnnotationTool::Pointer;
    int selectedId = 0;
    bool editing = false;

    int lastCount = 0;
    bool lastCanUndo = false;
    bool lastCanRedo = false;

    // ----- document helpers -----
    int indexOf(int id) const;
    const AnnotationObject *find(int id) const;
    AnnotationObject *findMutable(int id);
    int maxNumber() const;

    // ----- mutation helpers (implemented in AnnotationController.cpp) -----
    void applyDirectAdd(const AnnotationObject &obj);
    void applyDirectInsert(const AnnotationObject &obj, int index);
    void applyDirectRemove(int id);
    void applyDirectReplace(const AnnotationObject &obj);
    void pushAdd(const AnnotationObject &obj);
    void pushRemove(int id);
    void pushModify(const AnnotationObject &before, const AnnotationObject &after, const QString &text);
    void deleteSelected();

    // ----- UI synchronisation -----
    void syncUiState();
    void selectObject(int id);
    void clearSelection();
    void notifyEditingChanged();
    void notifyAction(OutputAction action);
    void notifyNotice(const QString &message);
};

AnnotationState *stateFor(const AnnotationController *controller);

} // namespace qtshot
