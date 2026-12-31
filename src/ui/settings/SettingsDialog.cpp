#include "settings/SettingsDialog.h"

#include "contracts/AppPaths.h"
#include "contracts/Platform.h"
#include "contracts/Types.h"
#include "settings/SettingsStore.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QVBoxLayout>

namespace {

enum Section {
    SecGeneral = 0,
    SecCapture = 1,
    SecAnnotation = 2,
    SecPin = 3,
    SecSave = 4,
    SecHotkeys = 5,
    SecAbout = 6,
    SecCount = 7,
};

const char *const kSectionNames[SecCount] = {
    "通用", "截图", "标注", "贴图", "保存", "快捷键", "关于与数据",
};

QKeySequence sequenceFor(const qtshot::AppSettings &s, int index)
{
    switch (index) {
    case 0:
        return s.hotkeyScreenshot;
    case 1:
        return s.hotkeyPinClipboard;
    default:
        return s.hotkeyRestorePin;
    }
}

void setSequenceFor(qtshot::AppSettings &s, int index, const QKeySequence &seq)
{
    switch (index) {
    case 0:
        s.hotkeyScreenshot = seq;
        break;
    case 1:
        s.hotkeyPinClipboard = seq;
        break;
    default:
        s.hotkeyRestorePin = seq;
        break;
    }
}

const char *hotkeyActionName(int index)
{
    switch (index) {
    case 0:
        return "开始截图";
    case 1:
        return "贴出剪贴板图片";
    default:
        return "恢复最近关闭的贴图";
    }
}

// PRD B-SET-03: one key combination, at least one modifier (Ctrl/Alt/Shift/Win)
// plus a non-modifier key.
bool validateHotkeySequence(const QKeySequence &seq, QString *reason)
{
    if (seq.isEmpty() || seq.count() < 1) {
        if (reason)
            *reason = QStringLiteral("快捷键不能为空，请输入包含修饰键的按键组合");
        return false;
    }
    if (seq.count() != 1) {
        if (reason)
            *reason = QStringLiteral("请只输入一个按键组合");
        return false;
    }
    const QKeyCombination combo = seq[0];
    const Qt::KeyboardModifiers mods = combo.keyboardModifiers()
                                       & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier
                                          | Qt::MetaModifier);
    const int key = int(combo.key());
    const bool keyIsModifierOnly = key == 0 || key == int(Qt::Key_unknown) || key == int(Qt::Key_Control)
                                   || key == int(Qt::Key_Shift) || key == int(Qt::Key_Alt)
                                   || key == int(Qt::Key_Meta) || key == int(Qt::Key_AltGr)
                                   || key == int(Qt::Key_Super_L) || key == int(Qt::Key_Super_R)
                                   || key == int(Qt::Key_Hyper_L) || key == int(Qt::Key_Hyper_R);
    if (mods == Qt::NoModifier) {
        if (reason)
            *reason = QStringLiteral("快捷键至少需要包含一个修饰键（Ctrl、Alt、Shift 或 Win）");
        return false;
    }
    if (keyIsModifierOnly) {
        if (reason)
            *reason = QStringLiteral("快捷键必须包含一个非修饰键，不能只有修饰键");
        return false;
    }
    return true;
}

QIcon swatchIcon(const QColor &color)
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(120, 120, 120), 1));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1.5, 1.5, 13, 13), 2.5, 2.5);
    p.end();
    return QIcon(pm);
}

QString withAlphaHex(const QColor &c)
{
    return c.name(QColor::HexRgb).toUpper();
}

} // namespace

struct SettingsDialog::Private {
    SettingsDialog *q = nullptr;
    SettingsStore *store = nullptr;
    qtshot::IGlobalHotkeyService *hotkeys = nullptr;
    qtshot::IAutoStartService *autoStart = nullptr;
    std::function<int()> historyCountProvider;

    bool updating = false;
    QColor styleColor = QColor(255, 59, 48);
    QColor styleSolidColor = QColor(0, 0, 0);

    QListWidget *sectionList = nullptr;
    QStackedWidget *stack = nullptr;
    QLabel *feedback[SecCount] = {};

    // 通用
    QCheckBox *autoStartCheck = nullptr;
    QPushButton *onboardingButton = nullptr;
    // 截图
    QCheckBox *magnifierCheck = nullptr;
    // 标注
    QPushButton *colorButton = nullptr;
    QPushButton *solidColorButton = nullptr;
    QComboBox *lineWidthCombo = nullptr;
    QComboBox *fontSizeCombo = nullptr;
    QComboBox *numberDiameterCombo = nullptr;
    // 贴图
    QCheckBox *restoreOnStartupCheck = nullptr;
    QSpinBox *historyLimitSpin = nullptr;
    QLabel *historyInfoLabel = nullptr;
    // 保存
    QLineEdit *quickSaveDirEdit = nullptr;
    QPushButton *chooseQuickSaveDirButton = nullptr;
    QPushButton *defaultQuickSaveDirButton = nullptr;
    QComboBox *quickSaveFormatCombo = nullptr;
    QCheckBox *rememberSaveDirCheck = nullptr;
    // 快捷键
    QKeySequenceEdit *hotkeyEdits[3] = {nullptr, nullptr, nullptr};
    // 关于与数据
    QLabel *historyCountAboutLabel = nullptr;
    QLabel *dataDirLabel = nullptr;
    QPushButton *openDataDirButton = nullptr;
    QPushButton *clearHistoryButton = nullptr;
    QPushButton *resetDefaultsButton = nullptr;

    qtshot::AppSettings currentSettings() const
    {
        return store ? store->settings() : qtshot::AppSettings{};
    }

    void setFeedback(int section, const QString &text, bool error)
    {
        if (section < 0 || section >= SecCount || !feedback[section])
            return;
        feedback[section]->setStyleSheet(error ? QStringLiteral("color:#b42318;")
                                                : QStringLiteral("color:#1a7f37;"));
        feedback[section]->setText(text);
    }

    void clearFeedback()
    {
        for (int i = 0; i < SecCount; ++i) {
            if (feedback[i]) {
                feedback[i]->clear();
                feedback[i]->setStyleSheet(QString());
            }
        }
    }

    bool applyUpdate(const qtshot::AppSettings &candidate, const QString &successMessage, int section)
    {
        if (!store) {
            setFeedback(section, QStringLiteral("设置存储不可用，无法保存修改。"), true);
            return false;
        }
        QString err;
        if (!store->updateSettings(candidate, &err)) {
            setFeedback(section, err.isEmpty() ? QStringLiteral("保存设置失败。") : err, true);
            return false;
        }
        setFeedback(section, successMessage, false);
        refreshHistoryLabels();
        return true;
    }

    void refreshHistoryLabels()
    {
        int count = -1;
        if (historyCountProvider) {
            const int c = historyCountProvider();
            if (c >= 0)
                count = c;
        }
        const int limit = currentSettings().historyLimit;
        if (historyInfoLabel) {
            historyInfoLabel->setText(count >= 0
                                          ? QStringLiteral("当前历史：%1 条（保留上限 %2 条）").arg(count).arg(limit)
                                          : QStringLiteral("当前历史条数由主程序统计（保留上限 %1 条）。").arg(limit));
        }
        if (historyCountAboutLabel) {
            historyCountAboutLabel->setText(count >= 0 ? QStringLiteral("贴图历史：%1 条").arg(count)
                                                       : QStringLiteral("贴图历史：由主程序统计"));
        }
    }

    void updateColorButtons()
    {
        if (colorButton) {
            colorButton->setIcon(swatchIcon(styleColor));
            colorButton->setIconSize(QSize(16, 16));
            colorButton->setText(withAlphaHex(styleColor));
            colorButton->setToolTip(QStringLiteral("当前默认标注颜色 %1，点击更改").arg(styleColor.name()));
        }
        if (solidColorButton) {
            solidColorButton->setIcon(swatchIcon(styleSolidColor));
            solidColorButton->setIconSize(QSize(16, 16));
            solidColorButton->setText(withAlphaHex(styleSolidColor));
            solidColorButton->setToolTip(QStringLiteral("当前遮挡/实心填充颜色 %1，点击更改").arg(styleSolidColor.name()));
        }
    }

    void refreshAll()
    {
        updating = true;
        const qtshot::AppSettings s = currentSettings();

        bool autoStartValue = s.autoStart;
        if (autoStart) {
            QString err;
            autoStartValue = autoStart->isEnabled(&err);
        }
        autoStartCheck->setChecked(autoStartValue);
        magnifierCheck->setChecked(s.magnifier);
        restoreOnStartupCheck->setChecked(s.restoreOnStartup);
        rememberSaveDirCheck->setChecked(s.rememberSaveDir);

        {
            QSignalBlocker b(historyLimitSpin);
            historyLimitSpin->setValue(qBound(qtshot::kMinHistoryLimit, s.historyLimit, qtshot::kMaxHistoryLimit));
        }
        {
            QSignalBlocker b(quickSaveFormatCombo);
            const int idx = quickSaveFormatCombo->findData(int(s.quickSaveFormat));
            quickSaveFormatCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        }
        quickSaveDirEdit->setText(QDir::toNativeSeparators(
            s.quickSaveDir.trimmed().isEmpty() ? qtshot::AppPaths::defaultQuickSaveDir() : s.quickSaveDir));
        quickSaveDirEdit->setCursorPosition(0);
        quickSaveDirEdit->setToolTip(quickSaveDirEdit->text());

        for (int i = 0; i < 3; ++i) {
            QSignalBlocker b(hotkeyEdits[i]);
            hotkeyEdits[i]->setKeySequence(sequenceFor(s, i));
        }

        styleColor = s.style.color;
        styleSolidColor = s.style.solidColor;
        updateColorButtons();
        {
            QSignalBlocker b1(lineWidthCombo);
            QSignalBlocker b2(fontSizeCombo);
            QSignalBlocker b3(numberDiameterCombo);
            lineWidthCombo->setCurrentIndex(qMax(0, lineWidthCombo->findData(s.style.lineWidth)));
            fontSizeCombo->setCurrentIndex(qMax(0, fontSizeCombo->findData(s.style.fontSize)));
            numberDiameterCombo->setCurrentIndex(qMax(0, numberDiameterCombo->findData(s.style.numberDiameter)));
        }

        dataDirLabel->setText(QDir::toNativeSeparators(qtshot::AppPaths::dataDir()));
        refreshHistoryLabels();
        clearFeedback();
        updating = false;
    }

    bool confirmDestructive(const QString &title, const QString &text, const QString &info, const QString &acceptText)
    {
        QMessageBox box(q);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(title);
        box.setText(text);
        if (!info.isEmpty())
            box.setInformativeText(info);
        QPushButton *accept = box.addButton(acceptText, QMessageBox::DestructiveRole);
        QPushButton *cancel = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(cancel);
        box.setEscapeButton(cancel);
        box.exec();
        return box.clickedButton() == accept;
    }

    QLabel *makeInfo(const QWidget *page, const QString &text)
    {
        auto *label = new QLabel(text, const_cast<QWidget *>(page));
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color:#6b7280;"));
        return label;
    }

    QLabel *makeFieldLabel(QWidget *page, const QString &text, QWidget *buddy)
    {
        auto *label = new QLabel(text, page);
        if (buddy) {
            label->setBuddy(buddy);
            label->setAccessibleName(text);
        }
        return label;
    }

    // ---- section handlers ----

    void onAutoStartToggled(bool checked)
    {
        if (updating)
            return;
        const qtshot::AppSettings old = currentSettings();
        qtshot::AppSettings candidate = old;
        candidate.autoStart = checked;
        QString err;
        if (autoStart && !autoStart->setEnabled(checked, &err)) {
            {
                QSignalBlocker b(autoStartCheck);
                autoStartCheck->setChecked(old.autoStart);
            }
            setFeedback(SecGeneral,
                        QStringLiteral("无法更改开机自启：%1。原设置保留。")
                            .arg(err.trimmed().isEmpty() ? QStringLiteral("系统调用失败") : err.trimmed()),
                        true);
            return;
        }
        if (!applyUpdate(candidate, checked ? QStringLiteral("已开启开机自动启动。") : QStringLiteral("已关闭开机自动启动。"),
                         SecGeneral)) {
            if (autoStart) {
                QString ignored;
                autoStart->setEnabled(old.autoStart, &ignored);
            }
            QSignalBlocker b(autoStartCheck);
            autoStartCheck->setChecked(old.autoStart);
        }
    }

    void onBoolToggled(QCheckBox *box, bool checked, int section, bool qtshot::AppSettings::*member,
                       const QString &onMessage, const QString &offMessage)
    {
        if (updating)
            return;
        qtshot::AppSettings candidate = currentSettings();
        candidate.*member = checked;
        if (!applyUpdate(candidate, checked ? onMessage : offMessage, section)) {
            QSignalBlocker b(box);
            box->setChecked(!checked);
        }
    }

    void onFormatChanged(int index)
    {
        if (updating || index < 0)
            return;
        const qtshot::AppSettings old = currentSettings();
        const auto format = static_cast<qtshot::ImageFormat>(quickSaveFormatCombo->itemData(index).toInt());
        qtshot::AppSettings candidate = old;
        candidate.quickSaveFormat = format;
        if (!applyUpdate(candidate,
                         QStringLiteral("默认保存格式已设为 %1。").arg(format == qtshot::ImageFormat::Jpeg ? QStringLiteral("JPEG")
                                                                                                              : QStringLiteral("PNG")),
                         SecSave)) {
            QSignalBlocker b(quickSaveFormatCombo);
            quickSaveFormatCombo->setCurrentIndex(qMax(0, quickSaveFormatCombo->findData(int(old.quickSaveFormat))));
        }
    }

    void onHistoryLimitChanged(int value)
    {
        if (updating)
            return;
        const qtshot::AppSettings old = currentSettings();
        const int oldLimit = old.historyLimit;
        if (value == oldLimit)
            return;
        if (value < oldLimit) {
            int count = -1;
            if (historyCountProvider) {
                const int c = historyCountProvider();
                if (c >= 0)
                    count = c;
            }
            const bool evicts = count < 0 || count > value;
            if (evicts) {
                QString info;
                if (count > value) {
                    info = QStringLiteral("当前有 %1 条历史贴图，新的上限 %2 条将永久删除最旧的 %3 条历史记录与缓存图片，且无法恢复。\n\n"
                                          "活动贴图与已另存的文件不受影响。")
                               .arg(count)
                               .arg(value)
                               .arg(count - value);
                } else {
                    info = QStringLiteral("调低历史上限后，超出新上限的最旧历史贴图（记录与缓存图片）将被永久删除且无法恢复。\n\n"
                                          "活动贴图与已另存的文件不受影响。");
                }
                if (!confirmDestructive(QStringLiteral("降低历史上限"), QStringLiteral("确定把历史保留上限从 %1 条降为 %2 条吗？").arg(oldLimit).arg(value),
                                        info, QStringLiteral("继续并淘汰"))) {
                    QSignalBlocker b(historyLimitSpin);
                    historyLimitSpin->setValue(oldLimit);
                    setFeedback(SecPin, QStringLiteral("已取消修改历史上限，仍为 %1 条。").arg(oldLimit), false);
                    return;
                }
            }
        }
        qtshot::AppSettings candidate = old;
        candidate.historyLimit = value;
        if (!applyUpdate(candidate, QStringLiteral("历史上限已更新为 %1 条。").arg(value), SecPin)) {
            QSignalBlocker b(historyLimitSpin);
            historyLimitSpin->setValue(oldLimit);
        }
    }

    void onChooseQuickSaveDir()
    {
        const qtshot::AppSettings old = currentSettings();
        const QString start = old.quickSaveDir.trimmed().isEmpty() ? qtshot::AppPaths::defaultQuickSaveDir() : old.quickSaveDir;
        const QString dir = QFileDialog::getExistingDirectory(q, QStringLiteral("选择快速保存目录"), start,
                                                              QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (dir.trimmed().isEmpty())
            return; // cancelled
        const QFileInfo info(dir);
        if (!info.exists() || !info.isDir()) {
            setFeedback(SecSave, QStringLiteral("所选目录不存在，请重新选择；原快速保存目录保留。"), true);
            return;
        }
        // Real writability probe: create and remove a temporary file, so NTFS ACLs
        // and read-only media are detected rather than trusting only the mode bits.
        QTemporaryFile probe(QDir(dir).filePath(QStringLiteral("qtshot-write-probe-XXXXXX")));
        probe.setAutoRemove(true);
        if (!info.isWritable() || !probe.open()) {
            setFeedback(SecSave, QStringLiteral("所选目录不可写，请重新选择；原快速保存目录保留。"), true);
            return;
        }
        probe.close();
        qtshot::AppSettings candidate = old;
        candidate.quickSaveDir = QDir::cleanPath(QDir(dir).absolutePath());
        if (applyUpdate(candidate, QStringLiteral("快速保存目录已更新为：%1").arg(QDir::toNativeSeparators(candidate.quickSaveDir)),
                        SecSave)) {
            quickSaveDirEdit->setText(QDir::toNativeSeparators(candidate.quickSaveDir));
            quickSaveDirEdit->setCursorPosition(0);
            quickSaveDirEdit->setToolTip(quickSaveDirEdit->text());
        }
    }

    void onDefaultQuickSaveDir()
    {
        qtshot::AppSettings candidate = currentSettings();
        candidate.quickSaveDir = qtshot::AppPaths::defaultQuickSaveDir();
        if (applyUpdate(candidate,
                        QStringLiteral("已恢复默认快速保存目录：%1（首次快速保存时创建，现在不会创建目录）。")
                            .arg(QDir::toNativeSeparators(candidate.quickSaveDir)),
                        SecSave)) {
            quickSaveDirEdit->setText(QDir::toNativeSeparators(candidate.quickSaveDir));
            quickSaveDirEdit->setCursorPosition(0);
            quickSaveDirEdit->setToolTip(quickSaveDirEdit->text());
        }
    }

    void onHotkeyEdited(int index)
    {
        if (updating)
            return;
        QKeySequenceEdit *edit = hotkeyEdits[index];
        const qtshot::AppSettings old = currentSettings();
        const QKeySequence oldSeq = sequenceFor(old, index);
        const QKeySequence newSeq = edit->keySequence();
        if (newSeq == oldSeq)
            return;
        const auto revert = [this, edit, oldSeq] {
            QSignalBlocker b(edit);
            edit->setKeySequence(oldSeq);
        };
        QString reason;
        if (!validateHotkeySequence(newSeq, &reason)) {
            revert();
            setFeedback(SecHotkeys, reason + QStringLiteral("。已恢复原快捷键。"), true);
            return;
        }
        for (int other = 0; other < 3; ++other) {
            if (other == index)
                continue;
            if (sequenceFor(old, other) == newSeq) {
                revert();
                setFeedback(SecHotkeys,
                            QStringLiteral("快捷键 %1 与「%2」重复，请更换。已恢复原快捷键。")
                                .arg(newSeq.toString(QKeySequence::NativeText), QString::fromUtf8(hotkeyActionName(other))),
                            true);
                return;
            }
        }

        qtshot::AppSettings candidate = old;
        setSequenceFor(candidate, index, newSeq);
        QString err;
        if (hotkeys) {
            if (!hotkeys->setHotkeys(candidate.hotkeyScreenshot, candidate.hotkeyPinClipboard, candidate.hotkeyRestorePin, &err)) {
                revert();
                setFeedback(SecHotkeys,
                            QStringLiteral("快捷键注册失败：%1。已保留原绑定。")
                                .arg(err.trimmed().isEmpty() ? QStringLiteral("该组合可能已被系统或其它程序占用") : err.trimmed()),
                            true);
                return;
            }
        }
        if (!store || !store->updateSettings(candidate, &err)) {
            if (hotkeys) {
                QString rollbackErr;
                hotkeys->setHotkeys(old.hotkeyScreenshot, old.hotkeyPinClipboard, old.hotkeyRestorePin, &rollbackErr);
            }
            revert();
            setFeedback(SecHotkeys,
                        QStringLiteral("保存快捷键失败：%1。已保留原绑定。")
                            .arg(err.trimmed().isEmpty() ? QStringLiteral("设置存储不可用") : err.trimmed()),
                        true);
            return;
        }
        edit->setKeySequence(newSeq);
        setFeedback(SecHotkeys,
                    QStringLiteral("快捷键已保存并生效：%1").arg(newSeq.toString(QKeySequence::NativeText)), false);
    }

    void onResetDefaults()
    {
        const qtshot::AppSettings old = currentSettings();
        const qtshot::AppSettings defaults;
        QString info = QStringLiteral("将重置快捷键、开机自启、截图放大镜、标注默认样式、贴图启动恢复与历史保留上限、保存目录与格式等设置项。\n"
                                      "不会清空贴图历史，不会删除已保存的图片或当前活动贴图。");
        if (historyCountProvider) {
            const int count = historyCountProvider();
            if (count > defaults.historyLimit) {
                info = QStringLiteral("当前有 %1 条历史贴图，恢复默认历史上限 %2 条将永久删除最旧的 %3 条历史记录与缓存图片（不可恢复）。\n\n")
                           .arg(count)
                           .arg(defaults.historyLimit)
                           .arg(count - defaults.historyLimit)
                       + info;
            }
        }
        if (!confirmDestructive(QStringLiteral("恢复默认设置"), QStringLiteral("确定恢复默认设置吗？"), info,
                                QStringLiteral("恢复默认")))
            return;

        const auto rollbackBackends = [this, old] {
            if (hotkeys) {
                QString ignored;
                hotkeys->setHotkeys(old.hotkeyScreenshot, old.hotkeyPinClipboard, old.hotkeyRestorePin, &ignored);
            }
            if (autoStart) {
                QString ignored;
                autoStart->setEnabled(old.autoStart, &ignored);
            }
        };

        QString err;
        if (hotkeys) {
            if (!hotkeys->setHotkeys(defaults.hotkeyScreenshot, defaults.hotkeyPinClipboard, defaults.hotkeyRestorePin, &err)) {
                setFeedback(SecAbout,
                            QStringLiteral("无法恢复默认快捷键：%1。设置未重置。")
                                .arg(err.trimmed().isEmpty() ? QStringLiteral("注册失败") : err.trimmed()),
                            true);
                return;
            }
        }
        if (autoStart) {
            QString aerr;
            if (!autoStart->setEnabled(defaults.autoStart, &aerr)) {
                if (hotkeys) {
                    QString ignored;
                    hotkeys->setHotkeys(old.hotkeyScreenshot, old.hotkeyPinClipboard, old.hotkeyRestorePin, &ignored);
                }
                setFeedback(SecAbout,
                            QStringLiteral("无法恢复默认开机自启设置：%1。设置未重置。")
                                .arg(aerr.trimmed().isEmpty() ? QStringLiteral("系统调用失败") : aerr.trimmed()),
                            true);
                return;
            }
        }
        if (!store) {
            rollbackBackends();
            setFeedback(SecAbout, QStringLiteral("设置存储不可用，无法恢复默认设置。"), true);
            return;
        }
        if (!store->resetSettings(&err)) {
            rollbackBackends();
            setFeedback(SecAbout,
                        QStringLiteral("恢复默认设置失败：%1").arg(err.trimmed().isEmpty() ? QStringLiteral("无法写入设置文件") : err.trimmed()),
                        true);
            return;
        }
        refreshAll();
        setFeedback(SecAbout, QStringLiteral("已恢复默认设置；贴图历史、活动贴图与已保存文件未受影响。"), false);
    }

    void onClearHistory()
    {
        int count = -1;
        if (historyCountProvider) {
            const int c = historyCountProvider();
            if (c >= 0)
                count = c;
        }
        if (count == 0) {
            setFeedback(SecAbout, QStringLiteral("当前没有已关闭的贴图历史。"), false);
            return;
        }
        const QString info = count > 0
                                 ? QStringLiteral("将删除 %1 条已关闭贴图的记录与缓存图片，此操作不可恢复；不会关闭当前活动贴图，也不会删除你另存的文件。").arg(count)
                                 : QStringLiteral("将删除全部已关闭贴图的记录与缓存图片，此操作不可恢复；不会关闭当前活动贴图，也不会删除你另存的文件。");
        if (!confirmDestructive(QStringLiteral("清空贴图历史"), QStringLiteral("确定清空全部贴图历史吗？"), info,
                                QStringLiteral("清空历史")))
            return;
        emit q->historyClearRequested();
        if (store)
            store->requestClearHistory();
        refreshHistoryLabels();
        QString message = QStringLiteral("已发出清空历史请求。");
        if (historyCountProvider) {
            const int after = historyCountProvider();
            if (after == 0)
                message = QStringLiteral("已清空贴图历史；活动贴图与已保存文件不受影响。");
        }
        setFeedback(SecAbout, message, false);
    }

    void onOpenDataDir()
    {
        const QString dir = qtshot::AppPaths::dataDir();
        if (dir.trimmed().isEmpty() || !QDir().mkpath(dir)) {
            setFeedback(SecAbout, QStringLiteral("无法创建或访问数据目录：%1").arg(QDir::toNativeSeparators(dir)), true);
            return;
        }
        setFeedback(SecAbout, QStringLiteral("正在打开数据目录：%1").arg(QDir::toNativeSeparators(dir)), false);
        emit q->openDataDirRequested();
    }

    void buildUi();
};

void SettingsDialog::Private::buildUi()
{
    q->setWindowTitle(QStringLiteral("QtShot 设置"));
    q->setModal(false);
    q->setSizeGripEnabled(true);
    q->setMinimumSize(760, 540);
    q->resize(860, 620);

    auto *outer = new QHBoxLayout(q);
    outer->setContentsMargins(12, 12, 12, 12);
    outer->setSpacing(12);

    // ---- left navigation ----
    auto *leftColumn = new QVBoxLayout;
    leftColumn->setSpacing(8);
    sectionList = new QListWidget(q);
    sectionList->setObjectName(QStringLiteral("sectionList"));
    sectionList->setAccessibleName(QStringLiteral("设置分区"));
    sectionList->setFixedWidth(150);
    sectionList->setFrameShape(QFrame::StyledPanel);
    for (int i = 0; i < SecCount; ++i) {
        auto *item = new QListWidgetItem(QString::fromUtf8(kSectionNames[i]), sectionList);
        item->setSizeHint(QSize(0, 36));
    }
    leftColumn->addWidget(sectionList, 1);
    outer->addLayout(leftColumn);

    // ---- right column: pages + close row ----
    auto *rightColumn = new QVBoxLayout;
    rightColumn->setSpacing(8);
    stack = new QStackedWidget(q);
    stack->setObjectName(QStringLiteral("sectionStack"));
    stack->setFrameShape(QFrame::StyledPanel);
    rightColumn->addWidget(stack, 1);

    auto *bottomRow = new QHBoxLayout;
    bottomRow->addStretch(1);
    auto *closeButton = new QPushButton(QStringLiteral("关闭"), q);
    closeButton->setObjectName(QStringLiteral("closeButton"));
    closeButton->setAutoDefault(false);
    bottomRow->addWidget(closeButton);
    rightColumn->addLayout(bottomRow);
    outer->addLayout(rightColumn, 1);

    QObject::connect(closeButton, &QPushButton::clicked, q, &QDialog::close);
    QObject::connect(sectionList, &QListWidget::currentRowChanged, q, [this](int row) {
        if (row >= 0 && row < stack->count())
            stack->setCurrentIndex(row);
    });

    auto makePage = [this](const QString &title) {
        auto *page = new QWidget(stack);
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(18, 14, 18, 12);
        layout->setSpacing(10);
        auto *titleLabel = new QLabel(title, page);
        QFont f = titleLabel->font();
        f.setBold(true);
        if (f.pointSizeF() > 0)
            f.setPointSizeF(f.pointSizeF() * 1.3);
        titleLabel->setFont(f);
        layout->addWidget(titleLabel);
        stack->addWidget(page);
        return qMakePair(page, layout);
    };
    auto finishPage = [this](int index, QWidget *page, QVBoxLayout *layout) {
        layout->addStretch(1);
        auto *fb = new QLabel(page);
        fb->setObjectName(QStringLiteral("feedbackLabel%1").arg(index));
        fb->setWordWrap(true);
        fb->setTextInteractionFlags(Qt::TextSelectableByMouse);
        fb->setMinimumHeight(22);
        layout->addWidget(fb);
        feedback[index] = fb;
    };
    const auto makeForm = [] {
        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setHorizontalSpacing(12);
        form->setVerticalSpacing(10);
        form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        return form;
    };

    // ================= 通用 =================
    {
        auto pagePair = makePage(QStringLiteral("通用"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        autoStartCheck = new QCheckBox(QStringLiteral("开机自动启动 QtShot"), page);
        autoStartCheck->setObjectName(QStringLiteral("autoStartCheck"));
        autoStartCheck->setToolTip(QStringLiteral("登录 Windows 后自动启动 QtShot，以便全局快捷键和托盘入口可用。"));
        layout->addWidget(autoStartCheck);

        onboardingButton = new QPushButton(QStringLiteral("重看使用引导"), page);
        onboardingButton->setObjectName(QStringLiteral("onboardingButton"));
        onboardingButton->setAutoDefault(false);
        onboardingButton->setToolTip(QStringLiteral("重新显示首次启动的三步使用引导：开始截图、贴出剪贴板、贴图窗口快捷操作。"));
        auto *onboardingRow = new QHBoxLayout;
        onboardingRow->addWidget(onboardingButton);
        onboardingRow->addStretch(1);
        layout->addLayout(onboardingRow);
        layout->addWidget(makeInfo(page, QStringLiteral("重新显示使用引导，不会重置任何设置或数据。")));

        layout->addSpacing(6);
        layout->addWidget(makeInfo(page, QStringLiteral("界面语言：简体中文（V1.0 固定）。")));
        finishPage(SecGeneral, page, layout);
    }

    // ================= 截图 =================
    {
        auto pagePair = makePage(QStringLiteral("截图"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        magnifierCheck = new QCheckBox(QStringLiteral("截图时显示放大镜"), page);
        magnifierCheck->setObjectName(QStringLiteral("magnifierCheck"));
        magnifierCheck->setToolTip(QStringLiteral("框选时在指针旁显示放大镜和像素颜色，便于精确选取边界。默认开启。"));
        layout->addWidget(magnifierCheck);
        layout->addWidget(makeInfo(page, QStringLiteral("放大镜只用于截图时辅助对齐，不会出现在截图、贴图或保存的结果中。")));
        finishPage(SecCapture, page, layout);
    }

    // ================= 标注 =================
    {
        auto pagePair = makePage(QStringLiteral("标注"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;
        layout->addWidget(makeInfo(page, QStringLiteral("新截图会话的默认标注样式；修改不会影响已经打开的截图会话。")));

        auto *form = makeForm();
        colorButton = new QPushButton(QStringLiteral("颜色"), page);
        colorButton->setObjectName(QStringLiteral("colorButton"));
        colorButton->setAutoDefault(false);
        colorButton->setAccessibleName(QStringLiteral("默认标注颜色"));
        form->addRow(makeFieldLabel(page, QStringLiteral("默认标注颜色："), colorButton), colorButton);

        solidColorButton = new QPushButton(QStringLiteral("颜色"), page);
        solidColorButton->setObjectName(QStringLiteral("solidColorButton"));
        solidColorButton->setAutoDefault(false);
        solidColorButton->setAccessibleName(QStringLiteral("遮挡与实心填充颜色"));
        form->addRow(makeFieldLabel(page, QStringLiteral("遮挡/实心填充颜色："), solidColorButton), solidColorButton);

        lineWidthCombo = new QComboBox(page);
        lineWidthCombo->setObjectName(QStringLiteral("lineWidthCombo"));
        lineWidthCombo->addItem(QStringLiteral("2 px（细）"), 2);
        lineWidthCombo->addItem(QStringLiteral("4 px（默认）"), 4);
        lineWidthCombo->addItem(QStringLiteral("6 px（粗）"), 6);
        form->addRow(makeFieldLabel(page, QStringLiteral("线条宽度："), lineWidthCombo), lineWidthCombo);

        fontSizeCombo = new QComboBox(page);
        fontSizeCombo->setObjectName(QStringLiteral("fontSizeCombo"));
        fontSizeCombo->addItem(QStringLiteral("16 px（小）"), 16);
        fontSizeCombo->addItem(QStringLiteral("22 px（默认）"), 22);
        fontSizeCombo->addItem(QStringLiteral("28 px（大）"), 28);
        form->addRow(makeFieldLabel(page, QStringLiteral("文本字号："), fontSizeCombo), fontSizeCombo);

        numberDiameterCombo = new QComboBox(page);
        numberDiameterCombo->setObjectName(QStringLiteral("numberDiameterCombo"));
        numberDiameterCombo->addItem(QStringLiteral("24 px（小）"), 24);
        numberDiameterCombo->addItem(QStringLiteral("28 px（默认）"), 28);
        numberDiameterCombo->addItem(QStringLiteral("32 px（大）"), 32);
        form->addRow(makeFieldLabel(page, QStringLiteral("序号直径："), numberDiameterCombo), numberDiameterCombo);
        layout->addLayout(form);

        layout->addWidget(makeInfo(page, QStringLiteral("马赛克块 16 px、模糊半径 16 px 为固定值。")));
        finishPage(SecAnnotation, page, layout);
    }

    // ================= 贴图 =================
    {
        auto pagePair = makePage(QStringLiteral("贴图"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        restoreOnStartupCheck = new QCheckBox(QStringLiteral("启动时恢复未关闭的贴图"), page);
        restoreOnStartupCheck->setObjectName(QStringLiteral("restoreOnStartupCheck"));
        layout->addWidget(restoreOnStartupCheck);
        layout->addWidget(makeInfo(page, QStringLiteral("开启：正常退出时仍打开的贴图在下次启动时重新显示为活动贴图。\n"
                                                        "关闭：退出时未关闭的贴图（包括已锁定的）转入历史，可用 Ctrl+3 找回，不会自动打开。\n"
                                                        "历史中已关闭的贴图永远不会自动打开。")));

        layout->addSpacing(6);
        auto *form = makeForm();
        historyLimitSpin = new QSpinBox(page);
        historyLimitSpin->setObjectName(QStringLiteral("historyLimitSpin"));
        historyLimitSpin->setRange(qtshot::kMinHistoryLimit, qtshot::kMaxHistoryLimit);
        historyLimitSpin->setSingleStep(10);
        historyLimitSpin->setSuffix(QStringLiteral(" 条"));
        historyLimitSpin->setKeyboardTracking(false);
        historyLimitSpin->setToolTip(QStringLiteral("默认 100 条，可设置 10–500 条。超过上限时淘汰最旧的历史贴图并删除其缓存图片。"));
        form->addRow(makeFieldLabel(page, QStringLiteral("关闭历史保留上限："), historyLimitSpin), historyLimitSpin);
        layout->addLayout(form);
        layout->addWidget(makeInfo(page, QStringLiteral("超过上限时永久淘汰最旧的历史记录与缓存图片；活动贴图与已另存的图片不受影响。"
                                                        "\n活动贴图同时最多 50 张（固定保护值，不可设置）。")));

        historyInfoLabel = new QLabel(page);
        historyInfoLabel->setObjectName(QStringLiteral("historyInfoLabel"));
        layout->addWidget(historyInfoLabel);
        finishPage(SecPin, page, layout);
    }

    // ================= 保存 =================
    {
        auto pagePair = makePage(QStringLiteral("保存"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        auto *dirLabel = new QLabel(QStringLiteral("快速保存目录："), page);
        layout->addWidget(dirLabel);
        quickSaveDirEdit = new QLineEdit(page);
        quickSaveDirEdit->setObjectName(QStringLiteral("quickSaveDirEdit"));
        quickSaveDirEdit->setReadOnly(true);
        quickSaveDirEdit->setAccessibleName(QStringLiteral("快速保存目录"));
        dirLabel->setBuddy(quickSaveDirEdit);
        layout->addWidget(quickSaveDirEdit);
        auto *dirButtons = new QHBoxLayout;
        chooseQuickSaveDirButton = new QPushButton(QStringLiteral("选择目录…"), page);
        chooseQuickSaveDirButton->setObjectName(QStringLiteral("chooseQuickSaveDirButton"));
        chooseQuickSaveDirButton->setAutoDefault(false);
        defaultQuickSaveDirButton = new QPushButton(QStringLiteral("使用默认目录"), page);
        defaultQuickSaveDirButton->setObjectName(QStringLiteral("defaultQuickSaveDirButton"));
        defaultQuickSaveDirButton->setAutoDefault(false);
        defaultQuickSaveDirButton->setToolTip(QStringLiteral("恢复为默认快速保存目录（%1）。").arg(qtshot::AppPaths::defaultQuickSaveDir()));
        dirButtons->addWidget(chooseQuickSaveDirButton);
        dirButtons->addWidget(defaultQuickSaveDirButton);
        dirButtons->addStretch(1);
        layout->addLayout(dirButtons);
        layout->addWidget(makeInfo(page, QStringLiteral("快速保存不弹出对话框，直接按此目录与下方格式写入。目录在首次快速保存时才创建；若无法创建或写入会提示失败原因，不会静默改到其它位置。")));

        layout->addSpacing(6);
        auto *form = makeForm();
        quickSaveFormatCombo = new QComboBox(page);
        quickSaveFormatCombo->setObjectName(QStringLiteral("quickSaveFormatCombo"));
        quickSaveFormatCombo->addItem(QStringLiteral("PNG（无损，支持透明）"), int(qtshot::ImageFormat::Png));
        quickSaveFormatCombo->addItem(QStringLiteral("JPEG（有损，不保留透明）"), int(qtshot::ImageFormat::Jpeg));
        form->addRow(makeFieldLabel(page, QStringLiteral("默认保存格式："), quickSaveFormatCombo), quickSaveFormatCombo);
        layout->addLayout(form);

        rememberSaveDirCheck = new QCheckBox(QStringLiteral("记住上次手动保存的目录"), page);
        rememberSaveDirCheck->setObjectName(QStringLiteral("rememberSaveDirCheck"));
        layout->addWidget(rememberSaveDirCheck);
        layout->addWidget(makeInfo(page, QStringLiteral("开启后，「保存为…」默认打开上次成功手动保存的目录；关闭后使用系统图片目录。"
                                                        "该选项不影响快速保存目录。")));
        finishPage(SecSave, page, layout);
    }

    // ================= 快捷键 =================
    {
        auto pagePair = makePage(QStringLiteral("快捷键"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        layout->addWidget(makeInfo(page, QStringLiteral("全局快捷键在应用后台运行时也会触发。点击输入框后按下新的按键组合；"
                                                        "至少包含一个修饰键（Ctrl、Alt、Shift 或 Win）和一个普通键，且三项不能重复。"
                                                        "修改后立即注册并保存，失败时保留原有绑定并显示原因。")));
        auto *form = makeForm();
        for (int i = 0; i < 3; ++i) {
            auto *edit = new QKeySequenceEdit(page);
            edit->setObjectName(i == 0 ? QStringLiteral("hotkeyScreenshotEdit")
                                       : (i == 1 ? QStringLiteral("hotkeyPinClipboardEdit")
                                                 : QStringLiteral("hotkeyRestorePinEdit")));
            edit->setMaximumSequenceLength(1);
            edit->setAccessibleName(QString::fromUtf8(hotkeyActionName(i)));
            edit->setToolTip(QStringLiteral("点击后按下新的组合键，例如 Ctrl+Alt+1。"));
            hotkeyEdits[i] = edit;
            form->addRow(makeFieldLabel(page, QString::fromUtf8(hotkeyActionName(i)) + QStringLiteral("："), edit), edit);
        }
        layout->addLayout(form);
        layout->addWidget(makeInfo(page, QStringLiteral("默认值：开始截图 Ctrl+1，贴出剪贴板图片 Ctrl+2，恢复最近关闭的贴图 Ctrl+3。")));
        layout->addWidget(makeInfo(page, QStringLiteral("贴图窗口内的快捷键（Ctrl+C、Ctrl+S、Ctrl+Shift+S、L、T、Esc、Ctrl+D、方向键）为固定键位，不在此处修改。")));
        finishPage(SecHotkeys, page, layout);
    }

    // ================= 关于与数据 =================
    {
        auto pagePair = makePage(QStringLiteral("关于与数据"));
        QWidget *page = pagePair.first;
        QVBoxLayout *layout = pagePair.second;

        auto *product = new QLabel(qtshot::AppInfo::productName(), page);
        QFont pf = product->font();
        pf.setBold(true);
        if (pf.pointSizeF() > 0)
            pf.setPointSizeF(pf.pointSizeF() * 1.25);
        product->setFont(pf);
        layout->addWidget(product);

        auto *infoGrid = new QFormLayout;
        infoGrid->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        infoGrid->setHorizontalSpacing(12);
        infoGrid->setVerticalSpacing(6);
        auto *versionValue = new QLabel(qtshot::AppInfo::version(), page);
        versionValue->setObjectName(QStringLiteral("versionValueLabel"));
        versionValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
        infoGrid->addRow(QStringLiteral("版本："), versionValue);
        auto *buildValue = new QLabel(qtshot::AppInfo::buildLabel(), page);
        buildValue->setObjectName(QStringLiteral("buildValueLabel"));
        buildValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
        infoGrid->addRow(QStringLiteral("构建："), buildValue);
        auto *platformValue = new QLabel(QStringLiteral("Windows（%1）").arg(QSysInfo::prettyProductName()), page);
        platformValue->setObjectName(QStringLiteral("platformValueLabel"));
        platformValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
        infoGrid->addRow(QStringLiteral("平台："), platformValue);
        layout->addLayout(infoGrid);

        layout->addSpacing(8);
        auto *dataTitle = new QLabel(QStringLiteral("数据目录："), page);
        layout->addWidget(dataTitle);
        dataDirLabel = new QLabel(page);
        dataDirLabel->setObjectName(QStringLiteral("dataDirLabel"));
        dataDirLabel->setWordWrap(true);
        dataDirLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        dataTitle->setBuddy(dataDirLabel);
        layout->addWidget(dataDirLabel);
        layout->addWidget(makeInfo(page, QStringLiteral("设置、贴图数据库与贴图 PNG 缓存均保存在此目录下。")));

        historyCountAboutLabel = new QLabel(page);
        historyCountAboutLabel->setObjectName(QStringLiteral("historyCountAboutLabel"));
        layout->addWidget(historyCountAboutLabel);

        auto *dataButtons = new QHBoxLayout;
        openDataDirButton = new QPushButton(QStringLiteral("打开数据目录"), page);
        openDataDirButton->setObjectName(QStringLiteral("openDataDirButton"));
        openDataDirButton->setAutoDefault(false);
        clearHistoryButton = new QPushButton(QStringLiteral("清空历史…"), page);
        clearHistoryButton->setObjectName(QStringLiteral("clearHistoryButton"));
        clearHistoryButton->setAutoDefault(false);
        resetDefaultsButton = new QPushButton(QStringLiteral("恢复默认设置…"), page);
        resetDefaultsButton->setObjectName(QStringLiteral("resetDefaultsButton"));
        resetDefaultsButton->setAutoDefault(false);
        dataButtons->addWidget(openDataDirButton);
        dataButtons->addWidget(clearHistoryButton);
        dataButtons->addWidget(resetDefaultsButton);
        dataButtons->addStretch(1);
        layout->addLayout(dataButtons);

        layout->addWidget(makeInfo(page, QStringLiteral("清空历史只删除已关闭贴图的历史记录与缓存图片，不会关闭当前活动贴图，也不会删除你另存的文件。")));
        layout->addWidget(makeInfo(page, QStringLiteral("恢复默认设置只重置本软件的设置项；不会清空贴图历史，不会删除已保存文件或当前活动贴图。")));
        finishPage(SecAbout, page, layout);
    }

    // ---- signals ----
    QObject::connect(autoStartCheck, &QCheckBox::toggled, q, [this](bool checked) { onAutoStartToggled(checked); });
    QObject::connect(onboardingButton, &QPushButton::clicked, q, [this] {
        if (q->isVisible())
            setFeedback(SecGeneral, QStringLiteral("已请求重新显示使用引导。"), false);
        emit q->onboardingRequested();
    });
    QObject::connect(magnifierCheck, &QCheckBox::toggled, q, [this](bool checked) {
        onBoolToggled(magnifierCheck, checked, SecCapture, &qtshot::AppSettings::magnifier,
                      QStringLiteral("已开启截图放大镜。"), QStringLiteral("已关闭截图放大镜。"));
    });
    QObject::connect(restoreOnStartupCheck, &QCheckBox::toggled, q, [this](bool checked) {
        onBoolToggled(restoreOnStartupCheck, checked, SecPin, &qtshot::AppSettings::restoreOnStartup,
                      QStringLiteral("已开启启动时恢复未关闭的贴图。"), QStringLiteral("已关闭启动恢复：退出时未关闭的贴图将转入历史，可用 Ctrl+3 找回。"));
    });
    QObject::connect(rememberSaveDirCheck, &QCheckBox::toggled, q, [this](bool checked) {
        onBoolToggled(rememberSaveDirCheck, checked, SecSave, &qtshot::AppSettings::rememberSaveDir,
                      QStringLiteral("已开启：手动保存将记住上次成功保存的目录。"), QStringLiteral("已关闭：手动保存默认使用系统图片目录。"));
    });

    QObject::connect(historyLimitSpin, QOverload<int>::of(&QSpinBox::valueChanged), q,
                     [this](int value) { onHistoryLimitChanged(value); });
    QObject::connect(quickSaveFormatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), q,
                     [this](int index) { onFormatChanged(index); });
    QObject::connect(chooseQuickSaveDirButton, &QPushButton::clicked, q, [this] { onChooseQuickSaveDir(); });
    QObject::connect(defaultQuickSaveDirButton, &QPushButton::clicked, q, [this] { onDefaultQuickSaveDir(); });

    QObject::connect(colorButton, &QPushButton::clicked, q, [this] {
        const QColor chosen = QColorDialog::getColor(styleColor, q, QStringLiteral("选择默认标注颜色"));
        if (!chosen.isValid())
            return;
        qtshot::AppSettings candidate = currentSettings();
        candidate.style.color = chosen;
        if (applyUpdate(candidate, QStringLiteral("默认标注颜色已更新为 %1。").arg(chosen.name()), SecAnnotation)) {
            styleColor = chosen;
            updateColorButtons();
        }
    });
    QObject::connect(solidColorButton, &QPushButton::clicked, q, [this] {
        const QColor chosen = QColorDialog::getColor(styleSolidColor, q, QStringLiteral("选择遮挡/实心填充颜色"));
        if (!chosen.isValid())
            return;
        qtshot::AppSettings candidate = currentSettings();
        candidate.style.solidColor = chosen;
        if (applyUpdate(candidate, QStringLiteral("遮挡/实心填充颜色已更新为 %1。").arg(chosen.name()), SecAnnotation)) {
            styleSolidColor = chosen;
            updateColorButtons();
        }
    });

    const auto connectStyleCombo = [this](QComboBox *combo, int qtshot::StyleDefaults::*member, const QString &title) {
        QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), q, [this, combo, member, title](int index) {
            if (updating || index < 0)
                return;
            const int value = combo->itemData(index).toInt();
            qtshot::AppSettings candidate = currentSettings();
            if (candidate.style.*member == value)
                return;
            candidate.style.*member = value;
            if (!applyUpdate(candidate, QStringLiteral("%1已更新为 %2 px。").arg(title).arg(value), SecAnnotation)) {
                const QSignalBlocker b(combo);
                combo->setCurrentIndex(qMax(0, combo->findData(currentSettings().style.*member)));
            }
        });
    };
    connectStyleCombo(lineWidthCombo, &qtshot::StyleDefaults::lineWidth, QStringLiteral("默认线条宽度"));
    connectStyleCombo(fontSizeCombo, &qtshot::StyleDefaults::fontSize, QStringLiteral("默认文本字号"));
    connectStyleCombo(numberDiameterCombo, &qtshot::StyleDefaults::numberDiameter, QStringLiteral("默认序号直径"));

    for (int i = 0; i < 3; ++i) {
        QObject::connect(hotkeyEdits[i], &QKeySequenceEdit::editingFinished, q, [this, i] { onHotkeyEdited(i); });
    }

    QObject::connect(resetDefaultsButton, &QPushButton::clicked, q, [this] { onResetDefaults(); });
    QObject::connect(clearHistoryButton, &QPushButton::clicked, q, [this] { onClearHistory(); });
    QObject::connect(openDataDirButton, &QPushButton::clicked, q, [this] { onOpenDataDir(); });

    sectionList->setCurrentRow(SecGeneral);
    stack->setCurrentIndex(SecGeneral);
    clearFeedback();
}

SettingsDialog::SettingsDialog(SettingsStore *store,
                               qtshot::IGlobalHotkeyService *hotkeys,
                               qtshot::IAutoStartService *autoStart,
                               QWidget *parent)
    : QDialog(parent)
    , d(new Private)
{
    d->q = this;
    d->store = store;
    d->hotkeys = hotkeys;
    d->autoStart = autoStart;
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    d->buildUi();
    d->refreshAll();
}

SettingsDialog::~SettingsDialog()
{
    delete d;
    d = nullptr;
}

void SettingsDialog::showAndRaise()
{
    d->refreshAll();
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();
    if (d->sectionList)
        d->sectionList->setFocus(Qt::ActiveWindowFocusReason);
}

void SettingsDialog::setHistoryCountProvider(std::function<int()> provider)
{
    d->historyCountProvider = std::move(provider);
    if (d->historyInfoLabel)
        d->refreshHistoryLabels();
}

void SettingsDialog::showEvent(QShowEvent *event)
{
    d->refreshAll();
    QDialog::showEvent(event);
}
