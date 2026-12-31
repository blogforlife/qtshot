#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QString>

namespace qtshot {

// Single-instance guard: a session-local named mutex ("Local\\QtShot...") plus
// a registered window message used to wake the primary instance.
//
// Usage in main():
//   SingleInstanceGuard guard;
//   if (!guard.acquire("QtShot")) { guard.notifyPrimary(); return 0; }
//   QObject::connect(&guard, &SingleInstanceGuard::activationRequested, ...);
//
// acquire() returns true when this process created the mutex (primary). If
// another instance holds it, acquire() returns false with an EMPTY error (this
// is a normal condition, not a failure) and the caller should call
// notifyPrimary() and exit. A non-empty error means the mutex/message could not
// be created at all.
//
// notifyPrimary() broadcasts the registered message (PostMessage to
// HWND_BROADCAST). The primary emits activationRequested() from its native
// event filter whenever that message arrives; because it is a broadcast, a
// single notification may be delivered once per top-level window, so receivers
// should treat activationRequested() as idempotent "please come to front".
//
// Create and use on the GUI thread after QCoreApplication exists; without an
// event dispatcher the mutex still works but activationRequested() cannot fire.
// The mutex is released in the destructor; the guard is not copyable.
class SingleInstanceGuard final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit SingleInstanceGuard(QObject *parent = nullptr);
    ~SingleInstanceGuard() override;

    SingleInstanceGuard(const SingleInstanceGuard &) = delete;
    SingleInstanceGuard &operator=(const SingleInstanceGuard &) = delete;

    bool acquire(const QString &key, QString *error = nullptr);
    bool isPrimary() const { return m_primary; }
    void notifyPrimary();

    // Registered window-message id for the current key (0 when none).
    quint32 activationMessageId() const { return m_messageId; }

    // QAbstractNativeEventFilter: emits activationRequested() for our message.
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void activationRequested();

private:
    void release();
    void installFilter();

    void *m_mutex = nullptr; // Win32 HANDLE, kept opaque in this public header
    // Hidden top-level Win32 window owned by the primary instance. It exists
    // so HWND_BROADCAST notifications also reach a tray-only app that has no
    // visible Qt windows yet.
    void *m_hwnd = nullptr;
    QString m_key;
    quint32 m_messageId = 0;
    bool m_primary = false;
    bool m_filterInstalled = false;
};

} // namespace qtshot
