#pragma once

#include "Platform.h"
#include "Types.h"

#include <QObject>

namespace qtshot {

class OutputController;
class IPinService;

struct ScreenshotDependencies {
    IScreenService *screens = nullptr;
    IWindowEnumerator *windows = nullptr;
    IGlobalHotkeyService *hotkeys = nullptr;
    OutputController *output = nullptr;
    IPinService *pins = nullptr;
};

// Owns the screenshot state machine from Idle through output completion.
// start() captures the screen under the current cursor, creates at most one overlay and
// suspends global hotkeys for the session lifetime. All work is on the GUI thread.
class ScreenshotSessionController : public QObject {
    Q_OBJECT
public:
    explicit ScreenshotSessionController(ScreenshotDependencies deps, QObject *parent = nullptr);
    ~ScreenshotSessionController() override;

    bool isActive() const;
    void setMagnifierEnabled(bool enabled);
    void setStyleDefaults(const StyleDefaults &defaults);

public slots:
    void start(qtshot::TriggerOrigin origin = qtshot::TriggerOrigin::Hotkey);
    void cancel();

signals:
    void sessionStarted();
    void sessionEnded(bool completed);
    void noticeRequested(const QString &message);

private:
    class Private;
    Private *d = nullptr;
};

} // namespace qtshot
