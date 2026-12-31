#include "AppController.h"
#include "AppIcon.h"

#include "contracts/AppPaths.h"
#include "platform/win/PlatformInit.h"
#include "platform/win/SingleInstanceGuard.h"

#include <QApplication>
#include <QGuiApplication>
#include <QMessageBox>

#include <cstdio>

int main(int argc, char *argv[])
{
    // Qt maps native pixels to device-independent coordinates using the screen
    // scale factor. Keep fractional factors (125%, 150%, 175%) unrounded so
    // selection, pin and annotation geometry agree across monitors.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QString dpiError;
    if (!qtshot::initializePlatformDpi(&dpiError)) {
        // Qt 6.8 normally has already enabled PerMonitorV2. A failure here is not
        // fatal, but report it so a scaling anomaly can be diagnosed from logs.
        std::fprintf(stderr, "QtShot: DPI awareness initialization: %s\n",
                     dpiError.toLocal8Bit().constData());
    }

    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setApplicationName(QStringLiteral("QtShot"));
    app.setApplicationDisplayName(QStringLiteral("QtShot"));
    app.setOrganizationName(QStringLiteral("QtShot"));
    app.setApplicationVersion(qtshot::AppInfo::version());
    app.setWindowIcon(qtshot::makeAppIcon());

    qtshot::SingleInstanceGuard guard;
    QString guardError;
    if (!guard.acquire(QStringLiteral("QtShot"), &guardError)) {
        if (!guardError.isEmpty()) {
            QMessageBox::warning(nullptr, QStringLiteral("QtShot"),
                                 QStringLiteral("无法启动 QtShot：\n%1").arg(guardError));
            return 1;
        }
        // Another instance owns the session-local mutex. Ask it to surface its
        // window, then exit quietly without touching settings or pin history.
        guard.notifyPrimary();
        return 0;
    }

    qtshot::AppController controller;
    QObject::connect(&guard, &qtshot::SingleInstanceGuard::activationRequested, &controller,
                     [&controller] { controller.showSettings(); });

    const int result = app.exec();
    return result;
}
