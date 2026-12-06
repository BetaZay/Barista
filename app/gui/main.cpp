#include "window.h"
#include "cafe_theme.h"
#include "single_instance.h"
#include "../cli/cli.h"
#include <QApplication>
#include <QTimer>
#include <QIcon>
#include <QFileInfo>
#include <QTabWidget>
#include <QStandardPaths>
#include <QDir>
#include <QMessageBox>
#include <QDialog>
#include <QPushButton>
#include <QScrollArea>
#include <memory>
#ifdef Q_OS_WIN
#include "windows_setup.h"
#include <QSettings>
#endif
#ifdef BARISTA_LINUX_CONTROL
#include <unistd.h>
#endif
#ifndef BARISTA_VERSION_STRING
#define BARISTA_VERSION_STRING "0.1.0"
#endif

int main(int argc,char** argv)
{
    if (barista::cli::Requested(argc, argv)) return barista::cli::Run(argc, argv);
    QApplication app(argc,argv);
#ifdef BARISTA_LINUX_CONTROL
    if (geteuid() == 0) { qCritical("Do not run the Barista GUI as root; use its polkit-backed service"); return 1; }
#endif
    app.setApplicationName("Barista"); app.setOrganizationName("Barista"); app.setApplicationVersion(BARISTA_VERSION_STRING);
    app.setDesktopFileName("org.barista.Barista");
    app.setWindowIcon(QIcon(":/barista/barista-logo.png"));
    RegisterCafeFont();
    const bool smoke = app.arguments().contains("--smoke-test");
    std::unique_ptr<SingleInstance> instance;
    if (!smoke) {
#ifdef Q_OS_WIN
        const auto runtime = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
#else
        const auto runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
#endif
        if (runtime.isEmpty() || !QDir().mkpath(runtime)) { qCritical("Cannot create the user runtime directory"); return 1; }
        instance = std::make_unique<SingleInstance>(runtime + "/barista-ui");
        const auto result = instance->Start();
        if (result == SingleInstance::Result::Forwarded) return 0;
        if (result == SingleInstance::Result::Error) {
            QMessageBox::warning(nullptr,"Barista is already starting","Could not reach the Barista window. Try its tray icon, or wait a moment and open it again."); return 1;
        }
        app.setQuitOnLastWindowClosed(false);
    }
    if (smoke && app.windowIcon().pixmap(32,32).isNull()) { qCritical("Embedded Barista logo is missing"); return 1; }
    bool openSupport = false;
#ifdef Q_OS_WIN
    QSettings setupSettings;
    if (!smoke && barista::windows::IsInstalledHost(QCoreApplication::applicationDirPath()) &&
        barista::windows::NeedsFirstRun(setupSettings, barista::windows::FindGuestImage(barista::windows::InstalledRuntime())))
    {
        using namespace barista::windows;
        WindowsSetup setup(setupSettings, InstalledSetupOperations());
        QObject::connect(instance.get(), &SingleInstance::ShowRequested, &setup, [&setup] {
            setup.showNormal();
            setup.raise();
            setup.activateWindow();
        });
        const int result = setup.exec();
        if (result == QDialog::Rejected) return 0;
        openSupport = result == WindowsSetup::OpenSupport;
    }
#endif
    Window window(smoke);
    if (openSupport) window.OpenSupportSettings();
    window.show();
    if (instance) QObject::connect(instance.get(),&SingleInstance::ShowRequested,&window,&Window::ShowWindow);
    if (!smoke && !openSupport && app.arguments().contains("--background")) window.RunInBackground();
    if (smoke && app.arguments().contains("--smoke-pairing"))
        window.OpenPairing();
    if (smoke && (app.arguments().contains("--smoke-advanced") ||
        app.arguments().contains("--smoke-settings") || app.arguments().contains("--smoke-about") ||
        app.arguments().contains("--smoke-connection") || app.arguments().contains("--smoke-desktop"))) {
        window.findChild<QTabWidget*>("mainPages")->setCurrentIndex(2);
        window.findChild<QTabWidget*>("settingsTabs")->setCurrentIndex(
            app.arguments().contains("--smoke-about") ? 3 : app.arguments().contains("--smoke-advanced") ? 2 :
            app.arguments().contains("--smoke-connection") ? 1 : 0);
    }
    if (smoke && app.arguments().contains("--smoke-desktop"))
    {
        window.findChild<QPushButton*>("desktopModeButton")->click();
        window.findChild<QTabWidget*>("mainPages")->setCurrentIndex(0);
    }
    if (smoke) QTimer::singleShot(200,&app,[&] {
        if (app.arguments().contains("--smoke-desktop"))
        {
            auto* panel = window.findChild<QWidget*>("desktopSharingPanel");
            for (auto* parent = panel->parentWidget(); parent; parent = parent->parentWidget())
                if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                {
                    scroll->ensureWidgetVisible(panel);
                    break;
                }
        }
        const auto index = app.arguments().indexOf("--smoke-screenshot");
        if (index >= 0) {
            const auto path = app.arguments().value(index+1);
            QWidget* target = &window;
            if (path.isEmpty() || QFileInfo::exists(path) || !target->grab().save(path)) { app.exit(1); return; }
        }
        window.Quit();
    });
    return app.exec();
}
