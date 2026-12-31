#include "platform/win/SingleInstanceGuard.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QString>
#include <QThread>

#include <windows.h>

namespace qtshot {
namespace {

// Names are derived from a hash of the caller's key, so the mutex and the
// registered window message stay valid Win32 names for arbitrarily long or
// non-ASCII keys while remaining identical across processes using the same key.
QString keyFingerprint(const QString &key)
{
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256)
                                   .toHex()
                                   .left(32));
}

QString mutexNameFor(const QString &key)
{
    return QStringLiteral("Local\\QtShot_Mutex_") + keyFingerprint(key);
}

QString messageNameFor(const QString &key)
{
    return QStringLiteral("QtShot_Activate_") + keyFingerprint(key);
}

LPCWSTR widePtr(const QString &text)
{
    return reinterpret_cast<LPCWSTR>(text.utf16());
}

// Creates an invisible, unowned top-level window. Broadcast messages are
// delivered to top-level windows only, and a tray-only application may not have
// any other top-level window, so this receiver is required for notifyPrimary()
// to reach the primary instance. Qt's event dispatcher runs the native event
// filter for every message retrieved for this thread before dispatch, so the
// window procedure itself is just DefWindowProc.
HWND createReceiverWindow()
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    static const wchar_t *const kClassName = L"QtShotSingleInstanceBroadcastWindow";
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ::DefWindowProcW;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kClassName;
    if (!::RegisterClassExW(&windowClass) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    return ::CreateWindowExW(0, kClassName, L"QtShotSingleInstance", WS_POPUP, 0, 0, 0, 0,
                             nullptr, nullptr, instance, nullptr);
}

} // namespace

SingleInstanceGuard::SingleInstanceGuard(QObject *parent)
    : QObject(parent)
{
}

SingleInstanceGuard::~SingleInstanceGuard()
{
    release();
}

void SingleInstanceGuard::release()
{
    if (m_filterInstalled) {
        if (QCoreApplication::instance())
            QCoreApplication::instance()->removeNativeEventFilter(this);
        m_filterInstalled = false;
    }
    if (m_hwnd) {
        ::DestroyWindow(static_cast<HWND>(m_hwnd));
        m_hwnd = nullptr;
    }
    if (m_mutex) {
        ::CloseHandle(static_cast<HANDLE>(m_mutex));
        m_mutex = nullptr;
    }
    m_primary = false;
    m_messageId = 0;
}

void SingleInstanceGuard::installFilter()
{
    if (m_filterInstalled)
        return;
    if (!QCoreApplication::instance())
        return;
    QCoreApplication::instance()->installNativeEventFilter(this);
    m_filterInstalled = true;
}

bool SingleInstanceGuard::acquire(const QString &key, QString *error)
{
    if (error)
        error->clear();

    if (key.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("单实例保护不可用：实例标识为空。");
        return false;
    }
    if (!QCoreApplication::instance()) {
        if (error)
            *error = QStringLiteral("单实例保护不可用：应用程序尚未初始化。");
        return false;
    }
    if (QThread::currentThread() != QCoreApplication::instance()->thread()) {
        if (error)
            *error = QStringLiteral("单实例保护只能在图形界面线程使用。");
        return false;
    }

    // Re-acquiring replaces any previous claim held by this guard.
    release();
    m_key = key;

    const QString mutexName = mutexNameFor(key);
    ::SetLastError(ERROR_SUCCESS);
    HANDLE mutex = ::CreateMutexW(nullptr, TRUE, widePtr(mutexName));
    if (!mutex) {
        const DWORD code = ::GetLastError();
        if (error)
            *error = QStringLiteral("创建单实例互斥体失败（Win32 错误 %1）。").arg(static_cast<qulonglong>(code));
        return false;
    }
    const bool alreadyExists = (::GetLastError() == ERROR_ALREADY_EXISTS);

    const QString messageName = messageNameFor(key);
    ::SetLastError(ERROR_SUCCESS);
    const UINT messageId = ::RegisterWindowMessageW(widePtr(messageName));
    if (messageId == 0) {
        const DWORD code = ::GetLastError();
        ::CloseHandle(mutex);
        m_key.clear();
        if (error)
            *error = QStringLiteral("注册单实例唤醒消息失败（Win32 错误 %1）。").arg(static_cast<qulonglong>(code));
        return false;
    }

    if (alreadyExists) {
        // Normal second-instance case: not an error, caller broadcasts and exits.
        ::CloseHandle(mutex);
        m_messageId = messageId;
        m_primary = false;
        if (error)
            error->clear();
        return false;
    }

    const HWND receiver = createReceiverWindow();
    if (!receiver) {
        const DWORD code = ::GetLastError();
        ::CloseHandle(mutex);
        m_key.clear();
        m_messageId = 0;
        if (error)
            *error = QStringLiteral("创建单实例唤醒窗口失败（Win32 错误 %1）。").arg(static_cast<qulonglong>(code));
        return false;
    }

    m_mutex = mutex;
    m_hwnd = receiver;
    m_messageId = messageId;
    m_primary = true;
    installFilter();
    if (error)
        error->clear();
    return true;
}

void SingleInstanceGuard::notifyPrimary()
{
    if (m_key.isEmpty())
        return;
    if (m_messageId == 0) {
        const QString messageName = messageNameFor(m_key);
        m_messageId = ::RegisterWindowMessageW(widePtr(messageName));
    }
    if (m_messageId == 0)
        return;
    ::PostMessageW(HWND_BROADCAST, m_messageId, 0, 0);
}

bool SingleInstanceGuard::nativeEventFilter(const QByteArray &eventType, void *message,
                                           qintptr *result)
{
    Q_UNUSED(result);
    if (m_messageId == 0 || !m_primary)
        return false;
    if (eventType != QByteArrayLiteral("windows_generic_MSG")
        && eventType != QByteArrayLiteral("windows_dispatcher_MSG")) {
        return false;
    }
    if (!message)
        return false;
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message != m_messageId)
        return false;
    // Do not consume the broadcast; only the primary instance emits.
    emit activationRequested();
    return false;
}

} // namespace qtshot
