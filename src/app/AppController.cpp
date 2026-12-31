#include "AppController.h"

#include "AppIcon.h"
#include "OnboardingDialog.h"

#include "contracts/AppPaths.h"
#include "contracts/Canvas.h"
#include "contracts/Overlay.h"
#include "pin/PinManager.h"
#include "platform/win/AutoStartService.h"
#include "platform/win/ClipboardService.h"
#include "platform/win/GlobalHotkeyService.h"
#include "platform/win/WinScreenService.h"
#include "platform/win/WinWindowEnumerator.h"
#include "settings/SettingsDialog.h"
#include "settings/SettingsStore.h"

#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace qtshot {

namespace {

// WinWindowEnumerator is a plain interface implementation. This QObject
// adapter makes the controller its owner, so its lifetime ends with the other
// controller children instead of being freed before their destructors run.
class OwnedWindowEnumerator final : public QObject, public IWindowEnumerator
{
public:
    explicit OwnedWindowEnumerator(QObject *parent)
        : QObject(parent), m_impl(std::make_unique<WinWindowEnumerator>())
    {
    }

    QVector<WindowCandidate> candidatesAt(const QPointF &globalLogical,
                                          const QString &targetMonitorId) const override
    {
        return m_impl->candidatesAt(globalLogical, targetMonitorId);
    }

private:
    std::unique_ptr<WinWindowEnumerator> m_impl;
};

QString withHotkey(const QString &label, const QKeySequence &sequence)
{
    const QString text = sequence.toString(QKeySequence::NativeText);
    return text.isEmpty() ? label : QStringLiteral("%1  (%2)").arg(label, text);
}

QString errorOr(const QString &error, const QString &fallback)
{
    return error.isEmpty() ? fallback : error;
}

} // namespace

class AppController::Private
{
public:
    AppController *q = nullptr;

    SettingsStore *settingsStore = nullptr;
    WinScreenService *screens = nullptr;
    OwnedWindowEnumerator *windows = nullptr;
    ClipboardService *clipboard = nullptr;
    GlobalHotkeyService *hotkeys = nullptr;
    AutoStartService *autoStart = nullptr;

    ImageOutputService *imageOutput = nullptr;
    OutputController *output = nullptr;
    PinManager *pins = nullptr;
    ScreenshotSessionController *session = nullptr;

    QSystemTrayIcon *tray = nullptr;
    QMenu *trayMenu = nullptr;
    QAction *actScreenshot = nullptr;
    QAction *actPinClipboard = nullptr;
    QAction *actRestorePin = nullptr;
    QAction *actSettings = nullptr;
    QAction *actOnboarding = nullptr;
    QAction *actQuit = nullptr;
    QElapsedTimer trayClickGate;

    QPointer<SettingsDialog> settingsDialog;
    QPointer<OnboardingDialog> onboarding;

    bool settingsDirtyDuringSession = false;
    bool quitting = false;

    ~Private()
    {
        if (tray)
            tray->setContextMenu(nullptr);
        delete settingsDialog.data();
        delete onboarding.data();
        delete trayMenu;
    }

    void showNotice(const QString &text, QSystemTrayIcon::MessageIcon icon = QSystemTrayIcon::Information)
    {
        if (quitting || text.isEmpty())
            return;
        if (tray && tray->isVisible()) {
            tray->showMessage(QStringLiteral("QtShot"), text, icon, 4500);
            return;
        }
        // Construction can emit an error before the tray icon has entered the
        // notification area. Retry once after the event loop has started.
        QTimer::singleShot(800, q, [this, text, icon] {
            if (!quitting && tray && tray->isVisible())
                tray->showMessage(QStringLiteral("QtShot"), text, icon, 4500);
        });
    }

    void refreshActions()
    {
        const AppSettings s = settingsStore->settings();
        const bool idle = !session || !session->isActive();

        actScreenshot->setText(withHotkey(QStringLiteral("截图"), s.hotkeyScreenshot));
        actPinClipboard->setText(withHotkey(QStringLiteral("贴出剪贴板图片"), s.hotkeyPinClipboard));
        actRestorePin->setText(withHotkey(QStringLiteral("恢复最近关闭的贴图"), s.hotkeyRestorePin));

        actScreenshot->setEnabled(idle);
        actPinClipboard->setEnabled(idle && clipboard && clipboard->hasImage());
        actRestorePin->setEnabled(idle && pins && pins->canRestore());
    }

    void updateTrayText()
    {
        if (!tray)
            return;
        const AppSettings s = settingsStore->settings();
        tray->setToolTip(QStringLiteral("%1 %2\n截图 %3  ·  贴图 %4  ·  恢复 %5")
                             .arg(AppInfo::productName(), AppInfo::version())
                             .arg(s.hotkeyScreenshot.toString(QKeySequence::NativeText),
                                  s.hotkeyPinClipboard.toString(QKeySequence::NativeText),
                                  s.hotkeyRestorePin.toString(QKeySequence::NativeText)));
    }

    void applySettings()
    {
        const AppSettings s = settingsStore->settings();
        QString error;

        if (hotkeys) {
            if (!hotkeys->setHotkeys(s.hotkeyScreenshot, s.hotkeyPinClipboard, s.hotkeyRestorePin, &error))
                showNotice(QStringLiteral("快捷键注册失败：%1").arg(errorOr(error, QStringLiteral("快捷键已被占用"))),
                           QSystemTrayIcon::Warning);
        }

        if (autoStart) {
            QString autoError;
            const bool registered = autoStart->isEnabled(&autoError);
            if (registered != s.autoStart) {
                if (!autoStart->setEnabled(s.autoStart, &autoError) && !autoError.isEmpty())
                    showNotice(QStringLiteral("开机启动设置失败：%1").arg(autoError), QSystemTrayIcon::Warning);
            }
        }

        if (session) {
            session->setMagnifierEnabled(s.magnifier);
            session->setStyleDefaults(s.style);
        }

        if (imageOutput) {
            const QString quickDir = s.quickSaveDir.isEmpty() ? AppPaths::defaultQuickSaveDir() : s.quickSaveDir;
            const QString saveStart = (s.rememberSaveDir && !s.lastSaveDir.isEmpty())
                                          ? s.lastSaveDir
                                          : AppPaths::defaultManualSaveDir();
            imageOutput->setQuickSaveDir(quickDir);
            imageOutput->setLastSaveDir(saveStart);
            imageOutput->setQuickSaveFormat(s.quickSaveFormat);
        }

        if (pins)
            pins->applySettings();

        refreshActions();
        updateTrayText();
    }

    void openDataDir()
    {
        const QString dir = AppPaths::dataDir();
        if (!QDir().mkpath(dir)) {
            showNotice(QStringLiteral("无法创建数据目录：%1").arg(QDir::toNativeSeparators(dir)),
                       QSystemTrayIcon::Warning);
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
            showNotice(QStringLiteral("无法打开数据目录，请手动前往：%1").arg(QDir::toNativeSeparators(dir)),
                       QSystemTrayIcon::Warning);
    }

    void ensureSettingsDialog()
    {
        if (settingsDialog)
            return;

        settingsDialog = new SettingsDialog(settingsStore, hotkeys, autoStart);
        settingsDialog->setHistoryCountProvider([pins = pins] {
            return pins ? pins->historyCount() : 0;
        });
        QObject::connect(settingsDialog.data(), &SettingsDialog::openDataDirRequested, q, [this] {
            openDataDir();
        });
        QObject::connect(settingsDialog.data(), &SettingsDialog::onboardingRequested, q, [this] {
            q->showOnboarding();
        });
    }
};

AppController::AppController(QObject *parent)
    : QObject(parent), d(new Private)
{
    d->q = this;
    d->settingsStore = new SettingsStore(this);
    d->screens = new WinScreenService(this);
    d->windows = new OwnedWindowEnumerator(this);
    d->clipboard = new ClipboardService();
    d->hotkeys = new GlobalHotkeyService(this);
    d->autoStart = new AutoStartService();

    const AppSettings initial = d->settingsStore->settings();
    const QString quickDir = initial.quickSaveDir.isEmpty() ? AppPaths::defaultQuickSaveDir() : initial.quickSaveDir;
    d->imageOutput = new ImageOutputService(d->clipboard, quickDir, this);
    d->output = new OutputController(d->imageOutput, this);
    d->pins = new PinManager(d->screens, d->clipboard, d->imageOutput, d->settingsStore, this);

    ScreenshotDependencies deps;
    deps.screens = d->screens;
    deps.windows = d->windows;
    deps.hotkeys = d->hotkeys;
    deps.output = d->output;
    deps.pins = d->pins;
    d->session = new ScreenshotSessionController(deps, this);

    // Tray entry points. The shortcut is shown in the label instead of being
    // registered on QAction: global registration lives exclusively in the
    // hotkey service, so a menu click cannot bypass its suspend/rebind logic.
    d->tray = new QSystemTrayIcon(makeAppIcon(), this);
    d->trayMenu = new QMenu();
    d->actScreenshot = d->trayMenu->addAction(QStringLiteral("截图"));
    d->actPinClipboard = d->trayMenu->addAction(QStringLiteral("贴出剪贴板图片"));
    d->actRestorePin = d->trayMenu->addAction(QStringLiteral("恢复最近关闭的贴图"));
    d->trayMenu->addSeparator();
    d->actSettings = d->trayMenu->addAction(QStringLiteral("设置..."));
    d->actOnboarding = d->trayMenu->addAction(QStringLiteral("使用引导..."));
    d->trayMenu->addSeparator();
    d->actQuit = d->trayMenu->addAction(QStringLiteral("退出 QtShot"));
    d->tray->setContextMenu(d->trayMenu);
    d->updateTrayText();

    QObject::connect(d->actScreenshot, &QAction::triggered, this, [this] {
        QTimer::singleShot(120, this, [this] { startScreenshot(TriggerOrigin::Tray); });
    });
    QObject::connect(d->actPinClipboard, &QAction::triggered, this, [this] {
        QTimer::singleShot(120, this, [this] { pinClipboard(); });
    });
    QObject::connect(d->actRestorePin, &QAction::triggered, this, [this] {
        QTimer::singleShot(120, this, [this] { restoreLastPin(); });
    });
    QObject::connect(d->actSettings, &QAction::triggered, this, [this] {
        QTimer::singleShot(120, this, [this] { showSettings(); });
    });
    QObject::connect(d->actOnboarding, &QAction::triggered, this, [this] {
        QTimer::singleShot(120, this, [this] { showOnboarding(); });
    });
    QObject::connect(d->actQuit, &QAction::triggered, this, [this] { prepareForQuit(); });

    QObject::connect(d->trayMenu, &QMenu::aboutToShow, this, [this] { d->refreshActions(); });
    QObject::connect(d->tray, &QSystemTrayIcon::activated, this,
                     [this](QSystemTrayIcon::ActivationReason reason) {
                         if (reason != QSystemTrayIcon::Trigger &&
                             reason != QSystemTrayIcon::DoubleClick)
                             return;
                         if (d->trayClickGate.isValid() && d->trayClickGate.elapsed() < 400)
                             return;
                         d->trayClickGate.start();
                         QTimer::singleShot(120, this, [this] { startScreenshot(TriggerOrigin::Tray); });
                     });

    QObject::connect(d->hotkeys, &GlobalHotkeyService::activated, this,
                     [this](HotkeyAction action) {
                         switch (action) {
                         case HotkeyAction::Screenshot:
                             startScreenshot(TriggerOrigin::Hotkey);
                             break;
                         case HotkeyAction::PinClipboard:
                             pinClipboard();
                             break;
                         case HotkeyAction::RestoreLastPin:
                             restoreLastPin();
                             break;
                         }
                     });
    QObject::connect(d->hotkeys, &GlobalHotkeyService::registrationFailed, this,
                     [this](const QString &message) {
                         d->showNotice(errorOr(message, QStringLiteral("快捷键注册失败")),
                                       QSystemTrayIcon::Warning);
                     });

    QObject::connect(d->session, &ScreenshotSessionController::sessionStarted, this, [this] {
        d->refreshActions();
    });
    QObject::connect(d->session, &ScreenshotSessionController::sessionEnded, this,
                     [this](bool) {
                         d->refreshActions();
                         if (d->settingsDirtyDuringSession) {
                             d->settingsDirtyDuringSession = false;
                             d->applySettings();
                         }
                     });
    QObject::connect(d->session, &ScreenshotSessionController::noticeRequested, this,
                     [this](const QString &message) { d->showNotice(message); });

    QObject::connect(d->pins, &PinManager::noticeRequested, this, [this](const QString &message) {
        d->showNotice(message);
    });
    QObject::connect(d->pins, &PinManager::errorOccurred, this, [this](const QString &message) {
        d->showNotice(message, QSystemTrayIcon::Warning);
    });
    QObject::connect(d->pins, &PinManager::activeCountChanged, this, [this](int) { d->refreshActions(); });
    QObject::connect(d->pins, &PinManager::historyCountChanged, this, [this](int) { d->refreshActions(); });

    // ImageOutputService records manual saves (and only manual saves) in
    // lastSaveDir; quickSave deliberately leaves it untouched. Mirror that
    // directory into settings when remembering is enabled, and reset it to
    // the system Pictures directory after a manual save when it is disabled.
    QObject::connect(d->imageOutput, &ImageOutputService::saved, this, [this](const QString &path) {
        if (!d->imageOutput || !d->settingsStore)
            return;
        const QString savedDir = QDir::cleanPath(QFileInfo(path).absolutePath());
        const QString manualDir = QDir::cleanPath(d->imageOutput->lastSaveDir());
        if (savedDir.compare(manualDir, Qt::CaseInsensitive) != 0)
            return; // a quick save must not move the manual-save directory

        const AppSettings s = d->settingsStore->settings();
        if (!s.rememberSaveDir) {
            const QString fallback = QDir::cleanPath(AppPaths::defaultManualSaveDir());
            if (manualDir.compare(fallback, Qt::CaseInsensitive) != 0)
                d->imageOutput->setLastSaveDir(fallback);
            return;
        }
        if (QDir::cleanPath(s.lastSaveDir).compare(savedDir, Qt::CaseInsensitive) == 0)
            return;
        AppSettings updated = s;
        updated.lastSaveDir = savedDir;
        QString error;
        if (!d->settingsStore->updateSettings(updated, &error)) {
            d->showNotice(QStringLiteral("无法保存上次保存目录：%1")
                              .arg(errorOr(error, QStringLiteral("设置写入失败"))),
                          QSystemTrayIcon::Warning);
        }
    });

    QObject::connect(d->settingsStore, &SettingsStore::settingsChanged, this, [this] {
        if (d->session && d->session->isActive())
            d->settingsDirtyDuringSession = true;
        else
            d->applySettings();
    });
    // SettingsDialog confirms with the user and then asks the store to announce
    // this request. PinManager::clearHistory is idempotent for an empty history.
    QObject::connect(d->settingsStore, &SettingsStore::historyClearRequested, this, [this] {
        d->pins->clearHistory();
    });

    QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        d->refreshActions();
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (d->onboarding)
            d->onboarding->hide();
        if (d->settingsDialog)
            d->settingsDialog->hide();
    });

    d->applySettings();
    d->pins->restoreAtStartup();
    d->refreshActions();

    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        d->tray->show();
    } else if (QGuiApplication::platformName().startsWith(QStringLiteral("windows"))) {
        QTimer::singleShot(600, this, [this] {
            QMessageBox::warning(nullptr, QStringLiteral("QtShot"),
                                 QStringLiteral("系统托盘当前不可用，托盘入口暂时无法显示。\n"
                                                "全局快捷键仍可使用；若快捷键未能注册，请重新启动 QtShot。"));
        });
    }

    if (!initial.onboarded) {
        QTimer::singleShot(400, this, [this] {
            if (!d->quitting && d->onboarding == nullptr && !d->settingsStore->settings().onboarded)
                showOnboarding();
        });
    }
}

AppController::~AppController()
{
    if (d) {
        if (d->tray)
            d->tray->hide();
        delete d;
        d = nullptr;
    }
}

void AppController::startScreenshot(TriggerOrigin origin)
{
    if (d->quitting)
        return;
    if (d->session->isActive()) {
        d->showNotice(QStringLiteral("截图会话已经开始，请先完成或按 Esc 取消。"));
        return;
    }
    // A settings window or first-run guide should not cover or intercept the
    // overlay. All edits are already committed to the store, so hiding is safe.
    if (d->settingsDialog && d->settingsDialog->isVisible())
        d->settingsDialog->hide();
    if (d->onboarding && d->onboarding->isVisible())
        d->onboarding->hide();
    d->session->start(origin);
}

void AppController::pinClipboard()
{
    if (d->quitting)
        return;
    if (d->session->isActive()) {
        d->showNotice(QStringLiteral("请先完成或取消当前的截图会话。"));
        return;
    }
    QString error;
    if (!d->pins->createPinFromClipboard(QCursor::pos(), &error))
        d->showNotice(errorOr(error, QStringLiteral("无法贴出剪贴板图片：剪贴板中没有图片。")),
                      QSystemTrayIcon::Warning);
    d->refreshActions();
}

void AppController::restoreLastPin()
{
    if (d->quitting)
        return;
    if (d->session->isActive()) {
        d->showNotice(QStringLiteral("请先完成或取消当前的截图会话。"));
        return;
    }
    QString error;
    if (!d->pins->restoreLastClosed(&error))
        d->showNotice(errorOr(error, QStringLiteral("没有可恢复的贴图。")), QSystemTrayIcon::Warning);
    d->refreshActions();
}

void AppController::showSettings()
{
    if (d->quitting)
        return;
    d->ensureSettingsDialog();
    d->settingsDialog->showAndRaise();
}

void AppController::showOnboarding()
{
    if (d->quitting)
        return;
    if (d->onboarding) {
        d->onboarding->startFromBeginning();
        return;
    }
    auto *dialog = new OnboardingDialog();
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setWindowIcon(makeAppIcon());
    d->onboarding = dialog;
    QObject::connect(dialog, &OnboardingDialog::completed, this, [this] {
        AppSettings s = d->settingsStore->settings();
        if (s.onboarded)
            return;
        s.onboarded = true;
        QString error;
        if (!d->settingsStore->updateSettings(s, &error))
            d->showNotice(QStringLiteral("无法保存引导状态：%1").arg(errorOr(error, QStringLiteral("设置写入失败"))),
                          QSystemTrayIcon::Warning);
    });
    QObject::connect(dialog, &QObject::destroyed, this, [this] { d->onboarding = nullptr; });
    dialog->startFromBeginning();
}

void AppController::prepareForQuit()
{
    if (!d || d->quitting)
        return;
    d->quitting = true;

    if (d->session && d->session->isActive())
        d->session->cancel();
    if (d->pins)
        d->pins->prepareForShutdown();
    if (d->settingsDialog)
        d->settingsDialog->close();
    if (d->onboarding)
        d->onboarding->close();
    if (d->tray)
        d->tray->hide();
    QCoreApplication::quit();
}

} // namespace qtshot
