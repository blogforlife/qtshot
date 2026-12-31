#pragma once

#include "contracts/Platform.h"
#include "platform/win/HotkeyRegistry.h"

#include <QAbstractNativeEventFilter>
#include <QObject>

#include <memory>

namespace qtshot {

// Global hotkeys via Win32 RegisterHotKey(nullptr, id, mods, vk) and Qt's
// native event filter (WM_HOTKEY).
//
// - setHotkeys() validates the three sequences (>= 1 modifier + 1 non-modifier
//   key, single chord, no duplicates) and rebinds transactionally: on failure
//   the previous shortcuts remain registered and `error` explains why.
// - setSuspended(true) unregisters all three (e.g. during a screenshot
//   session); setSuspended(false) re-registers the desired set. If that fails,
//   registrationFailed(message) is emitted; successfully registered actions
//   stay active.
// - activated(HotkeyAction) is emitted on the GUI thread for WM_HOTKEY ids
//   owned by this service.
// - Must be created and used on the GUI thread after QCoreApplication exists
//   (before that, RegisterHotKey has no usable message queue and the native
//   event filter cannot be installed).
class GlobalHotkeyService final : public QObject,
                                  public QAbstractNativeEventFilter,
                                  public IGlobalHotkeyService {
    Q_OBJECT
public:
    explicit GlobalHotkeyService(QObject *parent = nullptr);
    // Test seam; takes ownership of `backend`.
    explicit GlobalHotkeyService(std::unique_ptr<hotkeys::HotkeyBackend> backend,
                                 QObject *parent = nullptr);
    ~GlobalHotkeyService() override;

    bool setHotkeys(const QKeySequence &screenshot, const QKeySequence &pinClipboard,
                    const QKeySequence &restoreLastPin, QString *error) override;
    void setSuspended(bool suspended) override;
    bool isSuspended() const override;

    // Stateless validation helpers (exposed for callers/tests).
    static bool validateSequence(const QKeySequence &sequence, QString *error = nullptr);
    static bool validateSequences(const QKeySequence &screenshot,
                                  const QKeySequence &pinClipboard,
                                  const QKeySequence &restoreLastPin,
                                  QString *error = nullptr);

    // QAbstractNativeEventFilter: consumes WM_HOTKEY and emits activated().
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void activated(qtshot::HotkeyAction action);
    void registrationFailed(const QString &message);

private:
    std::unique_ptr<hotkeys::HotkeyBackend> m_backend;
    hotkeys::HotkeyRegistry m_registry;
    bool m_filterInstalled = false;
};

} // namespace qtshot
