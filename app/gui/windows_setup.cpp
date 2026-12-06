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
#include <QFrame>
#include <QStyle>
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
const QStringList BackendUpdateStages = {
    "Preparing the backend update",
    "Updating Barista in Linux",
    "Checking the updated backend",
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
    setWindowTitle("Barista setup");
    setWindowIcon(QApplication::windowIcon());
    resize(520, 300);
    // Matches the main window: paper ground, one white card, ink text and the
    // blue used for progress and the primary action.
    setStyleSheet(R"(
        QDialog { background: #edefea; }
        QWidget { color: #17212b; font-family: "Figtree", "Segoe UI", sans-serif; font-size: 13px; }
        QLabel { background: transparent; }
        QLabel#setupTitle { font-size: 15px; font-weight: 700; }
        QFrame#setupCard { background: #ffffff; border-radius: 20px; }
        QLabel#setupStage { color: #0a6fb3; font-size: 12px; font-weight: 600; }
        QLabel#setupHeading { font-size: 19px; font-weight: 700; }
        QLabel#setupBody { color: #3d4842; }
        QLabel#setupPercent { color: #525e57; font-weight: 600; }
        QLabel[trackDot="true"] { background: #ffffff; border: 2px solid #d0d6ce; border-radius: 6px; }
        QLabel[trackDot="true"][lit="true"] { background: #0a6fb3; border-color: #0a6fb3; }
        QFrame[trackLine="true"] { background: #d9ded7; border: 0; }
        QFrame[trackLine="true"][lit="true"] { background: #0a6fb3; }
        QProgressBar { background: #e2e6e0; border: 0; border-radius: 3px; min-height: 6px; max-height: 6px; }
        QProgressBar::chunk { background: #0a6fb3; border-radius: 3px; }
        QPushButton { background: #ffffff; border: 1px solid #cbd2ca; border-radius: 10px; padding: 9px 16px; }
        QPushButton:hover { background: #f4f6f3; }
        QPushButton:focus { border-color: #0a6fb3; }
        QPushButton:disabled { color: #7b867f; background: #f1f3ef; border-color: #dde1db; }
        QPushButton#setupPrimary { background: #0a6fb3; border: 0; color: #ffffff; font-weight: 700; padding: 10px 20px; }
        QPushButton#setupPrimary:hover { background: #08548a; }
        QPushButton#setupPrimary:focus { border: 2px solid #8ccbf0; }
        QPushButton#setupSupport { background: transparent; border: 0; color: #0a6fb3; font-weight: 600; padding: 9px 4px; }
        QPushButton#setupSupport:hover { color: #08548a; }
        QPushButton#setupSupport:disabled { color: #7b867f; }
    )");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 18);
    layout->setSpacing(14);
    auto* header = new QHBoxLayout;
    header->setSpacing(10);
    auto* logo = new QLabel(this);
    logo->setPixmap(QApplication::windowIcon().pixmap(56, 56));
    logo->setScaledContents(true);
    logo->setFixedSize(28, 28);
    header->addWidget(logo);
    auto* title = new QLabel("Barista", this);
    title->setObjectName("setupTitle");
    header->addWidget(title);
    header->addStretch();
    // Three environment steps drawn as a small path, like the main window's connection path.
    m_track = new QWidget(this);
    m_track->setObjectName("setupTrack");
    auto* track = new QHBoxLayout(m_track);
    track->setContentsMargins(0, 0, 0, 0);
    track->setSpacing(0);
    for (size_t i = 0; i < m_trackDots.size(); ++i)
    {
        m_trackDots[i] = new QLabel(m_track);
        m_trackDots[i]->setProperty("trackDot", true);
        m_trackDots[i]->setFixedSize(12, 12);
        track->addWidget(m_trackDots[i]);
        if (i + 1 < m_trackDots.size())
        {
            m_trackLines[i] = new QFrame(m_track);
            m_trackLines[i]->setProperty("trackLine", true);
            m_trackLines[i]->setFixedSize(28, 2);
            track->addWidget(m_trackLines[i]);
        }
    }
    m_track->hide();
    header->addWidget(m_track);
    layout->addLayout(header);
    auto* card = new QFrame(this);
    card->setObjectName("setupCard");
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(22, 20, 22, 22);
    cardLayout->setSpacing(10);
    m_stage = new QLabel(card);
    m_stage->setObjectName("setupStage");
    m_stage->hide();
    cardLayout->addWidget(m_stage);
    m_heading = new QLabel("Checking this PC…", card);
    m_heading->setObjectName("setupHeading");
    m_heading->setWordWrap(true);
    cardLayout->addWidget(m_heading);
    m_body = new QLabel(card);
    m_body->setObjectName("setupBody");
    m_body->setTextFormat(Qt::PlainText);
    m_body->setWordWrap(true);
    m_body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cardLayout->addWidget(m_body);
    cardLayout->addStretch();
    m_progress = new QProgressBar(card);
    m_progress->setObjectName("setupProgress");
    m_progress->setAccessibleName("Current step progress");
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    auto* progressRow = new QHBoxLayout;
    progressRow->setSpacing(12);
    progressRow->addWidget(m_progress, 1);
    m_percent = new QLabel(card);
    m_percent->setObjectName("setupPercent");
    m_percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_percent->setMinimumWidth(m_percent->fontMetrics().horizontalAdvance("100%") + 4);
    progressRow->addWidget(m_percent);
    cardLayout->addLayout(progressRow);
    layout->addWidget(card, 1);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);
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
    m_track->hide();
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
    const auto& stages = m_updatingBackend ? BackendUpdateStages : EnvironmentStages;
    if (step.stage >= 1 && step.stage <= stages.size())
    {
        m_stage->setText(QString("Step %1 of %2").arg(step.stage).arg(stages.size()));
        m_stage->show();
        m_heading->setText(stages.at(step.stage - 1));
        for (size_t i = 0; i < m_trackDots.size(); ++i)
        {
            m_trackDots[i]->setProperty("lit", int(i) < step.stage);
            m_trackDots[i]->style()->unpolish(m_trackDots[i]);
            m_trackDots[i]->style()->polish(m_trackDots[i]);
            if (i < m_trackLines.size())
            {
                m_trackLines[i]->setProperty("lit", int(i) + 1 < step.stage);
                m_trackLines[i]->style()->unpolish(m_trackLines[i]);
                m_trackLines[i]->style()->polish(m_trackLines[i]);
            }
        }
        m_track->show();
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
        m_updatingBackend = image.environmentPresent();
        if (m_updatingBackend)
            begin(SetupAction::ProvisionGuest);
        else if (!image.backendId.isEmpty())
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
        showProgress({m_updatingBackend ? "Using the Linux environment already on this PC."
                                        : "Checking for an existing download…", 0, 0, 1});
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
