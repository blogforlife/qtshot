#pragma once

#include <QDialog>

class QLabel;
class QPushButton;
class QStackedWidget;

namespace qtshot {

// Short three-page guide shown on first launch and on demand from Settings.
class OnboardingDialog : public QDialog {
    Q_OBJECT
public:
    explicit OnboardingDialog(QWidget *parent = nullptr);
    void startFromBeginning();

signals:
    void completed();

private:
    void showPage(int index);
    void finish();

    QStackedWidget *m_stack = nullptr;
    QLabel *m_step = nullptr;
    QPushButton *m_back = nullptr;
    QPushButton *m_next = nullptr;
    QPushButton *m_skip = nullptr;
};

} // namespace qtshot
