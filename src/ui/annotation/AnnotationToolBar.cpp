#include "ui/annotation/AnnotationToolBar.h"

#include "annotation/AnnotationText.h"
#include "ui/annotation/AnnotationCanvas.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QStyle>
#include <QToolButton>
#include <QUndoStack>

namespace qtshot {
namespace {

enum class Glyph { Pointer, Rect, Ellipse, Arrow, Text, Number, Mosaic, Blur, Solid };

QPixmap paintGlyph(Glyph glyph, const QColor &ink)
{
    constexpr int px = 36; // 18 logical px at devicePixelRatio 2
    QPixmap pm(px, px);
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(2.0);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(0.5, 0.5); // draw in 36-unit space
    QPen pen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    switch (glyph) {
    case Glyph::Pointer: {
        QPainterPath path;
        path.moveTo(9, 4);
        path.lineTo(9, 27);
        path.lineTo(14.5, 21.5);
        path.lineTo(18.5, 30.5);
        path.lineTo(22, 29);
        path.lineTo(18, 20);
        path.lineTo(26, 20);
        path.closeSubpath();
        p.setBrush(ink);
        p.drawPath(path);
        break;
    }
    case Glyph::Rect:
        p.drawRoundedRect(QRectF(5.5, 8.5, 25, 19), 2, 2);
        break;
    case Glyph::Ellipse:
        p.drawEllipse(QRectF(5.5, 8.5, 25, 19));
        break;
    case Glyph::Arrow: {
        const QPointF a(6, 30), b(30, 6);
        p.drawLine(a, b);
        const QPointF d = b - a;
        const qreal len = std::hypot(d.x(), d.y());
        const QPointF u = d / len;
        const QPointF n(-u.y(), u.x());
        p.setPen(QPen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(b, b - u * 12 + n * 6.5);
        p.drawLine(b, b - u * 12 - n * 6.5);
        break;
    }
    case Glyph::Text: {
        QFont f;
        f.setPixelSize(26);
        f.setBold(true);
        p.setFont(f);
        p.setPen(ink);
        p.drawText(QRectF(0, 0, 36, 36), Qt::AlignCenter, QStringLiteral("T"));
        break;
    }
    case Glyph::Number: {
        p.setBrush(ink);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(4, 4, 28, 28));
        p.setPen(Qt::white);
        QFont f;
        f.setPixelSize(22);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(4, 3, 28, 28), Qt::AlignCenter, QStringLiteral("1"));
        break;
    }
    case Glyph::Mosaic: {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawRect(QRectF(6, 6, 11, 11));
        p.drawRect(QRectF(19, 19, 11, 11));
        p.setBrush(QColor(ink.red(), ink.green(), ink.blue(), 110));
        p.drawRect(QRectF(19, 6, 11, 11));
        p.drawRect(QRectF(6, 19, 11, 11));
        break;
    }
    case Glyph::Blur: {
        QRadialGradient g(QPointF(18, 18), 13);
        g.setColorAt(0.0, QColor(ink.red(), ink.green(), ink.blue(), 230));
        g.setColorAt(0.6, QColor(ink.red(), ink.green(), ink.blue(), 90));
        g.setColorAt(1.0, QColor(ink.red(), ink.green(), ink.blue(), 0));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawEllipse(QRectF(5, 5, 26, 26));
        p.setBrush(Qt::NoBrush);
        QPen dashed(ink, 1.8, Qt::DashLine);
        p.setPen(dashed);
        p.drawEllipse(QRectF(5, 5, 26, 26));
        break;
    }
    case Glyph::Solid: {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawRoundedRect(QRectF(6, 6, 24, 24), 3, 3);
        p.setPen(QPen(Qt::white, 2.0));
        p.drawLine(QPointF(11, 25), QPointF(25, 11));
        break;
    }
    }
    p.end();
    return pm;
}

QToolButton *createBaseButton(const QString &name, const QString &tooltip)
{
    auto *button = new QToolButton;
    button->setObjectName(name);
    button->setToolTip(tooltip);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

} // namespace

QVector<QColor> AnnotationToolBar::annotationPalette()
{
    return {
        QColor(255, 59, 48),   // 红
        QColor(255, 149, 0),   // 橙
        QColor(255, 204, 0),   // 黄
        QColor(52, 199, 89),   // 绿
        QColor(0, 122, 255),   // 蓝
        QColor(0, 0, 0),       // 黑
    };
}

QVector<QColor> AnnotationToolBar::solidPalette()
{
    return {
        QColor(0, 0, 0),       // 黑
        QColor(72, 72, 74),    // 深灰
        QColor(255, 255, 255), // 白
        QColor(255, 59, 48),   // 红
        QColor(255, 149, 0),   // 橙
        QColor(255, 204, 0),   // 黄
        QColor(52, 199, 89),   // 绿
        QColor(0, 122, 255),   // 蓝
    };
}

AnnotationToolBar::AnnotationToolBar(AnnotationState *state, QWidget *parent)
    : QWidget(parent)
    , m_state(state)
    , m_palette(annotationPalette())
{
    setObjectName(QStringLiteral("qtshotAnnotationToolbar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFocusPolicy(Qt::NoFocus);
    setStyleSheet(QStringLiteral(
        "QWidget#qtshotAnnotationToolbar { background-color: #f8f9fb; border: 1px solid #c3c9d4; border-radius: 8px; }"
        "QToolButton { border: 1px solid transparent; border-radius: 5px; background: transparent; padding: 1px; }"
        "QToolButton:hover { background-color: #e6eaf1; }"
        "QToolButton:pressed { background-color: #d5dce8; }"
        "QToolButton:checked { background-color: #d6e6ff; border: 1px solid #2f7cf6; }"
        "QToolButton:disabled { background: transparent; }"
        "QToolButton#solidColorButton { border: 1px solid #9aa3b2; }"
        "QComboBox { border: 1px solid #c3c9d4; border-radius: 4px; background: #ffffff; padding: 1px 2px; }"
        "QComboBox:disabled { color: #a0a6b2; background: #eef0f4; }"
        "QFrame#toolbarSeparator { color: #d5d9e1; }"));

    auto *layout = new QHBoxLayout(this);
    // Compact enough to fit a 1024x768 screen together with the overlay margins.
    layout->setContentsMargins(4, 3, 4, 3);
    layout->setSpacing(1);

    m_toolGroup = new QButtonGroup(this);
    m_toolGroup->setExclusive(true);

    const QString ink = QStringLiteral("#2b3440");
    struct ToolDef {
        AnnotationTool tool;
        const char *name;
        const char *tooltip;
        Glyph glyph;
    };
    const ToolDef tools[] = {
        { AnnotationTool::Pointer, "toolPointer", "指针：选择、移动、调整大小（双击文本可再编辑）", Glyph::Pointer },
        { AnnotationTool::Rect, "toolRect", "矩形框（按住 Shift 画正方形）", Glyph::Rect },
        { AnnotationTool::Ellipse, "toolEllipse", "椭圆框（按住 Shift 画正圆）", Glyph::Ellipse },
        { AnnotationTool::Arrow, "toolArrow", "直线箭头（按住 Shift 吸附 15°）", Glyph::Arrow },
        { AnnotationTool::Text, "toolText", "文本（Enter 提交，Shift+Enter 换行，Esc 取消）", Glyph::Text },
        { AnnotationTool::Number, "toolNumber", "序号（自动递增，从 1 开始）", Glyph::Number },
        { AnnotationTool::Mosaic, "toolMosaic", "矩形遮挡 · 马赛克（从原图取样）", Glyph::Mosaic },
        { AnnotationTool::Blur, "toolBlur", "矩形遮挡 · 模糊（从原图取样）", Glyph::Blur },
        { AnnotationTool::Solid, "toolSolid", "矩形遮挡 · 纯色不透明", Glyph::Solid },
    };
    for (const ToolDef &def : tools) {
        QToolButton *button = createBaseButton(QString::fromLatin1(def.name), QString::fromUtf8(def.tooltip));
        button->setCheckable(true);
        button->setIcon(QIcon(paintGlyph(def.glyph, QColor(ink))));
        button->setIconSize(QSize(18, 18));
        button->setFixedSize(28, 28);
        layout->addWidget(button);
        m_toolGroup->addButton(button);
        m_toolButtons.insert(static_cast<int>(def.tool), button);
        const AnnotationTool tool = def.tool;
        connect(button, &QToolButton::clicked, this, [this, tool]() {
            if (m_state && m_state->controller)
                m_state->controller->setTool(tool);
        });
    }

    auto addSeparator = [this, layout]() {
        auto *line = new QFrame;
        line->setObjectName(QStringLiteral("toolbarSeparator"));
        line->setFrameShape(QFrame::VLine);
        line->setFrameShadow(QFrame::Plain);
        line->setFixedWidth(5);
        layout->addSpacing(1);
        layout->addWidget(line);
        layout->addSpacing(1);
    };
    addSeparator();

    // Six stroke / text colours.
    for (int i = 0; i < m_palette.size(); ++i) {
        const QColor color = m_palette.at(i);
        QToolButton *sw = createBaseButton(QStringLiteral("color%1").arg(i),
                                           QStringLiteral("标注颜色：%1").arg(color.name(QColor::HexRgb)));
        sw->setCheckable(true);
        sw->setAutoExclusive(false);
        sw->setFixedSize(22, 24);
        sw->setIcon(colorIcon(color));
        sw->setIconSize(QSize(14, 14));
        layout->addWidget(sw);
        m_swatches.append(sw);
        connect(sw, &QToolButton::clicked, this, [this, color]() { applyColor(color); });
    }

    // Solid occlusion colour (cycles through the solid palette; only affects Kind::Solid).
    m_solidButton = createBaseButton(QStringLiteral("solidColorButton"), QStringLiteral("纯色遮挡颜色"));
    m_solidButton->setFixedSize(24, 24);
    m_solidButton->setIconSize(QSize(16, 16));
    layout->addSpacing(1);
    layout->addWidget(m_solidButton);
    connect(m_solidButton, &QToolButton::clicked, this, [this]() {
        if (!m_state)
            return;
        const AnnotationObject *sel = m_state->find(m_state->selectedId);
        const QColor current = (sel && sel->kind == AnnotationObject::Kind::Solid) ? sel->color : m_state->defaults.solidColor;
        const QVector<QColor> palette = solidPalette();
        int index = -1;
        for (int i = 0; i < palette.size(); ++i) {
            if (palette.at(i).rgb() == current.rgb()) {
                index = i;
                break;
            }
        }
        const QColor next = palette.at((index + 1) % palette.size());
        applySolidColor(next);
    });

    // Line width / font size / number diameter.
    auto makeCombo = [this, layout](const QString &name, const QString &tooltip, const QList<int> &values) {
        auto *combo = new QComboBox;
        combo->setObjectName(name);
        combo->setToolTip(tooltip);
        combo->setFocusPolicy(Qt::NoFocus);
        combo->setFixedHeight(24);
        for (int v : values) {
            combo->addItem(QString::number(v), v);
            combo->setItemData(combo->count() - 1, Qt::AlignCenter, Qt::TextAlignmentRole);
        }
        combo->setFixedWidth(44);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(2);
        layout->addWidget(combo);
        return combo;
    };
    m_lineCombo = makeCombo(QStringLiteral("lineWidthCombo"), QStringLiteral("线宽（2 / 4 / 6 像素）"),
                            { 2, 4, 6 });
    m_fontCombo = makeCombo(QStringLiteral("fontSizeCombo"), QStringLiteral("字号（16 / 22 / 28 像素）"),
                            { 16, 22, 28 });
    m_diameterCombo = makeCombo(QStringLiteral("numberDiameterCombo"),
                                QStringLiteral("序号直径（24 / 28 / 32 像素）"), { 24, 28, 32 });

    connect(m_lineCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncing || index < 0)
            return;
        applyLineWidth(m_lineCombo->itemData(index).toInt());
    });
    connect(m_fontCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncing || index < 0)
            return;
        applyFontSize(m_fontCombo->itemData(index).toInt());
    });
    connect(m_diameterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncing || index < 0)
            return;
        applyNumberDiameter(m_diameterCombo->itemData(index).toInt());
    });

    addSeparator();

    m_undoButton = makeActionButton(QStringLiteral("撤销"), QStringLiteral("actionUndo"), QStringLiteral("撤销上一步（Ctrl+Z 由宿主转发）"));
    m_redoButton = makeActionButton(QStringLiteral("重做"), QStringLiteral("actionRedo"), QStringLiteral("重做（Ctrl+Y 由宿主转发）"));
    layout->addWidget(m_undoButton);
    layout->addWidget(m_redoButton);
    connect(m_undoButton, &QToolButton::clicked, this, [this]() { triggerAction(OutputAction::Undo); });
    connect(m_redoButton, &QToolButton::clicked, this, [this]() { triggerAction(OutputAction::Redo); });

    addSeparator();

    struct ActionDef {
        OutputAction action;
        const char *text;
        const char *name;
        const char *tooltip;
    };
    const ActionDef actions[] = {
        { OutputAction::Copy, "复制", "actionCopy", "复制到剪贴板（含标注与遮挡）" },
        { OutputAction::Save, "保存", "actionSave", "另存为 PNG 或 JPEG" },
        { OutputAction::QuickSave, "快存", "actionQuickSave", "快速保存到快速保存目录" },
        { OutputAction::Pin, "贴图", "actionPin", "贴到屏幕上（图钉）" },
        { OutputAction::Cancel, "取消", "actionCancel", "取消本次截图（Esc）" },
    };
    for (const ActionDef &def : actions) {
        QToolButton *button = makeActionButton(QString::fromUtf8(def.text), QString::fromLatin1(def.name),
                                               QString::fromUtf8(def.tooltip));
        layout->addWidget(button);
        if (def.action == OutputAction::Copy) m_copyButton = button;
        if (def.action == OutputAction::Save) m_saveButton = button;
        if (def.action == OutputAction::QuickSave) m_quickSaveButton = button;
        if (def.action == OutputAction::Pin) m_pinButton = button;
        if (def.action == OutputAction::Cancel) m_cancelButton = button;
        const OutputAction action = def.action;
        connect(button, &QToolButton::clicked, this, [this, action]() { triggerAction(action); });
    }

    syncFromState();
}

QToolButton *AnnotationToolBar::makeToolButton(AnnotationTool tool, const QString &name, const QString &tooltip)
{
    QToolButton *button = createBaseButton(name, tooltip);
    button->setCheckable(true);
    button->setFixedSize(28, 28);
    m_toolGroup->addButton(button);
    m_toolButtons.insert(static_cast<int>(tool), button);
    return button;
}

QToolButton *AnnotationToolBar::makeActionButton(const QString &text, const QString &name, const QString &tooltip)
{
    QToolButton *button = createBaseButton(name, tooltip);
    button->setText(text);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setFixedHeight(28);
    button->setMinimumWidth(34);
    QFont f = button->font();
    f.setPixelSize(12);
    button->setFont(f);
    return button;
}

QIcon AnnotationToolBar::colorIcon(const QColor &color, int size) const
{
    QPixmap pm(size * 2, size * 2);
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(2.0);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(90, 98, 112), 1.0));
    QColor fill = color;
    if (fill == QColor(255, 255, 255))
        fill = QColor(250, 250, 250);
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(0.6, 0.6, size - 1.2, size - 1.2), 2.5, 2.5);
    p.end();
    return QIcon(pm);
}

QIcon AnnotationToolBar::solidIcon(const QColor &color) const
{
    const int size = 16;
    QPixmap pm(size * 2, size * 2);
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(2.0);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(90, 98, 112), 1.0));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(0.6, 0.6, size - 1.2, size - 1.2), 2.5, 2.5);
    p.end();
    return QIcon(pm);
}

void AnnotationToolBar::applyColor(const QColor &color)
{
    if (!m_state)
        return;
    if (m_state->editing) {
        // Style controls are locked while a text is being edited (even programmatic clicks).
        m_state->syncUiState();
        return;
    }
    if (AnnotationObject *sel = m_state->findMutable(m_state->selectedId)) {
        if (!sel->isOcclusion() && sel->color != color) {
            const AnnotationObject before = *sel;
            AnnotationObject after = before;
            after.color = color;
            m_state->pushModify(before, after, QStringLiteral("修改标注颜色"));
        }
        return;
    }
    if (m_state->defaults.color != color) {
        m_state->defaults.color = color;
        m_state->syncUiState();
    }
}

void AnnotationToolBar::applySolidColor(const QColor &color)
{
    if (!m_state)
        return;
    if (m_state->editing) {
        m_state->syncUiState();
        return;
    }
    if (AnnotationObject *sel = m_state->findMutable(m_state->selectedId)) {
        if (sel->kind == AnnotationObject::Kind::Solid && sel->color != color) {
            const AnnotationObject before = *sel;
            AnnotationObject after = before;
            after.color = color;
            m_state->pushModify(before, after, QStringLiteral("修改遮挡颜色"));
        }
        return;
    }
    if (m_state->defaults.solidColor != color) {
        m_state->defaults.solidColor = color;
        m_state->syncUiState();
    }
}

void AnnotationToolBar::applyLineWidth(int value)
{
    if (!m_state)
        return;
    if (m_state->editing) {
        m_state->syncUiState();
        return;
    }
    if (AnnotationObject *sel = m_state->findMutable(m_state->selectedId)) {
        const bool strokeKind = sel->kind == AnnotationObject::Kind::Rect || sel->kind == AnnotationObject::Kind::Ellipse
                                || sel->kind == AnnotationObject::Kind::Arrow;
        if (strokeKind && sel->lineWidth != value) {
            const AnnotationObject before = *sel;
            AnnotationObject after = before;
            after.lineWidth = value;
            m_state->pushModify(before, after, QStringLiteral("修改线宽"));
        }
        return;
    }
    if (m_state->defaults.lineWidth != value) {
        m_state->defaults.lineWidth = value;
        m_state->syncUiState();
    }
}

void AnnotationToolBar::applyFontSize(int value)
{
    if (!m_state)
        return;
    if (m_state->editing) {
        m_state->syncUiState();
        return;
    }
    if (AnnotationObject *sel = m_state->findMutable(m_state->selectedId)) {
        if (sel->kind == AnnotationObject::Kind::Text && sel->fontSize != value) {
            const qreal wrap = sel->textWrapWidth > 0.0 ? sel->textWrapWidth
                                                        : qMax<qreal>(24.0, sel->rect.width());
            const QSizeF size = AnnotationText::measure(sel->text, value, wrap);
            const QRectF candidate(sel->rect.topLeft(), size);
            if (candidate.right() > m_state->snapshot.logicalSize.width() + 0.01
                || candidate.bottom() > m_state->snapshot.logicalSize.height() + 0.01) {
                m_state->notifyNotice(QStringLiteral("放大字号后文本会超出选区范围，已保持原有字号。"));
                m_state->syncUiState();
                return;
            }
            const AnnotationObject before = *sel;
            AnnotationObject after = before;
            after.fontSize = value;
            after.rect = candidate;
            m_state->pushModify(before, after, QStringLiteral("修改字号"));
        }
        return;
    }
    if (m_state->defaults.fontSize != value) {
        m_state->defaults.fontSize = value;
        m_state->syncUiState();
    }
}

void AnnotationToolBar::applyNumberDiameter(int value)
{
    if (!m_state)
        return;
    if (m_state->editing) {
        m_state->syncUiState();
        return;
    }
    if (AnnotationObject *sel = m_state->findMutable(m_state->selectedId)) {
        if (sel->kind == AnnotationObject::Kind::Number && sel->numberDiameter != value) {
            const QSizeF logical = m_state->snapshot.logicalSize;
            const QPointF center = sel->rect.center();
            QPointF topLeft(center.x() - value / 2.0, center.y() - value / 2.0);
            topLeft.setX(qBound<qreal>(0.0, topLeft.x(), qMax<qreal>(0.0, logical.width() - value)));
            topLeft.setY(qBound<qreal>(0.0, topLeft.y(), qMax<qreal>(0.0, logical.height() - value)));
            const AnnotationObject before = *sel;
            AnnotationObject after = before;
            after.numberDiameter = value;
            after.rect = QRectF(topLeft, QSizeF(value, value));
            m_state->pushModify(before, after, QStringLiteral("修改序号大小"));
        }
        return;
    }
    if (m_state->defaults.numberDiameter != value) {
        m_state->defaults.numberDiameter = value;
        m_state->syncUiState();
    }
}

void AnnotationToolBar::triggerAction(OutputAction action)
{
    if (!m_state || !m_state->controller)
        return;
    if (action == OutputAction::Undo) {
        if (m_state->canvas && m_state->canvas->isInlineEditing() && !m_state->canvas->commitInlineText())
            return;
        m_state->controller->undo();
        return;
    }
    if (action == OutputAction::Redo) {
        if (m_state->canvas && m_state->canvas->isInlineEditing() && !m_state->canvas->commitInlineText())
            return;
        m_state->controller->redo();
        return;
    }
    if (action == OutputAction::Cancel) {
        if (m_state->canvas && m_state->canvas->isInlineEditing())
            m_state->canvas->cancelInlineText();
        m_state->notifyAction(action);
        return;
    }
    if (m_state->canvas && m_state->canvas->isInlineEditing()) {
        if (!m_state->canvas->commitInlineText())
            return;
        if (m_state->canvas->isInlineEditing())
            return;
    }
    m_state->notifyAction(action);
}

void AnnotationToolBar::syncFromState()
{
    if (!m_state)
        return;
    m_syncing = true;
    const AnnotationObject *sel = m_state->find(m_state->selectedId);
    const bool editing = m_state->editing;
    const AnnotationTool tool = m_state->tool;

    for (auto it = m_toolButtons.constBegin(); it != m_toolButtons.constEnd(); ++it)
        it.value()->setChecked(it.key() == static_cast<int>(tool));

    const bool selOcclusion = sel && sel->isOcclusion();
    const bool selSolid = sel && sel->kind == AnnotationObject::Kind::Solid;
    const bool selText = sel && sel->kind == AnnotationObject::Kind::Text;
    const bool selNumber = sel && sel->kind == AnnotationObject::Kind::Number;
    const bool selStroke = sel && (sel->kind == AnnotationObject::Kind::Rect || sel->kind == AnnotationObject::Kind::Ellipse
                                   || sel->kind == AnnotationObject::Kind::Arrow);

    const QColor activeColor = (sel && !selOcclusion) ? sel->color : m_state->defaults.color;
    for (int i = 0; i < m_swatches.size(); ++i)
        m_swatches.at(i)->setChecked(m_palette.at(i).rgb() == activeColor.rgb());
    const bool swatchesEnabled = !editing && (sel ? !selOcclusion : !AnnotationObject::isOcclusionTool(tool));
    for (QToolButton *sw : std::as_const(m_swatches))
        sw->setEnabled(swatchesEnabled);

    const QColor solidColor = selSolid ? sel->color : m_state->defaults.solidColor;
    m_solidButton->setIcon(solidIcon(solidColor));
    m_solidButton->setToolTip(QStringLiteral("纯色遮挡颜色：%1（%2，点击切换）").arg(solidColor.name(QColor::HexRgb), solidColor.name()));
    const bool solidEnabled = !editing && (sel ? selSolid : tool == AnnotationTool::Solid);
    m_solidButton->setEnabled(solidEnabled);

    const bool lineEnabled = !editing && (sel ? selStroke : true);
    m_lineCombo->setEnabled(lineEnabled);
    const int lineValue = selStroke ? sel->lineWidth : m_state->defaults.lineWidth;
    {
        QSignalBlocker blocker(m_lineCombo);
        const int idx = m_lineCombo->findData(lineValue);
        m_lineCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    const bool fontEnabled = !editing && (sel ? selText : true);
    m_fontCombo->setEnabled(fontEnabled);
    const int fontValue = selText ? sel->fontSize : m_state->defaults.fontSize;
    {
        QSignalBlocker blocker(m_fontCombo);
        const int idx = m_fontCombo->findData(fontValue);
        m_fontCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    const bool diameterEnabled = !editing && (sel ? selNumber : true);
    m_diameterCombo->setEnabled(diameterEnabled);
    const int diameterValue = selNumber ? sel->numberDiameter : m_state->defaults.numberDiameter;
    {
        QSignalBlocker blocker(m_diameterCombo);
        const int idx = m_diameterCombo->findData(diameterValue);
        m_diameterCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }

    m_undoButton->setEnabled(m_state->undoStack && m_state->undoStack->canUndo());
    m_redoButton->setEnabled(m_state->undoStack && m_state->undoStack->canRedo());
    m_copyButton->setEnabled(true);
    m_saveButton->setEnabled(true);
    m_quickSaveButton->setEnabled(true);
    m_pinButton->setEnabled(true);
    m_cancelButton->setEnabled(true);
    m_syncing = false;
}

} // namespace qtshot
