#include "windows_setup.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <limits>
#include <memory>

namespace barista::windows
{
namespace
{
constexpr auto Complete = "windowsSetup/guestReady";
// Keep the existing settings key for guests built with a legacy recipe.
constexpr auto ReadyBackend = "windowsSetup/guestSeed";
constexpr auto Pending = "windowsSetup/restartPending";
const QStringList EnvironmentStages = {
    "Downloading Linux environment",
    "Creating Linux environment",
    "Setting up Barista in Linux",
};

struct SetupOutput
{
    QByteArray pending;
    QStringList diagnostic;

    void read(QProcess* process, const SetupOperations::Progress& progress, bool finished)
    {
        pending += process->readAll();
        if (finished) pending += '\n';
        static const QByteArray prefix("BARISTA_PROGRESS ");
        qsizetype end;
        while ((end = pending.indexOf('\n')) >= 0)
        {
            const auto line = pending.left(end).trimmed();
            pending.remove(0, end + 1);
            if (line.startsWith(prefix))
            {
                const auto payload = line.sliced(prefix.size()).trimmed();
                if (!payload.startsWith('{'))
                {
                    if (!payload.isEmpty()) progress({QString::fromUtf8(payload)});
                    continue;
                }
                const auto object = QJsonDocument::fromJson(payload).object();
                const auto message = object.value("message").toString().trimmed();
                if (message.isEmpty()) continue;
                progress({message, object.value("value").toInteger(-1), object.value("maximum").toInteger(0),
                          object.value("stage").toInt(0)});
            }
            else if (!line.isEmpty())
            {
                diagnostic.append(QString::fromLocal8Bit(line.right(512)));
                if (diagnostic.size() > 3) diagnostic.removeFirst();
            }
        }
        pending = pending.right(8192);
    }
};
}

bool NeedsFirstRun(QSettings& settings, const GuestImage& image)
{
    if (!settings.value(Complete, false).toBool() || !image.present()) return true;
    const auto readyId = settings.value(ReadyBackend).toString();
    if (image.backendId.isEmpty() || readyId == image.backendId) return false;
    if (!image.compatibleSeedHashes.contains(readyId)) return true;
    settings.setValue(ReadyBackend, image.backendId);
    return false;
}

SetupOperations InstalledSetupOperations()
{
    return {InspectSetupRequirements, [] { return FindGuestImage(InstalledRuntime()); },
        [](SetupAction action, QObject* owner, const QString& cancelFile, SetupOperations::Progress progress, SetupOperations::Completion complete) {
        const QDir bin(QCoreApplication::applicationDirPath());
        QString program = bin.filePath("barista-cli.exe");
        QStringList args;
        if (action == SetupAction::InstallUsb || action == SetupAction::ProvisionGuest)
        {
            program = qEnvironmentVariable("SystemRoot") + "/System32/WindowsPowerShell/v1.0/powershell.exe";
            args = {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                    action == SetupAction::InstallUsb ? bin.absoluteFilePath("../runtime/usb/setup-usb.ps1")
                                                       : bin.absoluteFilePath("../runtime/provision/provision-guest.ps1")};
            if (action == SetupAction::ProvisionGuest) args << "-CancelFile" << cancelFile;
        }
        else
            args = {action == SetupAction::EnableHypervisor ? "--prepare" : "--initialize-guest"};
        auto* process = new QProcess(owner);
        process->setProcessChannelMode(QProcess::MergedChannels);
        const auto output = std::make_shared<SetupOutput>();
        QObject::connect(process, &QProcess::readyRead, owner, [process, progress, output] {
            output->read(process, progress, false);
        });
        QObject::connect(process, &QProcess::errorOccurred, owner, [process, complete](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            complete(-1, process->errorString());
            process->deleteLater();
        });
        QObject::connect(process, &QProcess::finished, owner, [process, progress, complete, output](int code, QProcess::ExitStatus status) {
            output->read(process, progress, true);
            complete(status == QProcess::NormalExit ? code : -1, output->diagnostic.join('\n').right(600));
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
    m_stage = new QLabel(this);
    m_stage->setObjectName("setupStage");
    m_stage->hide();
    layout->addWidget(m_stage);
    m_heading = new QLabel("Checking this PC…", this);
    m_heading->setObjectName("setupHeading");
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
    m_progress->setObjectName("setupProgress");
    m_progress->setAccessibleName("Current step progress");
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    auto* progressRow = new QHBoxLayout;
    progressRow->addWidget(m_progress, 1);
    m_percent = new QLabel(this);
    m_percent->setObjectName("setupPercent");
    m_percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_percent->setMinimumWidth(m_percent->fontMetrics().horizontalAdvance("100%"));
    progressRow->addWidget(m_percent);
    layout->addLayout(progressRow);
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
    if (!m_busy) { QDialog::reject(); return; }
    if (m_cancelFile.isEmpty()) return;
    QFile cancel(m_cancelFile);
    if (cancel.open(QIODevice::NewOnly | QIODevice::WriteOnly) || cancel.exists())
    {
        m_alternate->hide();
        showProgress({"Stopping setup. You can continue the next time you open Barista."});
    }
}

void WindowsSetup::page(const QString& heading, const QString& body, const QString& primary,
                        std::function<void()> onPrimary, const QString& alternate,
                        std::function<void()> onAlternate)
{
    m_stage->hide();
    m_heading->setText(heading);
    showProgress({body});
    m_progress->setVisible(m_busy);
    m_primary->setText(primary);
    m_primary->setVisible(!primary.isEmpty());
    m_alternate->setText(alternate);
    m_alternate->setVisible(!alternate.isEmpty());
    m_support->setEnabled(!m_busy);
    m_primaryAction = std::move(onPrimary);
    m_alternateAction = std::move(onAlternate);
}

void WindowsSetup::showProgress(const SetupProgress& step)
{
    if (step.stage >= 1 && step.stage <= EnvironmentStages.size())
    {
        m_stage->setText(QString("Step %1 of %2").arg(step.stage).arg(EnvironmentStages.size()));
        m_stage->show();
        m_heading->setText(EnvironmentStages.at(step.stage - 1));
    }
    m_body->setText(step.message);
    m_progress->setAccessibleDescription(step.message);
    const bool measured = step.maximum > 0 && step.value >= 0 && step.value <= step.maximum;
    if (measured)
    {
        const int percent = step.value == step.maximum ? 100 :
            qMin(99, int(100.0 * step.value / step.maximum));
        const bool scale = step.maximum > std::numeric_limits<int>::max();
        m_progress->setRange(0, scale ? 100 : int(step.maximum));
        m_progress->setValue(scale ? percent : int(step.value));
        m_percent->setText(QString::number(percent) + '%');
    }
    else m_progress->setRange(0, 0);
    m_percent->setVisible(measured);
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
    const auto image = m_operations.image();
    if (!image.present())
    {
        if (!image.backendId.isEmpty())
            page("Create the Linux environment",
                 "Barista downloads Ubuntu to run its GamePad pairing software and Linux Wi-Fi drivers in the background. "
                 "This lets your USB Wi-Fi adapter create the private network your GamePad joins.\n\n"
                 "Allow about 1 GB of downloads and 7 GiB of free disk space.",
                 "Download and create", [this] { begin(SetupAction::ProvisionGuest); });
        else
            page("Linux environment unavailable", image.unavailableMessage(), "Check again", [this] { inspect(); });
        return;
    }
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
    if (action == SetupAction::ProvisionGuest)
    {
        m_cancelFile = m_temp.isValid() ? m_temp.filePath("cancel") : QString();
        if (m_cancelFile.isEmpty() || (QFile::exists(m_cancelFile) && !QFile::remove(m_cancelFile)))
        {
            page("Setup needs a temporary folder", "Check the Windows temporary folder and try again.", "Try again", [this] { inspect(); });
            return;
        }
    }
    m_busy = true;
    QString heading;
    if (action == SetupAction::EnableHypervisor) heading = "Enabling Windows Hypervisor Platform…";
    else if (action == SetupAction::InstallUsb) heading = "Installing USB support…";
    else if (action == SetupAction::InitializeGuest) heading = "Starting the Barista service";
    if (action == SetupAction::ProvisionGuest)
    {
        page({}, {}, {}, {}, "Cancel setup", [this] { reject(); });
        showProgress({"Checking for an existing download…", 0, 0, 1});
    }
    else if (action == SetupAction::InitializeGuest)
    {
        page(heading, {}, {}, {});
        showProgress({"Starting the service and checking its connection…", 0, 0,
                      m_operations.image().backendId.isEmpty() ? 0 : 3});
    }
    else page(heading, "Complete the Windows approval prompt if one appears.", {}, {});
    m_operations.run(action, this, m_cancelFile, [this](const SetupProgress& step) {
        if (m_cancelFile.isEmpty() || !QFile::exists(m_cancelFile)) showProgress(step);
    }, [this, action](int code, const QString& message) {
        m_busy = false;
        const bool cancelled = !m_cancelFile.isEmpty() && QFile::exists(m_cancelFile);
        m_cancelFile.clear();
        if (cancelled) { QDialog::reject(); return; }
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
            const auto image = m_operations.image();
            if (!image.present()) { inspect(); return; }
            m_settings.setValue(ReadyBackend, image.backendId);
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
