#pragma once

#include <QDialog>
#include <QString>

#include <functional>

class SettingsStore;
class QShowEvent;

namespace qtshot {
class IGlobalHotkeyService;
class IAutoStartService;
}

// Non-modal, single-instance (created once by the caller) seven-section settings
// dialog: 通用 / 截图 / 标注 / 贴图 / 保存 / 快捷键 / 关于与数据.
//
// Apply semantics: every change is validated first, then applied to the
// hotkey/auto-start backends, and only when that succeeds written through
// SettingsStore::updateSettings(). Failures revert the control and show a
// Chinese reason next to the controls. Closing the dialog only hides it.
//
// Signals:
//  - openDataDirRequested(): the app controller opens AppPaths::dataDir() in
//    Explorer. The dialog emits it only after ensuring that directory exists.
//  - historyClearRequested(): emitted after the user confirmed the warning
//    ("不可恢复", default button 取消). The dialog ALSO calls
//    SettingsStore::requestClearHistory(), so wiring either the dialog signal or
//    SettingsStore::historyClearRequested to PinManager::clearHistory works.
//  - onboardingRequested(): "重看使用引导" was pressed; the controller shows
//    its onboarding without resetting any setting or data.
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(SettingsStore *store,
                            qtshot::IGlobalHotkeyService *hotkeys,
                            qtshot::IAutoStartService *autoStart,
                            QWidget *parent = nullptr);
    ~SettingsDialog() override;

    // Shows the existing dialog (creating the native window if needed), brings
    // it to the front and activates it. Repeated calls keep one instance.
    void showAndRaise();

    // Extension: optional live history count used by the 贴图 / 关于与数据 pages
    // and to name the exact number of records that lowering the history limit
    // would evict, e.g.
    //   dialog->setHistoryCountProvider([pinManager] { return pinManager->historyCount(); });
    void setHistoryCountProvider(std::function<int()> provider);

signals:
    void openDataDirRequested();
    void historyClearRequested();
    void onboardingRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    struct Private;
    Private *d = nullptr;

    Q_DISABLE_COPY(SettingsDialog)
};
