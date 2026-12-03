#include "windows_setup.h"
#include <QApplication>
#include <QFontDatabase>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

using namespace barista::windows;

namespace
{
struct Fixture
{
    SetupRequirements host;
    QList<SetupAction> requests;
    SetupOperations::Completion reply;
    SetupOperations::Progress progress;
    GuestImage disk;
    QString cancelFile;
    SetupOperations operations()
    {
        return {[this] { return host; }, [this] { return disk; },
            [this](SetupAction action, QObject*, const QString& cancel, SetupOperations::Progress update, SetupOperations::Completion complete) {
            requests.append(action);
            cancelFile = cancel;
            progress = std::move(update);
            reply = std::move(complete);
        }};
    }
    void finish(int code, const QString& message = {})
    {
        auto callback = std::move(reply);
        callback(code, message);
    }
};

void open(WindowsSetup& setup)
{
    setup.setAttribute(Qt::WA_DontShowOnScreen);
    setup.show();
    QApplication::processEvents();
}

bool click(WindowsSetup& setup, const char* id)
{
    auto* button = setup.findChild<QPushButton*>(id);
    if (!button || !button->isVisible() || !button->isEnabled()) return false;
    button->click();
    return true;
}
}

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); return 1; } } while (false)

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // Exercise the installed frontend's PowerShell invocation and progress stream
    // from an isolated package layout with spaces in its path.
    if (app.arguments().contains("--exercise-helper"))
    {
        QTemporaryDir temp;
        if (!temp.isValid()) return 1;
        QString step;
        const auto operations = InstalledSetupOperations();
        operations.run(SetupAction::ProvisionGuest, &app, temp.filePath("cancel request"),
            [&](QString progress) { step = progress; },
            [&](int code, const QString& message) {
                app.exit(code == 7 && step == "Checking the downloaded disk" && message.contains("fixture diagnostic") ? 0 : 1);
            });
        return app.exec();
    }
    if (app.arguments().size() == 2 && app.platformName() == "offscreen")
    {
        // The offscreen platform has no Windows system font enumeration.
        const auto id = QFontDatabase::addApplicationFont(qEnvironmentVariable("SystemRoot") + "/Fonts/segoeui.ttf");
        const auto families = QFontDatabase::applicationFontFamilies(id);
        CHECK(!families.isEmpty());
        app.setFont(QFont(families.first(), 9));
    }
    QTemporaryDir temp;
    CHECK(temp.isValid());
    QSettings settings(temp.filePath("setup.ini"), QSettings::IniFormat);
    Fixture fixture;
    auto touch = [](const QString& path) { QFile f(path); return f.open(QIODevice::WriteOnly); };
    fixture.disk = FindGuestImage(QDir(temp.path()));
    CHECK(touch(fixture.disk.path));
    auto needsSetup = [&] { return NeedsFirstRun(settings, fixture.disk); };
    CHECK(needsSetup());
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.isEmpty());
        if (app.arguments().size() == 2) CHECK(setup.grab().save(app.arguments().at(1)));
        CHECK(click(setup, "setupPrimary"));
        CHECK(fixture.requests == QList{SetupAction::EnableHypervisor});
        CHECK(!click(setup, "setupSupport"));
        fixture.finish(0);
        CHECK(click(setup, "setupPrimary")); // Close and restart later.
        CHECK(!setup.isVisible() && needsSetup());
    }
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupAlternate")); // Still waiting for WHPX.
        CHECK(fixture.requests.size() == 1);
        fixture.host.hypervisorReady = true;
        CHECK(click(setup, "setupAlternate"));
        CHECK(click(setup, "setupPrimary"));
        CHECK(fixture.requests.last() == SetupAction::InstallUsb);
        fixture.finish(3010);
        CHECK(!click(setup, "setupAlternate"));
        CHECK(click(setup, "setupPrimary"));
        CHECK(!setup.isVisible() && needsSetup());
    }
    {
        fixture.host.usb = UsbSupport::Ready;
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.size() == 2); // Restart instruction survives reopening.
        CHECK(click(setup, "setupAlternate"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(1, "Another Windows user has an active session.");
        CHECK(needsSetup());
        CHECK(click(setup, "setupPrimary"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(setup.result() == QDialog::Accepted && !needsSetup());
    }
    settings.clear();
    fixture.host.usb = UsbSupport::NeedsAttention;
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        auto count = fixture.requests.size();
        CHECK(click(setup, "setupPrimary")); // No reinstall on incompatibility.
        CHECK(fixture.requests.size() == count);
        CHECK(click(setup, "setupSupport"));
        CHECK(setup.result() == WindowsSetup::OpenSupport && needsSetup());
    }
    fixture.host.usb = UsbSupport::Missing;
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupAlternate"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(!needsSetup());
    }
    settings.clear();
    fixture.host.usb = UsbSupport::Ready;
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(!needsSetup());
    }
    CHECK(QDir(temp.path()).mkdir("provision"));
    auto setRecipe = [&](const QString& digest) {
        QFile f(temp.filePath("provision/recipe.json"));
        if (!f.open(QIODevice::WriteOnly)) return false;
        f.write(QJsonDocument(QJsonObject{{"seedSha256",digest}}).toJson());
        f.close();
        fixture.disk = FindGuestImage(QDir(temp.path()));
        return true;
    };
    CHECK(setRecipe("../guest.qcow2") && !fixture.disk.error.isEmpty() && needsSetup());
    const QString seed(64, 'a');
    CHECK(setRecipe(seed) && fixture.disk.path == temp.filePath("guest-" + seed + ".qcow2") && needsSetup());
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupPrimary") && fixture.requests.last() == SetupAction::ProvisionGuest);
        fixture.progress("Installing Linux packages");
        bool shown = false;
        for (const auto* label : setup.findChildren<QLabel*>()) shown |= label->text() == "Installing Linux packages";
        CHECK(shown && click(setup, "setupAlternate") && QFile::exists(fixture.cancelFile));
        fixture.finish(1);
        CHECK(setup.result() == QDialog::Rejected && needsSetup());
    }
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupPrimary"));
        fixture.finish(1, "Download interrupted.");
        CHECK(needsSetup() && click(setup, "setupPrimary"));
        CHECK(click(setup, "setupPrimary") && fixture.requests.last() == SetupAction::ProvisionGuest);
        CHECK(touch(fixture.disk.path));
        fixture.finish(0);
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest && needsSetup());
        fixture.finish(0);
        CHECK(!needsSetup());
    }
    CHECK(QFile::remove(fixture.disk.path) && needsSetup());
    CHECK(setRecipe(QString(64, 'b')) && touch(fixture.disk.path) && needsSetup());
    {
        QDir stage(temp.filePath("Barista helper fixture"));
        CHECK(stage.mkpath("bin") && stage.mkpath("runtime/provision"));
        const auto runner = stage.filePath("bin/setup-test.exe");
        CHECK(QFile::copy(QCoreApplication::applicationFilePath(), runner));
        QFile script(stage.filePath("runtime/provision/provision-guest.ps1"));
        CHECK(script.open(QIODevice::WriteOnly));
        script.write("param([string]$CancelFile)\r\n"
                     "if ([IO.Path]::GetFileName($CancelFile) -ne 'cancel request') { exit 2 }\r\n"
                     "[Console]::WriteLine('BARISTA_PROGRESS Checking the downloaded disk')\r\n"
                     "[Console]::Error.WriteLine('fixture diagnostic')\r\nexit 7\r\n");
        script.close();
        QProcess child;
        child.start(runner, {"--exercise-helper"});
        CHECK(child.waitForFinished(10000) && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0);
    }
    return 0;
}
