#pragma once

#include "contracts/Types.h"

#include <QString>

#include <array>

namespace qtshot::hotkeys {

// Win32 hotkey chord. `modifiers` holds MOD_ALT / MOD_CONTROL / MOD_SHIFT /
// MOD_WIN bits only (MOD_NOREPEAT is added by the Win32 backend at
// registration time and is not part of chord identity).
struct HotkeyChord {
    quint32 modifiers = 0;
    quint32 virtualKey = 0;

    bool isValid() const { return modifiers != 0 && virtualKey != 0; }
    bool operator==(const HotkeyChord &other) const
    {
        return modifiers == other.modifiers && virtualKey == other.virtualKey;
    }
    bool operator!=(const HotkeyChord &other) const { return !(*this == other); }
};

inline constexpr int kHotkeyCount = 3;
using HotkeySet = std::array<HotkeyChord, kHotkeyCount>;

// 截图 / 贴图 / 恢复上次贴图
QString actionName(HotkeyAction action);

// Validates one Qt key sequence and converts it to a Win32 chord.
// Rules: exactly one chord (no multi-stroke sequences), at least one real
// modifier (Ctrl/Alt/Shift/Win), exactly one non-modifier key, and the key must
// be representable as a Win32 virtual key. On failure returns false and writes
// a Chinese reason to `error`; *chord is cleared.
bool sequenceToChord(const QKeySequence &sequence, HotkeyChord *chord,
                     QString *error = nullptr);

// Validates all three sequences (each rule above + no duplicates between
// actions, compared on the normalized Win32 chord). On success fills
// *outChords. On failure returns false, clears *outChords and writes a Chinese
// reason to `error`.
bool sequencesToChords(const std::array<QKeySequence, kHotkeyCount> &sequences,
                       HotkeySet *outChords, QString *error = nullptr);

// Human-readable chord text for messages, e.g. "Ctrl+1".
QString chordToText(const HotkeyChord &chord);

} // namespace qtshot::hotkeys
