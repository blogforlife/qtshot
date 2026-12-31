#pragma once

// Shared text layout used by the preview, the final compositor and overflow checks.
// Uses QTextLayout (HarfBuzz shaping, CJK line breaking with WrapAtWordBoundaryOrAnywhere)
// so the preview, the editor and the export agree on wrapping. Editing itself is done in
// a real QTextEdit overlay (see AnnotationCanvas) which handles QInputMethodEvent.

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QPointF>
#include <QSizeF>
#include <QString>

#include <memory>
#include <vector>

class QTextLayout;

namespace qtshot {

class AnnotationText {
public:
    AnnotationText(const QString &text, int pixelSize, qreal wrapWidth);
    ~AnnotationText();
    AnnotationText(const AnnotationText &) = delete;
    AnnotationText &operator=(const AnnotationText &) = delete;

    QSizeF size() const { return m_size; }
    qreal wrapWidth() const { return m_wrapWidth; }
    int pixelSize() const { return m_pixelSize; }

    void paint(QPainter &painter, const QPointF &topLeft, const QColor &color, bool halo = true) const;

    static QFont fontForSize(int pixelSize);
    static QSizeF measure(const QString &text, int pixelSize, qreal wrapWidth);

private:
    struct Paragraph {
        std::unique_ptr<QTextLayout> layout;
        QPointF offset;
    };

    std::vector<Paragraph> m_paragraphs;
    QSizeF m_size;
    qreal m_wrapWidth = 100.0;
    int m_pixelSize = 22;
    QFont m_font;
};

} // namespace qtshot
