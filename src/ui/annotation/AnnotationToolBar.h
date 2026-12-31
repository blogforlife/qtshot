#pragma once

// Compact annotation toolbar. Created without a parent; the host reparents, positions and
// shows/hides it. It owns tool switching and every style control.

#include "annotation/AnnotationInternal.h"

#include <QColor>
#include <QHash>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QComboBox;
class QToolButton;

namespace qtshot {

class AnnotationToolBar : public QWidget {
public:
    explicit AnnotationToolBar(AnnotationState *state, QWidget *parent = nullptr);

    // Re-reads tool / selection / undo state from AnnotationState (no signals emitted back).
    void syncFromState();

    static QVector<QColor> annotationPalette();
    static QVector<QColor> solidPalette();

private:
    QToolButton *makeToolButton(AnnotationTool tool, const QString &name, const QString &tooltip);
    QToolButton *makeActionButton(const QString &text, const QString &name, const QString &tooltip);
    QIcon colorIcon(const QColor &color, int size = 14) const;
    QIcon solidIcon(const QColor &color) const;

    void applyColor(const QColor &color);
    void applySolidColor(const QColor &color);
    void applyLineWidth(int value);
    void applyFontSize(int value);
    void applyNumberDiameter(int value);
    void triggerAction(OutputAction action);

    AnnotationState *m_state = nullptr;
    bool m_syncing = false;

    QHash<int, QToolButton *> m_toolButtons;
    QButtonGroup *m_toolGroup = nullptr;

    QVector<QToolButton *> m_swatches;
    QVector<QColor> m_palette;
    QToolButton *m_solidButton = nullptr;

    QComboBox *m_lineCombo = nullptr;
    QComboBox *m_fontCombo = nullptr;
    QComboBox *m_diameterCombo = nullptr;

    QToolButton *m_undoButton = nullptr;
    QToolButton *m_redoButton = nullptr;
    QToolButton *m_copyButton = nullptr;
    QToolButton *m_saveButton = nullptr;
    QToolButton *m_quickSaveButton = nullptr;
    QToolButton *m_pinButton = nullptr;
    QToolButton *m_cancelButton = nullptr;
};

} // namespace qtshot
