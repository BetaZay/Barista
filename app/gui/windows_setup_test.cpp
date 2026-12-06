#include "windows_setup.h"
#include <QApplication>
#include <QFontDatabase>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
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
        QList<SetupProgress> steps;
        const auto operations = InstalledSetupOperations();
        operations.run(SetupAction::ProvisionGuest, &app, temp.filePath("cancel request"),
            [&](const SetupProgress& step) { steps.append(step); },
            [&](int code, const QString& message) {
                const bool parsed = steps.size() == 2 && steps.first().message == "Checking the downloaded disk" &&
                    steps.first().maximum == 0 && steps.first().stage == 0 && steps.last().stage == 3 &&
                    steps.last().value == 27 && steps.last().maximum == 54 &&
                    steps.last().message == "Installing packages";
                app.exit(code == 7 && parsed && message == "fixture diagnostic" ? 0 : 1);
            });
        return app.exec();
    }
    const bool captureProgress = app.arguments().size() == 3 && app.arguments().at(1) == "--progress-screenshot";
    if ((app.arguments().size() == 2 || captureProgress) && app.platformName() == "offscreen")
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
    auto setRecipe = [&](const QString& digest, QJsonValue backendId = QJsonValue::Undefined,
                         QJsonArray compatibleSeeds = {}, QJsonValue environmentId = QJsonValue::Undefined) {
        QFile f(temp.filePath("provision/recipe.json"));
        if (!f.open(QIODevice::WriteOnly)) return false;
        f.write(QJsonDocument(QJsonObject{{"seedSha256",digest}, {"backendId",backendId},
                                          {"compatibleSeedSha256",compatibleSeeds}, {"environmentId",environmentId}}).toJson());
        f.close();
        fixture.disk = FindGuestImage(QDir(temp.path()));
        return true;
    };
    CHECK(setRecipe("../guest.qcow2") && !fixture.disk.error.isEmpty() && needsSetup());
    const QString seed(64, 'a');
    const QString backendId(64, 'b');
    CHECK(setRecipe(seed) && fixture.disk.path == temp.filePath("guest-" + seed + ".qcow2"));
    CHECK(touch(fixture.disk.path));
    settings.setValue("windowsSetup/guestSeed", seed);
    CHECK(!needsSetup()); // Existing settings and disks from seed-only recipes.
    CHECK(setRecipe(seed, "../other") && !fixture.disk.error.isEmpty());
    CHECK(setRecipe(seed, QJsonValue::Null) && !fixture.disk.error.isEmpty());
    CHECK(setRecipe(seed, backendId) && fixture.disk.path == temp.filePath("guest-" + backendId + ".qcow2"));
    CHECK(!fixture.disk.present() && needsSetup()); // An unrelated disk cannot satisfy the recipe.
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupPrimary") && fixture.requests.last() == SetupAction::ProvisionGuest);
        auto* bar = setup.findChild<QProgressBar*>("setupProgress");
        auto* percent = setup.findChild<QLabel*>("setupPercent");
        auto* stage = setup.findChild<QLabel*>("setupStage");
        auto* heading = setup.findChild<QLabel*>("setupHeading");
        CHECK(stage && heading && stage->isVisible() && stage->text() == "Step 1 of 3");
        CHECK(heading->text() == "Downloading Linux environment");
        CHECK(bar && percent && bar->isVisible() && !percent->isVisible() && bar->maximum() == 0);
        fixture.progress({"Downloading Ubuntu", 1600000000LL, 3200000000LL, 1});
        CHECK(bar->maximum() == 100 && bar->value() == 50 && percent->text() == "50%");
        fixture.progress({"Verifying the Ubuntu download", 0, 0, 2});
        CHECK(stage->text() == "Step 2 of 3" && heading->text() == "Creating Linux environment");
        fixture.progress({"Unpacking Linux package 78 of 125", 78, 125, 3});
        CHECK(stage->text() == "Step 3 of 3" && heading->text() == "Setting up Barista in Linux");
        CHECK(bar->maximum() == 125 && bar->value() == 78 && percent->isVisible() && percent->text() == "62%");
        CHECK(bar->accessibleDescription().contains("78 of 125"));
        if (captureProgress) CHECK(setup.grab().save(app.arguments().at(2)));
        fixture.progress({"Checking wireless drivers"});
        CHECK(bar->maximum() == 0 && !percent->isVisible());
        fixture.progress({"Invalid counter", 8, 3});
        CHECK(bar->maximum() == 0 && !percent->isVisible());
        CHECK(click(setup, "setupAlternate") && QFile::exists(fixture.cancelFile));
        fixture.progress({"Should stay cancelled", 30, 100});
        CHECK(bar->maximum() == 0 && !percent->isVisible() && bar->accessibleDescription().startsWith("Stopping setup"));
        fixture.finish(1);
        CHECK(setup.result() == QDialog::Rejected && needsSetup());
    }
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupPrimary"));
        fixture.finish(1, "Download interrupted.");
        CHECK(!setup.findChild<QLabel*>("setupStage")->isVisible());
        CHECK(needsSetup() && click(setup, "setupPrimary"));
        CHECK(click(setup, "setupPrimary") && fixture.requests.last() == SetupAction::ProvisionGuest);
        CHECK(touch(fixture.disk.path));
        fixture.finish(0);
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest && needsSetup());
        CHECK(setup.findChild<QLabel*>("setupStage")->text() == "Step 3 of 3");
        fixture.finish(0);
        CHECK(!needsSetup());
    }
    const auto readyDisk = fixture.disk.path;
    CHECK(setRecipe(QString(64, 'c'), backendId) && fixture.disk.path == readyDisk && !needsSetup());
    CHECK(setRecipe(seed, QString(64, 'd')) && !fixture.disk.present() && needsSetup());
    CHECK(QFile::exists(readyDisk));
    CHECK(setRecipe(seed, backendId) && QFile::remove(readyDisk) && needsSetup());
    // The MSI migrated a verified legacy guest. Only a previously initialized user skips setup.
    CHECK(setRecipe(QString(64, 'c'), backendId, {seed}));
    settings.setValue("windowsSetup/guestSeed", seed);
    CHECK(needsSetup() && settings.value("windowsSetup/guestSeed").toString() == seed);
    CHECK(touch(readyDisk));
    settings.setValue("windowsSetup/guestReady", false);
    CHECK(needsSetup() && settings.value("windowsSetup/guestSeed").toString() == seed);
    settings.setValue("windowsSetup/guestReady", true);
    settings.setValue("windowsSetup/guestSeed", QString(64, 'f'));
    CHECK(needsSetup());
    settings.setValue("windowsSetup/guestSeed", seed);
    CHECK(!needsSetup() && settings.value("windowsSetup/guestSeed").toString() == backendId);
    CHECK(setRecipe(QString(64, 'c'), backendId) && !needsSetup());
    // A retained environment applies a new backend automatically on first launch.
    const QString environmentId(64, 'e');
    const QString nextBackend(64, 'd');
    CHECK(setRecipe(seed, nextBackend, {}, "../invalid") && !fixture.disk.error.isEmpty());
    CHECK(setRecipe(seed, nextBackend, {}, environmentId));
    CHECK(fixture.disk.environmentPath == temp.filePath("environment-" + environmentId + ".qcow2"));
    CHECK(touch(fixture.disk.environmentPath) && !fixture.disk.present());
    {
        const auto count = fixture.requests.size();
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.size() == count + 1 && fixture.requests.last() == SetupAction::ProvisionGuest);
        CHECK(setup.findChild<QLabel*>("setupHeading")->text() == "Preparing the backend update");
        fixture.progress({"Installing the bundled Barista package", 0, 0, 2});
        CHECK(setup.findChild<QLabel*>("setupHeading")->text() == "Updating Barista in Linux");
        CHECK(touch(fixture.disk.path));
        fixture.finish(0);
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(!needsSetup());
        CHECK(QFile::remove(fixture.disk.environmentPath) && needsSetup());
    }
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
                     "[Console]::Write('BARISTA_PROGRESS {\"message\":\"Installing packages\",')\r\n"
                     "[Console]::WriteLine('\"value\":27,\"maximum\":54,\"stage\":3}')\r\n"
                     "[Console]::WriteLine('BARISTA_PROGRESS {bad json}')\r\n"
                     "[Console]::Error.WriteLine('fixture diagnostic')\r\nexit 7\r\n");
        script.close();
        QProcess child;
        child.start(runner, {"--exercise-helper"});
        CHECK(child.waitForFinished(10000) && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0);
    }
    return 0;
}
