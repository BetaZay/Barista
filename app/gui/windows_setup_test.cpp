#include "windows_setup.h"
#include <QApplication>
#include <QFontDatabase>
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
    SetupOperations operations()
    {
        return {[this] { return host; }, [this](SetupAction action, QObject*, SetupOperations::Completion complete) {
            requests.append(action);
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
    CHECK(NeedsFirstRun(settings));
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
        CHECK(!setup.isVisible() && NeedsFirstRun(settings));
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
        CHECK(!setup.isVisible() && NeedsFirstRun(settings));
    }
    {
        fixture.host.usb = UsbSupport::Ready;
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.size() == 2); // Restart instruction survives reopening.
        CHECK(click(setup, "setupAlternate"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(1, "Another Windows user has an active session.");
        CHECK(NeedsFirstRun(settings));
        CHECK(click(setup, "setupPrimary"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(setup.result() == QDialog::Accepted && !NeedsFirstRun(settings));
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
        CHECK(setup.result() == WindowsSetup::OpenSupport && NeedsFirstRun(settings));
    }
    fixture.host.usb = UsbSupport::Missing;
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(click(setup, "setupAlternate"));
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(!NeedsFirstRun(settings));
    }
    settings.clear();
    fixture.host.usb = UsbSupport::Ready;
    {
        WindowsSetup setup(settings, fixture.operations());
        open(setup);
        CHECK(fixture.requests.last() == SetupAction::InitializeGuest);
        fixture.finish(0);
        CHECK(!NeedsFirstRun(settings));
    }
    return 0;
}
