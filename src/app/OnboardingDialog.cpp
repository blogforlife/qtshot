#include "OnboardingDialog.h"

#include "AppIcon.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace qtshot {

namespace {

QWidget *makePage(const QString &badge, const QString &title, const QStringList &points,
                  QWidget *parent)
{
    auto *page = new QWidget(parent);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(26, 18, 26, 12);
    layout->setSpacing(12);

    auto *badgeLabel = new QLabel(badge, page);
    badgeLabel->setStyleSheet(
        QStringLiteral("color:#0c7c94;background:#e1f5f8;border-radius:10px;padding:4px 10px;"
                       "font-size:12px;font-weight:600;"));
    badgeLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    layout->addWidget(badgeLabel, 0, Qt::AlignLeft);

    auto *titleLabel = new QLabel(title, page);
    titleLabel->setStyleSheet(QStringLiteral("font-size:20px;font-weight:700;color:#15222d;"));
    layout->addWidget(titleLabel);

    for (const QString &point : points) {
        auto *row = new QLabel(point, page);
        row->setTextFormat(Qt::RichText);
        row->setWordWrap(true);
        row->setStyleSheet(QStringLiteral("font-size:13px;color:#344653;line-height:150%;"));
        layout->addWidget(row);
    }
    layout->addStretch(1);
    return page;
}

} // namespace

OnboardingDialog::OnboardingDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("QtShot 使用引导"));
    setWindowIcon(makeAppIcon());
    setModal(true);
    resize(640, 470);
    setMinimumSize(560, 420);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(14);

    auto *header = new QHBoxLayout();
    auto *brand = new QLabel(QStringLiteral("QtShot"), this);
    brand->setStyleSheet(QStringLiteral("font-size:16px;font-weight:700;color:#163e58;"));
    header->addWidget(brand);
    header->addStretch(1);
    m_step = new QLabel(this);
    m_step->setStyleSheet(QStringLiteral("color:#687d8d;font-size:12px;"));
    header->addWidget(m_step);
    root->addLayout(header);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("onboardingCard"));
    card->setStyleSheet(QStringLiteral(
        "#onboardingCard{background:#ffffff;border:1px solid #d6e3ea;border-radius:14px;}"));
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 10, 10, 10);

    m_stack = new QStackedWidget(card);
    m_stack->addWidget(makePage(
        QStringLiteral("01 · 截图"), QStringLiteral("随时截取屏幕上的任何区域"),
        {QStringLiteral("按 <b>Ctrl+1</b> 或左键单击托盘图标开始截图。截图区域会立即冻结，所有屏幕都不会再跳动。"),
         QStringLiteral("拖动鼠标框选任意区域，也可以移动指针高亮窗口后 <b>单击选中整个窗口</b>；<b>Tab</b> 切换重叠窗口，放大镜帮助精确定位。"),
         QStringLiteral("拖动选区边缘或四角可微调；<b>Esc</b> 或右键取消。抬起鼠标后进入标注，选区在添加标注后自动锁定。")},
        m_stack));
    m_stack->addWidget(makePage(
        QStringLiteral("02 · 标注与输出"), QStringLiteral("标清楚，然后一步送出"),
        {QStringLiteral("选区出现后，在上方工具栏选择矩形、椭圆、箭头、文本、序号或遮挡工具。文本支持中文输入法，<b>Enter</b> 完成、<b>Shift+Enter</b> 换行。"),
         QStringLiteral("马赛克、模糊与纯色遮挡始终从原始像素取样，擦除标注后不会留下模糊痕迹。Ctrl+Z 撤销，Ctrl+Y 重做。"),
         QStringLiteral("<b>Enter / Ctrl+C</b> 复制到剪贴板；<b>Ctrl+S</b> 另存为 PNG 或 JPEG；<b>Ctrl+Shift+S</b> 快速保存；<b>Ctrl+T</b> 把当前截图贴到屏幕上。")},
        m_stack));
    m_stack->addWidget(makePage(
        QStringLiteral("03 · 贴图与设置"), QStringLiteral("让重要参考一直留在眼前"),
        {QStringLiteral("贴图默认置顶显示。滚轮缩放，<b>Ctrl+滚轮</b> 调整不透明度，方向键移动；右键菜单可旋转、翻转、保存或关闭。"),
         QStringLiteral("<b>L</b> 锁定贴图，防止误操作；<b>Esc</b> 关闭后仍可从历史找回，按 <b>Ctrl+3</b> 恢复最近关闭的一张。锁定贴图只有解锁后才能关闭。"),
         QStringLiteral("右上角托盘菜单中可打开「设置」，调整快捷键、开机启动、快速保存目录、历史数量等；随时可以回到本引导。")},
        m_stack));
    cardLayout->addWidget(m_stack);
    root->addWidget(card, 1);

    auto *footer = new QHBoxLayout();
    m_skip = new QPushButton(QStringLiteral("跳过引导"), this);
    m_skip->setObjectName(QStringLiteral("onboardingSkip"));
    m_skip->setAutoDefault(false);
    footer->addWidget(m_skip);
    footer->addStretch(1);
    m_back = new QPushButton(QStringLiteral("上一步"), this);
    m_back->setAutoDefault(false);
    footer->addWidget(m_back);
    m_next = new QPushButton(QStringLiteral("下一步"), this);
    m_next->setObjectName(QStringLiteral("onboardingNext"));
    m_next->setDefault(true);
    footer->addWidget(m_next);
    root->addLayout(footer);

    setStyleSheet(QStringLiteral(
        "QDialog{background:#f3f8fb;}"
        "QPushButton{padding:7px 18px;border:1px solid #b8ccd8;border-radius:7px;"
        "background:#ffffff;color:#1c3445;font-size:13px;min-width:74px;}"
        "QPushButton:hover{background:#eef7fa;border-color:#69adbe;}"
        "QPushButton:disabled{color:#a8b8c3;border-color:#dce6ec;background:#f8fafb;}"
        "QPushButton#onboardingNext{background:#0f7f96;border-color:#0f7f96;color:white;font-weight:600;}"
        "QPushButton#onboardingNext:hover{background:#0b6a7e;}"
        "QPushButton#onboardingSkip{border:none;background:transparent;color:#627989;padding-left:4px;}"));

    connect(m_back, &QPushButton::clicked, this, [this] { showPage(m_stack->currentIndex() - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] {
        if (m_stack->currentIndex() + 1 >= m_stack->count())
            finish();
        else
            showPage(m_stack->currentIndex() + 1);
    });
    connect(m_skip, &QPushButton::clicked, this, &OnboardingDialog::finish);
    showPage(0);
}

void OnboardingDialog::showPage(int index)
{
    const int count = m_stack->count();
    index = qBound(0, index, count - 1);
    m_stack->setCurrentIndex(index);
    m_step->setText(QStringLiteral("%1 / %2").arg(index + 1).arg(count));
    m_back->setEnabled(index > 0);
    m_next->setText(index == count - 1 ? QStringLiteral("开始使用") : QStringLiteral("下一步"));
}

void OnboardingDialog::startFromBeginning()
{
    showPage(0);
    show();
    raise();
    activateWindow();
    m_next->setFocus();
}

void OnboardingDialog::finish()
{
    accept();
    emit completed();
}

} // namespace qtshot
