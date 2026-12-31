#pragma once

// Non-blocking in-overlay toast owned by Agent B (src/ui/common).
// It is a plain child widget: never takes focus, never accepts mouse input and never
// appears in screenshots (it lives above the dim mask, not in the annotation output).

#include <QWidget>

class QLabel;
class QTimer;

namespace qtshot::ui {

class Toast : public QWidget {
    Q_OBJECT
public:
    enum class Level {
        Info,
        Success,
        Error,
    };

    explicit Toast(QWidget *parent = nullptr);
    ~Toast() override;

    // timeoutMs > 0 auto-hides (default 3000 ms); 0 keeps the toast visible until replaced,
    // explicitly hidden, or the parent overlay is destroyed.
    void showMessage(const QString &text, Level level = Level::Info, int timeoutMs = 3000);
    void hideToast();
    void reposition();

    QString text() const;
    Level level() const;
    bool isError() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void relayout();

    QLabel *m_label = nullptr;
    QTimer *m_timer = nullptr;
    QString m_text;
    Level m_level = Level::Info;
};

} // namespace qtshot::ui
