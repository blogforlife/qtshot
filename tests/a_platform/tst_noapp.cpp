// Tests without any QCoreApplication instance. Deliberately a plain main():
// AutoStartService and SingleInstanceGuard must fail gracefully (Chinese error,
// no crash, no registry write) when the application object is missing.
//
// The AutoStartService instances use a test-only registry path that is never
// written because the "no application" check happens before any registry call.

#include "platform/win/AutoStartService.h"
#include "platform/win/SingleInstanceGuard.h"

#include <QCoreApplication>
#include <QString>

#include <cstdio>

using namespace qtshot;

namespace {

int g_failures = 0;

void check(bool condition, const char *what)
{
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
}

} // namespace

int main()
{
    check(QCoreApplication::instance() == nullptr, "no QCoreApplication must exist");

    // --- AutoStartService: test seam, test-only registry path ----------------
    AutoStartService service(QStringLiteral("Software\\QtShot\\PlatformTests\\NeverWritten"),
                             QStringLiteral("QtShotTest"), QString());
    QString error = QStringLiteral("stale");
    check(!service.setEnabled(true, &error), "setEnabled(true) must fail without an app");
    check(error.contains(QStringLiteral("尚未初始化")), "setEnabled(true) error names missing app");
    check(!error.contains(QStringLiteral("stale")), "error must be overwritten");

    error = QStringLiteral("stale");
    check(!service.setEnabled(false, &error), "setEnabled(false) must fail without an app");
    check(error.contains(QStringLiteral("尚未初始化")), "setEnabled(false) error names missing app");

    error = QStringLiteral("stale");
    check(!service.isEnabled(&error), "isEnabled must fail without an app");
    check(error.contains(QStringLiteral("尚未初始化")), "isEnabled error names missing app");

    // Null error pointers must not crash.
    check(!service.setEnabled(true, nullptr), "setEnabled(true, nullptr) fails safely");
    check(!service.setEnabled(false, nullptr), "setEnabled(false, nullptr) fails safely");
    check(!service.isEnabled(nullptr), "isEnabled(nullptr) fails safely");

    // --- AutoStartService: default constructor (real Run location) ----------
    AutoStartService defaultService;
    error = QStringLiteral("stale");
    check(!defaultService.setEnabled(true, &error), "default setEnabled(true) fails without app");
    check(error.contains(QStringLiteral("尚未初始化")), "default error names missing app");
    error.clear();
    check(!defaultService.isEnabled(&error), "default isEnabled fails without app");
    check(error.contains(QStringLiteral("尚未初始化")), "default isEnabled error names missing app");

    // --- Static helpers work without an application object -------------------
    check(AutoStartService::runKeyPath()
              == QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
          "runKeyPath");
    check(AutoStartService::runValueName() == QStringLiteral("QtShot"), "runValueName");
    check(AutoStartService::commandForExecutable(QStringLiteral("C:\\Program Files\\QtShot\\qtshot.exe"))
              == QStringLiteral("\"C:\\Program Files\\QtShot\\qtshot.exe\""),
          "commandForExecutable quotes the path");
    check(AutoStartService::commandMatchesExecutable(
              QStringLiteral("\"c:\\program files\\qtshot\\qtshot.exe\""),
              QStringLiteral("C:\\Program Files\\QtShot\\qtshot.exe")),
          "commandMatchesExecutable is case-insensitive");
    check(!AutoStartService::commandMatchesExecutable(
              QStringLiteral("\"C:\\Program Files\\QtShot\\qtshot.exe\" --tray"),
              QStringLiteral("C:\\Program Files\\QtShot\\qtshot.exe")),
          "commandMatchesExecutable rejects arguments");

    // --- SingleInstanceGuard without QCoreApplication ------------------------
    SingleInstanceGuard guard;
    check(!guard.isPrimary(), "guard is not primary before acquire");
    check(guard.activationMessageId() == 0, "no message id before acquire");
    error = QStringLiteral("stale");
    check(!guard.acquire(QStringLiteral("QtShot-NoApp-Test"), &error),
          "acquire must fail without an app");
    check(error.contains(QStringLiteral("尚未初始化")), "acquire error names missing app");
    check(!guard.isPrimary(), "failed acquire leaves guard non-primary");
    check(guard.activationMessageId() == 0, "failed acquire registers no message");

    // Must not crash: no key, no message, no window/mutex.
    guard.notifyPrimary();
    error.clear();
    check(!guard.acquire(QString(), &error), "acquire rejects an empty key");
    check(!error.isEmpty(), "empty key has an error");
    check(!guard.isPrimary(), "empty-key acquire leaves guard non-primary");

    // A second acquire on the same failed guard behaves the same way.
    error = QStringLiteral("stale");
    check(!guard.acquire(QStringLiteral("QtShot-NoApp-Test"), &error),
          "repeated acquire without app still fails");
    check(error.contains(QStringLiteral("尚未初始化")), "repeated acquire error names missing app");

    if (g_failures == 0)
        std::printf("tst_noapp: all checks passed\n");
    else
        std::fprintf(stderr, "tst_noapp: %d check(s) failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
