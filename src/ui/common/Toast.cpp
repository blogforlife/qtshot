#include "ui/common/Toast.h"

#include <QFontMetrics>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

namespace qtshot::ui {

namespace {

constexpr int kPadH = 14;
constexpr int kPadV = 10;
constexpr int kIconSize = 20;
constexpr int kIconGap = 10;
constexpr int kMinHeight = 42;
constexpr int kMinTextWidth = 40;
constexpr int kMinWidth = 140;
constexpr int kMaxWidth = 620;
constexpr int kTopMargin = 24;

QColor backgroundFor(Toast::Level level)
{
    switch (level) {
    case Toast::Level::Success:
        return QColor(22, 94, 62, 244);
    case Toast::Level::Error:
        return QColor(128, 30, 34, 248);
    case Toast::Level::Info:
        break;
    }
    return QColor(30, 33, 40, 240);
}

QColor accentFor(Toast::Level level)
{
    switch (level) {
    case Toast::Level::Success:
        return QColor(72, 209, 138);
    case Toast::Level::Error:
        return QColor(255, 138, 128);
    case Toast::Level::Info:
        break;
    }
    return QColor(122, 178, 255);
}

QColor borderFor(Toast::Level level)
{
    switch (level) {
    case Toast::Level::Success:
        return QColor(90, 220, 155, 150);
    case Toast::Level::Error:
        return QColor(255, 150, 140, 170);
    case Toast::Level::Info:
        break;
    }
    return QColor(255, 255, 255, 46);
}

} // namespace

Toast::Toast(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("qtshotToast"));
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setAccessibleName(QStringLiteral("QtShot 提示"));
    setVisible(false);

    m_label = new QLabel(this);
    m_label->setObjectName(QStringLiteral("qtshotToastLabel"));
    m_label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_label->setTextFormat(Qt::PlainText);
    m_label->setWordWrap(true);
    m_label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    QPalette pal = m_label->palette();
    pal.setColor(QPalette::WindowText, QColor(248, 249, 251));
    m_label->setPalette(pal);
    m_label->setStyleSheet(QStringLiteral("background: transparent; color: #F8F9FB;"));

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &Toast::hideToast);
}

Toast::~Toast() = default;

void Toast::showMessage(const QString &text, Level level, int timeoutMs)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        hideToast();
        return;
    }
    m_text = trimmed;
    m_level = level;
    m_label->setText(m_text);
    setAccessibleDescription(m_text);
    relayout();
    reposition();
    show();
    raise();
    if (timeoutMs > 0)
        m_timer->start(timeoutMs);
    else
        m_timer->stop();
}

void Toast::hideToast()
{
    m_timer->stop();
    hide();
}

void Toast::reposition()
{
    if (!parentWidget())
        return;
    const int pw = parentWidget()->width();
    const int x = qMax(8, (pw - width()) / 2);
    move(x, kTopMargin);
}

QString Toast::text() const
{
    return m_text;
}

Toast::Level Toast::level() const
{
    return m_level;
}

bool Toast::isError() const
{
    return m_level == Level::Error;
}

QSize Toast::sizeHint() const
{
    return size();
}

QSize Toast::minimumSizeHint() const
{
    return QSize(kMinWidth, kMinHeight);
}

void Toast::relayout()
{
    const int parentW = parentWidget() ? parentWidget()->width() : 1024;
    const int maxToastW = qBound(kMinWidth, int(parentW * 0.72), kMaxWidth);
    const int maxTextW = qMax(kMinTextWidth, maxToastW - 2 * kPadH - kIconSize - kIconGap);

    const QFontMetrics fm(m_label->font());
    const QRect measured = fm.boundingRect(QRect(0, 0, maxTextW, 100000),
                                           Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop,
                                           m_text);
    const int textW = qBound(kMinTextWidth, measured.width() + 2, maxTextW);
    m_label->setFixedWidth(textW);
    m_label->setFixedHeight(m_label->heightForWidth(textW) > 0
                                    ? m_label->heightForWidth(textW)
                                    : measured.height());
    const int textH = m_label->height();
    const int w = kPadH * 2 + kIconSize + kIconGap + textW;
    const int h = qMax(kMinHeight, textH + 2 * kPadV);
    m_label->setGeometry(kPadH + kIconSize + kIconGap, (h - textH) / 2, textW, textH);
    setFixedSize(w, h);
}

void Toast::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath path;
    path.addRoundedRect(box, 9.0, 9.0);
    p.fillPath(path, backgroundFor(m_level));
    p.setPen(QPen(borderFor(m_level), 1.0));
    p.drawPath(path);

    // Vector level icon (no bitmap assets).
    const QPointF center(kPadH + kIconSize / 2.0, height() / 2.0);
    const qreal radius = kIconSize / 2.0;
    const QColor accent = accentFor(m_level);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(center, radius, radius);
    p.setPen(QPen(QColor(18, 22, 28), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (m_level == Level::Success) {
        const QPolygonF tick({
            center + QPointF(-4.6, 0.2),
            center + QPointF(-1.2, 3.6),
            center + QPointF(4.8, -3.4),
        });
        p.drawPolyline(tick);
    } else if (m_level == Level::Error) {
        p.drawLine(center + QPointF(0.0, -4.6), center + QPointF(0.0, 0.6));
        p.setBrush(QColor(18, 22, 28));
        p.drawEllipse(center + QPointF(0.0, 3.8), 1.05, 1.05);
    } else {
        p.drawLine(center + QPointF(0.0, -3.8), center + QPointF(0.0, 1.0));
        p.setBrush(QColor(18, 22, 28));
        p.drawEllipse(center + QPointF(0.0, 4.0), 1.05, 1.05);
    }
}

} // namespace qtshot::ui
