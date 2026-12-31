#pragma once

#include <QObject>

#include "contracts/Types.h"

namespace qtshot {

// Owns the long-lived application objects: tray, settings, hotkeys, overlays and pins.
// A thin pimpl keeps the platform/settings implementations out of this header.
class AppController : public QObject {
public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    void startScreenshot(qtshot::TriggerOrigin origin = qtshot::TriggerOrigin::Tray);
    void pinClipboard();
    void restoreLastPin();
    void showSettings();
    void showOnboarding();
    void prepareForQuit();

private:
    class Private;
    Private *d = nullptr;
};

} // namespace qtshot
