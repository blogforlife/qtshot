#pragma once

#include <QString>

namespace qtshot {

// Explicitly opts this process into Per-Monitor-V2 DPI awareness.
//
// Call this BEFORE constructing QApplication / QGuiApplication (and before any
// native window exists). Qt 6.8 already defaults to PerMonitorV2 on Windows, so
// this is a belt-and-braces measure: if the process awareness was already set
// by Qt, the manifest or an earlier call, the function is idempotent and
// returns true. It loads user32.dll dynamically so the binary still starts on
// systems without SetProcessDpiAwarenessContext, falling back to
// SetProcessDpiAwareness (shcore) and finally SetProcessDPIAware.
//
// Returns false only when no DPI awareness could be enabled; `error` then
// receives a readable Chinese reason (it is cleared on success).
bool initializePlatformDpi(QString *error = nullptr);

} // namespace qtshot
