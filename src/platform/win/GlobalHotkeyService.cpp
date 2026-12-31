#include "platform/win/GlobalHotkeyService.h"

#include "platform/win/HotkeyMapping.h"

#include <QCoreApplication>
#include <QKeySequence>
#include <QString>

#include <array>
#include <memory>
#include <optional>
#include <utility>

#include <windows.h>

namespace qtshot {
namespace {

// Native backend: RegisterHotKey / UnregisterHotKey. MOD_NOREPEAT is added at
// registration time only (it is not part of chord identity).
class Win32HotkeyBackend final : public hotkeys::HotkeyBackend {
public:
    bool registerHotkey(int id, const hotkeys::HotkeyChord &chord, QString *error) override
    {
        if (error)
            error->clear();
        if (id <= 0 || id > 0xBFFF) {
            if (error)
                *error = QStringLiteral("热键标识无效。");
            return false;
        }
        if (!chord.isValid()) {
            if (error)
                *error = QStringLiteral("热键参数无效（缺少修饰键或非修饰键）。");
            return false;
        }
        ::SetLastError(ERROR_SUCCESS);
        if (::RegisterHotKey(nullptr, id, chord.modifiers | MOD_NOREPEAT, chord.virtualKey))
            return true;
        const DWORD code = ::GetLastError();
        if (error)
            *error = describeRegisterError(code);
        return false;
    }

    void unregisterHotkey(int id) override
    {
        if (id > 0 && id <= 0xBFFF)
            ::UnregisterHotKey(nullptr, id);
    }

private:
    static QString describeRegisterError(DWORD code)
    {
        switch (code) {
        case ERROR_HOTKEY_ALREADY_REGISTERED:
            return QStringLiteral("该组合已被其他程序注册占用，请换一个组合。");
        case ERROR_ACCESS_DENIED:
            return QStringLiteral("系统拒绝注册该热键（可能与其他程序冲突，或权限不足）。");
        case ERROR_INVALID_WINDOW_HANDLE:
            return QStringLiteral("窗口句柄无效，无法注册热键。");
        case ERROR_INVALID_PARAMETER:
            return QStringLiteral("热键参数无效。");
        case ERROR_SUCCESS:
            return QStringLiteral("系统未能注册该热键（原因未知），请换一个组合。");
        default:
            return QStringLiteral("系统注册热键失败（Win32 错误 %1）。").arg(static_cast<qulonglong>(code));
        }
    }
};

} // namespace

GlobalHotkeyService::GlobalHotkeyService(QObject *parent)
    : GlobalHotkeyService(std::make_unique<Win32HotkeyBackend>(), parent)
{
}

GlobalHotkeyService::GlobalHotkeyService(std::unique_ptr<hotkeys::HotkeyBackend> backend,
                                         QObject *parent)
    : QObject(parent),
      m_backend(backend ? std::move(backend) : std::make_unique<Win32HotkeyBackend>()),
      m_registry(m_backend.get())
{
    if (QCoreApplication::instance()) {
        QCoreApplication::instance()->installNativeEventFilter(this);
        m_filterInstalled = true;
    }
}

GlobalHotkeyService::~GlobalHotkeyService()
{
    // m_registry is destroyed after this body and unregisters via m_backend,
    // which is still alive at that point (members are destroyed in reverse
    // declaration order: m_registry before m_backend).
    if (m_filterInstalled) {
        if (QCoreApplication::instance())
            QCoreApplication::instance()->removeNativeEventFilter(this);
        m_filterInstalled = false;
    }
}

bool GlobalHotkeyService::setHotkeys(const QKeySequence &screenshot,
                                     const QKeySequence &pinClipboard,
                                     const QKeySequence &restoreLastPin, QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();

    const std::array<QKeySequence, hotkeys::kHotkeyCount> sequences = {
        screenshot, pinClipboard, restoreLastPin};
    hotkeys::HotkeySet chords{};
    if (!hotkeys::sequencesToChords(sequences, &chords, err))
        return false;

    if (m_registry.isSuspended()) {
        // Validation still applies; nothing is registered until resume.
        return m_registry.setHotkeys(chords, err);
    }
    if (!QCoreApplication::instance()) {
        *err = QStringLiteral("热键注册失败：应用程序尚未初始化，无法注册全局热键。");
        return false;
    }
    return m_registry.setHotkeys(chords, err);
}

void GlobalHotkeyService::setSuspended(bool suspended)
{
    if (suspended == m_registry.isSuspended())
        return;
    QString error;
    if (suspended) {
        m_registry.setSuspended(true, &error);
        return;
    }
    // Resuming: best-effort re-registration; report partial/total failures.
    m_registry.setSuspended(false, &error);
    if (!error.isEmpty())
        emit registrationFailed(error);
}

bool GlobalHotkeyService::isSuspended() const
{
    return m_registry.isSuspended();
}

bool GlobalHotkeyService::validateSequence(const QKeySequence &sequence, QString *error)
{
    hotkeys::HotkeyChord chord;
    return hotkeys::sequenceToChord(sequence, &chord, error);
}

bool GlobalHotkeyService::validateSequences(const QKeySequence &screenshot,
                                            const QKeySequence &pinClipboard,
                                            const QKeySequence &restoreLastPin,
                                            QString *error)
{
    const std::array<QKeySequence, hotkeys::kHotkeyCount> sequences = {
        screenshot, pinClipboard, restoreLastPin};
    hotkeys::HotkeySet chords{};
    return hotkeys::sequencesToChords(sequences, &chords, error);
}

bool GlobalHotkeyService::nativeEventFilter(const QByteArray &eventType, void *message,
                                            qintptr *result)
{
    Q_UNUSED(result);
    if (eventType != QByteArrayLiteral("windows_generic_MSG")
        && eventType != QByteArrayLiteral("windows_dispatcher_MSG")) {
        return false;
    }
    if (!message)
        return false;
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message != WM_HOTKEY)
        return false;

    const int id = static_cast<int>(msg->wParam);
    const std::optional<HotkeyAction> action = m_registry.actionForId(id);
    if (!action.has_value())
        return false;
    emit activated(*action);
    return true;
}

} // namespace qtshot
