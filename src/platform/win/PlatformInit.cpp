#include "platform/win/PlatformInit.h"

#include <QGuiApplication>
#include <QtGlobal>

#include <windows.h>

namespace qtshot {
namespace {

using SetProcessDpiAwarenessContextFn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
using SetProcessDpiAwarenessFn = HRESULT(WINAPI *)(int);
using SetProcessDPIAwareFn = BOOL(WINAPI *)();

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

} // namespace

bool initializePlatformDpi(QString *error)
{
    if (error)
        error->clear();

    // Qt 6.8 sets PerMonitorV2 itself while constructing QGuiApplication. Once a
    // GUI application exists it is too late to change process awareness, and
    // Qt has already done the right thing, so report success without touching
    // process state again.
    if (QGuiApplication::instance() != nullptr)
        return true;

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32)
        user32 = LoadLibraryW(L"user32.dll");
    if (user32) {
        const auto setContext = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
            reinterpret_cast<void *>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
        if (setContext) {
            if (setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                return true;
            const DWORD lastError = GetLastError();
            // ERROR_ACCESS_DENIED means awareness was already set (manifest,
            // Qt, or an earlier call). Nothing else to do.
            if (lastError == ERROR_ACCESS_DENIED)
                return true;
        }
    }

    // Windows 8.1 fallback: per-monitor v1 via shcore.dll (loaded dynamically so
    // there is no link-time dependency on it).
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        const auto setAwareness = reinterpret_cast<SetProcessDpiAwarenessFn>(
            reinterpret_cast<void *>(GetProcAddress(shcore, "SetProcessDpiAwareness")));
        if (setAwareness) {
            // PROCESS_PER_MONITOR_DPI_AWARE == 2
            const HRESULT hr = setAwareness(2);
            if (SUCCEEDED(hr) || hr == E_ACCESSDENIED) {
                FreeLibrary(shcore);
                return true;
            }
        }
        FreeLibrary(shcore);
    }

    if (user32) {
        const auto legacy = reinterpret_cast<SetProcessDPIAwareFn>(
            reinterpret_cast<void *>(GetProcAddress(user32, "SetProcessDPIAware")));
        if (legacy && legacy())
            return true;
    }

    setError(error, QStringLiteral("无法启用 Per-Monitor DPI 感知（需要 Windows 10 1703 或更高版本）。"));
    return false;
}

} // namespace qtshot
