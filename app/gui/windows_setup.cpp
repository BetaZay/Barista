#include "windows_setup.h"
#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

namespace barista::windows
{
namespace
{
constexpr auto Complete = "windowsSetup/guestReady";
constexpr auto Pending = "windowsSetup/restartPending";
}

bool NeedsFirstRun(QSettings& settings)
{
    return !settings.value(Complete, false).toBool();
}

SetupOperations InstalledSetupOperations()
{
    return {InspectSetupRequirements, [](SetupAction action, QObject* owner, SetupOperations::Completion complete) {
        const QDir bin(QCoreApplication::applicationDirPath());
        QString program = bin.filePath("barista-cli.exe");
        QStringList args;
        if (action == SetupAction::InstallUsb)
        {
            program = qEnvironmentVariable("SystemRoot") + "/System32/WindowsPowerShell/v1.0/powershell.exe";
            args = {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                    bin.absoluteFilePath("../runtime/usb/setup-usb.ps1")};
        }
        else
            args = {action == SetupAction::EnableHypervisor ? "--prepare" : "--initialize-guest"};
        auto* process = new QProcess(owner);
        process->setProcessChannelMode(QProcess::MergedChannels);
        QObject::connect(process, &QProcess::errorOccurred, owner, [process, complete](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            complete(-1, process->errorString());
            process->deleteLater();
        });
        QObject::connect(process, &QProcess::finished, owner, [process, complete](int code, QProcess::ExitStatus status) {
            const auto message = QString::fromLocal8Bit(process->readAll()).trimmed();
            complete(status == QProcess::NormalExit ? code : -1, message);
            process->deleteLater();
        });
        process->start(program, args);
    }};
}

WindowsSetup::WindowsSetup(QSettings& settings, SetupOperations operations)
    : m_settings(settings), m_operations(std::move(operations))
{
    setWindowTitle("Barista");
    setWindowIcon(QApplication::windowIcon());
    resize(490, 235);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 22, 24, 18);
    layout->setSpacing(12);
    m_heading = new QLabel("Checking this PC…", this);
    auto font = m_heading->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() + 3);
    m_heading->setFont(font);
    layout->addWidget(m_heading);
    m_body = new QLabel(this);
    m_body->setTextFormat(Qt::PlainText);
    m_body->setWordWrap(true);
    m_body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_body);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    layout->addWidget(m_progress);
    layout->addStretch();
    auto* buttons = new QHBoxLayout;
    m_support = new QPushButton("Open Support", this);
    m_support->setObjectName("setupSupport");
    buttons->addWidget(m_support);
    buttons->addStretch();
    m_alternate = new QPushButton(this);
    m_alternate->setObjectName("setupAlternate");
    buttons->addWidget(m_alternate);
    m_primary = new QPushButton(this);
    m_primary->setObjectName("setupPrimary");
    m_primary->setDefault(true);
    buttons->addWidget(m_primary);
    layout->addLayout(buttons);
    connect(m_support, &QPushButton::clicked, this, [this] { done(OpenSupport); });
    // A callback may replace its own button action when it advances the page.
    connect(m_primary, &QPushButton::clicked, this, [this] { auto action = m_primaryAction; if (action) action(); });
    connect(m_alternate, &QPushButton::clicked, this, [this] { auto action = m_alternateAction; if (action) action(); });
    QTimer::singleShot(0, this, [this] { inspect(); });
}

void WindowsSetup::reject()
{
    if (!m_busy) QDialog::reject();
}

void WindowsSetup::page(const QString& heading, const QString& body, const QString& primary,
                        std::function<void()> onPrimary, const QString& alternate,
                        std::function<void()> onAlternate)
{
    m_heading->setText(heading);
    m_body->setText(body);
    m_progress->setVisible(m_busy);
    m_primary->setText(primary);
    m_primary->setVisible(!primary.isEmpty());
    m_alternate->setText(alternate);
    m_alternate->setVisible(!alternate.isEmpty());
    m_support->setEnabled(!m_busy);
    m_primaryAction = std::move(onPrimary);
    m_alternateAction = std::move(onAlternate);
}

void WindowsSetup::inspect()
{
    const auto host = m_operations.inspect();
    if (!host.hypervisorReady)
    {
        if (m_settings.value(Pending).toString() == "hypervisor")
            page("Restart Windows to continue",
                 "Restart when you are ready, then open Barista again. If Windows has already restarted, check that virtualization is enabled in the PC firmware.",
                 "Close Barista", [this] { reject(); }, "Check again", [this] { inspect(); });
        else
            page("Enable Windows Hypervisor Platform",
                 "Barista uses this Windows feature to run its Linux service. Windows may ask for administrator approval. You choose when to restart.",
                 "Enable feature", [this] { begin(SetupAction::EnableHypervisor); });
        return;
    }
    if (m_settings.value(Pending).toString() == "usb")
    {
        usbRestart(true);
        return;
    }
    m_settings.remove(Pending);
    if (host.usb == UsbSupport::Ready)
        begin(SetupAction::InitializeGuest);
    else if (host.usb == UsbSupport::Missing)
        page("Use a dedicated USB Wi-Fi adapter?",
             "Install usbipd-win to connect a USB adapter to Barista. Windows may ask for administrator approval. You can also set up USB later in Settings.",
             "Install USB support", [this] { begin(SetupAction::InstallUsb); },
             "Set up USB later", [this] { begin(SetupAction::InitializeGuest); });
    else
        page("Check USB Wi-Fi support", host.usbDetail, "Check again", [this] { inspect(); },
             "Set up USB later", [this] { begin(SetupAction::InitializeGuest); });
}

void WindowsSetup::usbRestart(bool reopened)
{
    page("Restart Windows to load USB support",
         "Restart Windows when you are ready and reopen Barista. After restarting, continue to check the USB service.",
         "Close Barista", [this] { reject(); }, reopened ? "I've restarted" : QString(), [this] {
             m_settings.remove(Pending);
             inspect();
         });
}

void WindowsSetup::begin(SetupAction action)
{
    if (m_busy) return;
    m_busy = true;
    QString heading;
    if (action == SetupAction::EnableHypervisor) heading = "Enabling Windows Hypervisor Platform…";
    else if (action == SetupAction::InstallUsb) heading = "Installing USB support…";
    else heading = "Checking the Barista service…";
    page(heading, action == SetupAction::InitializeGuest
        ? "Barista is checking your private Linux backend. The first start can take a minute."
        : "Complete the Windows approval prompt if one appears.", {}, {});
    m_operations.run(action, this, [this, action](int code, const QString& message) {
        m_busy = false;
        if (action == SetupAction::InstallUsb && code == 3010)
        {
            m_settings.setValue(Pending, "usb");
            usbRestart(false);
        }
        else if (code != 0)
            page("Setup needs attention", message.isEmpty() ? "The Windows setup helper could not finish." : message,
                 "Try again", [this, action] {
                     if (action == SetupAction::InitializeGuest) begin(action);
                     else inspect();
                 }, action == SetupAction::InstallUsb ? "Set up USB later" : QString(),
                 [this] { begin(SetupAction::InitializeGuest); });
        else if (action == SetupAction::InitializeGuest)
        {
            m_settings.setValue(Complete, true);
            m_settings.remove(Pending);
            accept();
        }
        else
        {
            if (action == SetupAction::EnableHypervisor) m_settings.setValue(Pending, "hypervisor");
            inspect();
        }
    });
}
}
