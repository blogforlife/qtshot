#include "platform/win/HotkeyMapping.h"

#include <QKeyCombination>
#include <QKeySequence>
#include <QString>
#include <QStringList>

#include <windows.h>

namespace qtshot::hotkeys {
namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

bool isModifierKey(Qt::Key key)
{
    switch (key) {
    case Qt::Key_Control:
    case Qt::Key_Shift:
    case Qt::Key_Alt:
    case Qt::Key_Meta:
    case Qt::Key_AltGr:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
        return true;
    default:
        return false;
    }
}

quint32 virtualKeyForQtKey(Qt::Key key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return static_cast<quint32>(key); // ASCII 'A'..'Z' == VK_A..VK_Z
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return static_cast<quint32>(key); // ASCII '0'..'9' == VK_0..VK_9
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return static_cast<quint32>(VK_F1 + (key - Qt::Key_F1));

    switch (key) {
    case Qt::Key_Escape: return VK_ESCAPE;
    case Qt::Key_Tab: return VK_TAB;
    case Qt::Key_Backspace: return VK_BACK;
    case Qt::Key_Return:
    case Qt::Key_Enter: return VK_RETURN;
    case Qt::Key_Insert: return VK_INSERT;
    case Qt::Key_Delete: return VK_DELETE;
    case Qt::Key_Pause: return VK_PAUSE;
    case Qt::Key_Print: return VK_SNAPSHOT;
    case Qt::Key_Home: return VK_HOME;
    case Qt::Key_End: return VK_END;
    case Qt::Key_Left: return VK_LEFT;
    case Qt::Key_Up: return VK_UP;
    case Qt::Key_Right: return VK_RIGHT;
    case Qt::Key_Down: return VK_DOWN;
    case Qt::Key_PageUp: return VK_PRIOR;
    case Qt::Key_PageDown: return VK_NEXT;
    case Qt::Key_CapsLock: return VK_CAPITAL;
    case Qt::Key_NumLock: return VK_NUMLOCK;
    case Qt::Key_ScrollLock: return VK_SCROLL;
    case Qt::Key_Space: return VK_SPACE;
    case Qt::Key_Menu: return VK_APPS;

    // Punctuation / OEM keys (US layout positions; independent of shift state).
    case Qt::Key_Minus: return VK_OEM_MINUS;
    case Qt::Key_Equal: return VK_OEM_PLUS;
    case Qt::Key_Comma: return VK_OEM_COMMA;
    case Qt::Key_Period: return VK_OEM_PERIOD;
    case Qt::Key_Slash: return VK_OEM_2;
    case Qt::Key_Semicolon: return VK_OEM_1;
    case Qt::Key_Apostrophe: return VK_OEM_7;
    case Qt::Key_BracketLeft: return VK_OEM_4;
    case Qt::Key_BracketRight: return VK_OEM_6;
    case Qt::Key_Backslash: return VK_OEM_5;
    case Qt::Key_QuoteLeft: return VK_OEM_3;

    // Shifted punctuation on the main keyboard block. QKeySequence folds the
    // produced character into the key (e.g. Shift+8 -> '*'); map those back to
    // their physical main-block key so RegisterHotKey watches the right key.
    case Qt::Key_Asterisk: return static_cast<quint32>('8');
    case Qt::Key_Plus: return VK_OEM_PLUS;
    case Qt::Key_Underscore: return VK_OEM_MINUS;
    case Qt::Key_AsciiTilde: return VK_OEM_3;
    case Qt::Key_Bar: return VK_OEM_5;
    case Qt::Key_Colon: return VK_OEM_1;
    case Qt::Key_Question: return VK_OEM_2;
    case Qt::Key_Greater: return VK_OEM_PERIOD;
    case Qt::Key_Less: return VK_OEM_COMMA;
    case Qt::Key_BraceLeft: return VK_OEM_4;
    case Qt::Key_BraceRight: return VK_OEM_6;
    case Qt::Key_QuoteDbl: return VK_OEM_7;
    case Qt::Key_Exclam: return static_cast<quint32>('1');
    case Qt::Key_At: return static_cast<quint32>('2');
    case Qt::Key_NumberSign: return static_cast<quint32>('3');
    case Qt::Key_Dollar: return static_cast<quint32>('4');
    case Qt::Key_Percent: return static_cast<quint32>('5');
    case Qt::Key_AsciiCircum: return static_cast<quint32>('6');
    case Qt::Key_Ampersand: return static_cast<quint32>('7');
    case Qt::Key_ParenLeft: return static_cast<quint32>('9');
    case Qt::Key_ParenRight: return static_cast<quint32>('0');
    default: break;
    }

    switch (key) {
    case Qt::Key_VolumeUp: return VK_VOLUME_UP;
    case Qt::Key_VolumeDown: return VK_VOLUME_DOWN;
    case Qt::Key_VolumeMute: return VK_VOLUME_MUTE;
    case Qt::Key_MediaNext: return VK_MEDIA_NEXT_TRACK;
    case Qt::Key_MediaPrevious: return VK_MEDIA_PREV_TRACK;
    case Qt::Key_MediaStop: return VK_MEDIA_STOP;
    case Qt::Key_MediaPlay:
    case Qt::Key_MediaTogglePlayPause: return VK_MEDIA_PLAY_PAUSE;
    default: return 0;
    }
}

QString keyTextForVirtualKey(quint32 vk)
{
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        return QString(QChar(static_cast<char16_t>(vk)));
    if (vk >= VK_F1 && vk <= VK_F24)
        return QStringLiteral("F%1").arg(int(vk - VK_F1 + 1));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return QStringLiteral("Num%1").arg(int(vk - VK_NUMPAD0));

    switch (vk) {
    case VK_ESCAPE: return QStringLiteral("Esc");
    case VK_TAB: return QStringLiteral("Tab");
    case VK_BACK: return QStringLiteral("Backspace");
    case VK_RETURN: return QStringLiteral("Enter");
    case VK_INSERT: return QStringLiteral("Insert");
    case VK_DELETE: return QStringLiteral("Delete");
    case VK_PAUSE: return QStringLiteral("Pause");
    case VK_SNAPSHOT: return QStringLiteral("PrintScreen");
    case VK_HOME: return QStringLiteral("Home");
    case VK_END: return QStringLiteral("End");
    case VK_LEFT: return QStringLiteral("Left");
    case VK_UP: return QStringLiteral("Up");
    case VK_RIGHT: return QStringLiteral("Right");
    case VK_DOWN: return QStringLiteral("Down");
    case VK_PRIOR: return QStringLiteral("PageUp");
    case VK_NEXT: return QStringLiteral("PageDown");
    case VK_CAPITAL: return QStringLiteral("CapsLock");
    case VK_NUMLOCK: return QStringLiteral("NumLock");
    case VK_SCROLL: return QStringLiteral("ScrollLock");
    case VK_SPACE: return QStringLiteral("Space");
    case VK_APPS: return QStringLiteral("Menu");
    case VK_OEM_MINUS: return QStringLiteral("-");
    case VK_OEM_PLUS: return QStringLiteral("=");
    case VK_OEM_COMMA: return QStringLiteral(",");
    case VK_OEM_PERIOD: return QStringLiteral(".");
    case VK_OEM_2: return QStringLiteral("/");
    case VK_OEM_1: return QStringLiteral(";");
    case VK_OEM_7: return QStringLiteral("'");
    case VK_OEM_4: return QStringLiteral("[");
    case VK_OEM_6: return QStringLiteral("]");
    case VK_OEM_5: return QStringLiteral("\\");
    case VK_OEM_3: return QStringLiteral("`");
    case VK_MULTIPLY: return QStringLiteral("Num*");
    case VK_ADD: return QStringLiteral("Num+");
    case VK_SUBTRACT: return QStringLiteral("Num-");
    case VK_DIVIDE: return QStringLiteral("Num/");
    case VK_DECIMAL: return QStringLiteral("Num.");
    case VK_VOLUME_UP: return QStringLiteral("VolumeUp");
    case VK_VOLUME_DOWN: return QStringLiteral("VolumeDown");
    case VK_VOLUME_MUTE: return QStringLiteral("VolumeMute");
    case VK_MEDIA_NEXT_TRACK: return QStringLiteral("MediaNext");
    case VK_MEDIA_PREV_TRACK: return QStringLiteral("MediaPrevious");
    case VK_MEDIA_STOP: return QStringLiteral("MediaStop");
    case VK_MEDIA_PLAY_PAUSE: return QStringLiteral("MediaPlayPause");
    default:
        return QStringLiteral("VK_%1").arg(vk, 2, 16, QLatin1Char('0')).toUpper();
    }
}

} // namespace

QString actionName(HotkeyAction action)
{
    switch (action) {
    case HotkeyAction::Screenshot: return QStringLiteral("截图");
    case HotkeyAction::PinClipboard: return QStringLiteral("贴图");
    case HotkeyAction::RestoreLastPin: return QStringLiteral("恢复上次贴图");
    }
    return QStringLiteral("未知操作");
}

bool sequenceToChord(const QKeySequence &sequence, HotkeyChord *chord, QString *error)
{
    if (error)
        error->clear();
    if (!chord) {
        setError(error, QStringLiteral("内部错误：未提供热键映射缓冲区。"));
        return false;
    }
    *chord = HotkeyChord();

    if (sequence.isEmpty()) {
        setError(error, QStringLiteral("热键为空，请设置一个按键组合。"));
        return false;
    }
    if (sequence.count() != 1) {
        setError(error, QStringLiteral("热键必须是单次按键组合（不支持多步序列，如 Ctrl+K, Ctrl+C）。"));
        return false;
    }

    const QKeyCombination combination = sequence[0];
    const Qt::KeyboardModifiers qtModifiers = combination.keyboardModifiers();
    const Qt::Key key = combination.key();

    quint32 modifiers = 0;
    if (qtModifiers.testFlag(Qt::ControlModifier))
        modifiers |= MOD_CONTROL;
    if (qtModifiers.testFlag(Qt::AltModifier))
        modifiers |= MOD_ALT;
    if (qtModifiers.testFlag(Qt::ShiftModifier))
        modifiers |= MOD_SHIFT;
    if (qtModifiers.testFlag(Qt::MetaModifier))
        modifiers |= MOD_WIN;

    if (modifiers == 0) {
        setError(error, QStringLiteral("热键必须至少包含一个修饰键（Ctrl、Alt、Shift 或 Win）。"));
        return false;
    }
    if (key == Qt::Key_unknown || key == 0) {
        setError(error, QStringLiteral("热键不包含有效的按键，请设置一个按键组合。"));
        return false;
    }
    if (isModifierKey(key)) {
        setError(error, QStringLiteral("热键必须包含一个非修饰键（不能只按修饰键）。"));
        return false;
    }

    const quint32 virtualKey = virtualKeyForQtKey(key);
    if (virtualKey == 0) {
        setError(error, QStringLiteral("不支持的按键（Qt 键值 0x%1），请换用字母、数字、F1–F24 或常见导航键。")
                            .arg(static_cast<uint>(key), 0, 16));
        return false;
    }

    chord->modifiers = modifiers;
    chord->virtualKey = virtualKey;
    return true;
}

bool sequencesToChords(const std::array<QKeySequence, kHotkeyCount> &sequences,
                       HotkeySet *outChords, QString *error)
{
    if (error)
        error->clear();
    if (!outChords) {
        setError(error, QStringLiteral("内部错误：未提供热键映射缓冲区。"));
        return false;
    }
    *outChords = HotkeySet{};

    static constexpr std::array<HotkeyAction, kHotkeyCount> kActions = {
        HotkeyAction::Screenshot, HotkeyAction::PinClipboard, HotkeyAction::RestoreLastPin};

    HotkeySet chords{};
    for (int i = 0; i < kHotkeyCount; ++i) {
        QString detail;
        if (!sequenceToChord(sequences.at(static_cast<size_t>(i)), &chords[static_cast<size_t>(i)], &detail)) {
            setError(error, QStringLiteral("%1热键无效：%2").arg(actionName(kActions[static_cast<size_t>(i)]), detail));
            return false;
        }
    }
    for (int i = 0; i < kHotkeyCount; ++i) {
        for (int j = i + 1; j < kHotkeyCount; ++j) {
            if (chords[static_cast<size_t>(i)] == chords[static_cast<size_t>(j)]) {
                setError(error, QStringLiteral("热键冲突：“%1”和“%2”使用了相同的按键（%3），请为每个操作设置不同的组合。")
                                    .arg(actionName(kActions[static_cast<size_t>(i)]),
                                         actionName(kActions[static_cast<size_t>(j)]),
                                         chordToText(chords[static_cast<size_t>(i)])));
                return false;
            }
        }
    }
    *outChords = chords;
    return true;
}

QString chordToText(const HotkeyChord &chord)
{
    QStringList parts;
    if (chord.modifiers & MOD_CONTROL)
        parts << QStringLiteral("Ctrl");
    if (chord.modifiers & MOD_ALT)
        parts << QStringLiteral("Alt");
    if (chord.modifiers & MOD_SHIFT)
        parts << QStringLiteral("Shift");
    if (chord.modifiers & MOD_WIN)
        parts << QStringLiteral("Win");
    if (chord.virtualKey != 0)
        parts << keyTextForVirtualKey(chord.virtualKey);
    else
        parts << QStringLiteral("(未设置)");
    return parts.join(QLatin1Char('+'));
}

} // namespace qtshot::hotkeys
