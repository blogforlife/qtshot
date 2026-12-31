#include "AnnotationText.h"

#include <QFontMetricsF>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>

namespace qtshot {

QFont AnnotationText::fontForSize(int pixelSize)
{
    QFont font;
    font.setFamilies(QStringList() << QStringLiteral("Microsoft YaHei UI") << QStringLiteral("Microsoft YaHei")
                                   << QStringLiteral("Segoe UI") << QStringLiteral("SimSun")
                                   << QStringLiteral("Arial"));
    font.setPixelSize(std::max(1, pixelSize));
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setKerning(true);
    return font;
}

AnnotationText::AnnotationText(const QString &text, int pixelSize, qreal wrapWidth)
    : m_wrapWidth(std::max(1.0, wrapWidth))
    , m_pixelSize(std::max(1, pixelSize))
    , m_font(fontForSize(std::max(1, pixelSize)))
{
    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    const QFontMetricsF metrics(m_font);
    const qreal emptyParaHeight = std::max(1.0, metrics.lineSpacing());

    qreal y = 0.0;
    qreal widest = 0.0;

    for (const QString &paragraphText : paragraphs) {
        auto layout = std::make_unique<QTextLayout>(paragraphText, m_font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        option.setAlignment(Qt::AlignLeft);
        option.setTabStopDistance(std::max(8.0, static_cast<qreal>(m_pixelSize) * 2.0));
        layout->setTextOption(option);

        layout->beginLayout();
        qreal lineTop = 0.0;
        while (true) {
            QTextLine line = layout->createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(m_wrapWidth);
            // Qt 6.8 keeps every manually created line at y=0 until it is positioned
            // explicitly; without this the measured height of wrapped text collapses
            // to a single line and overflow checks / hit testing break.
            line.setPosition(QPointF(0.0, lineTop));
            lineTop += line.height();
        }
        layout->endLayout();

        qreal paragraphHeight = 0.0;
        qreal paragraphWidth = 0.0;
        for (int i = 0; i < layout->lineCount(); ++i) {
            const QTextLine line = layout->lineAt(i);
            paragraphHeight = std::max(paragraphHeight, line.y() + line.height());
            paragraphWidth = std::max(paragraphWidth, line.naturalTextWidth());
        }
        if (layout->lineCount() == 0 || paragraphHeight <= 0.0)
            paragraphHeight = emptyParaHeight;

        m_paragraphs.push_back(Paragraph{ std::move(layout), QPointF(0.0, y) });
        y += paragraphHeight;
        widest = std::max(widest, std::min(paragraphWidth, m_wrapWidth));
    }

    if (m_paragraphs.empty())
        y = emptyParaHeight;
    m_size = QSizeF(widest, y);
}

AnnotationText::~AnnotationText() = default;

void AnnotationText::paint(QPainter &painter, const QPointF &topLeft, const QColor &color, bool halo) const
{
    painter.save();
    if (halo) {
        const qreal d = std::max(1.0, m_pixelSize * 0.085);
        const QPointF offsets[4] = { QPointF(-d, 0.0), QPointF(d, 0.0), QPointF(0.0, -d), QPointF(0.0, d) };
        painter.setPen(QColor(255, 255, 255, 200));
        for (const Paragraph &paragraph : m_paragraphs) {
            for (const QPointF &offset : offsets)
                paragraph.layout->draw(&painter, topLeft + paragraph.offset + offset);
        }
    }
    painter.setPen(color.isValid() ? color : QColor(255, 59, 48));
    for (const Paragraph &paragraph : m_paragraphs)
        paragraph.layout->draw(&painter, topLeft + paragraph.offset);
    painter.restore();
}

QSizeF AnnotationText::measure(const QString &text, int pixelSize, qreal wrapWidth)
{
    AnnotationText layout(text, pixelSize, wrapWidth);
    return layout.size();
}

} // namespace qtshot
