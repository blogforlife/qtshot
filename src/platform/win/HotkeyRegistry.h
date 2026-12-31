#pragma once

#include "platform/win/HotkeyMapping.h"

#include <QString>
#include <QVector>

#include <optional>

namespace qtshot::hotkeys {

// Backend seam for RegisterHotKey / UnregisterHotKey. The registry owns ids and
// chord identity; backends only perform the native call. All methods return a
// short Chinese failure reason via `error` (without the action/chord prefix,
// which the registry adds).
class HotkeyBackend {
public:
    virtual ~HotkeyBackend() = default;
    virtual bool registerHotkey(int id, const HotkeyChord &chord, QString *error) = 0;
    virtual void unregisterHotkey(int id) = 0;
};

// Pure transaction logic for global hotkeys (no Qt widgets, no Win32):
//
// - setHotkeys() is all-or-nothing: every new chord is registered (under a
//   fresh id, without releasing any old binding) before old bindings are
//   released. If any registration fails, the newly registered ids are rolled
//   back and the old bindings keep working unchanged.
// - A chord that is already active (same action or another action) is reused
//   instead of being registered twice, so swapping/permuting bindings works.
// - setSuspended(true) unregisters everything but keeps the desired set;
//   setSuspended(false) re-registers the desired set. Re-registration is
//   best-effort per action: chords that can be registered stay active and a
//   Chinese summary of the failures is returned through `error`.
// - The destructor unregisters every active binding.
class HotkeyRegistry {
public:
    explicit HotkeyRegistry(HotkeyBackend *backend);
    ~HotkeyRegistry();

    HotkeyRegistry(const HotkeyRegistry &) = delete;
    HotkeyRegistry &operator=(const HotkeyRegistry &) = delete;

    bool setHotkeys(const HotkeySet &chords, QString *error = nullptr);
    void setSuspended(bool suspended, QString *error = nullptr);
    bool isSuspended() const { return m_suspended; }

    // Which action a native WM_HOTKEY id currently triggers (empty if foreign).
    std::optional<HotkeyAction> actionForId(int id) const;
    int activeCount() const { return m_bindings.size(); }
    // Currently registered chord for an action (only valid when hasBinding()).
    bool hasBinding(HotkeyAction action) const;
    HotkeyChord bindingFor(HotkeyAction action) const;

private:
    struct Binding {
        int id = 0;
        HotkeyChord chord;
        HotkeyAction action = HotkeyAction::Screenshot;
    };

    int allocateId() const;
    int indexOfChord(const HotkeyChord &chord) const;
    int indexOfAction(HotkeyAction action) const;
    void releaseAll();

    HotkeyBackend *m_backend = nullptr;
    QVector<Binding> m_bindings;
    HotkeySet m_desired{};
    bool m_hasDesired = false;
    bool m_suspended = false;
    mutable int m_nextId = 0x4A00;
};

} // namespace qtshot::hotkeys
