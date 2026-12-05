#include "windows_update_panel.h"
#include "update_checker.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

WindowsUpdatePanel::WindowsUpdatePanel(UpdateChecker* checker, bool smokeTest, QWidget* parent)
    : QWidget(parent), m_checker(checker)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* preferences = new QHBoxLayout;
    auto* channelLabel = new QLabel("Update channel", this);
    m_channel = new QComboBox(this);
    m_channel->setObjectName("updateChannel");
    m_channel->addItem("Stable", "stable");
    m_channel->addItem("Preview", "preview");
    m_channel->setCurrentIndex(checker->Channel() == "preview" ? 1 : 0);
    channelLabel->setBuddy(m_channel);
    preferences->addWidget(channelLabel);
    preferences->addWidget(m_channel);
    preferences->addStretch();
    auto* automatic = new QCheckBox("Check for updates daily", this);
    automatic->setObjectName("automaticUpdates");
    automatic->setChecked(smokeTest || QSettings().value("updates/enabled", true).toBool());
    preferences->addWidget(automatic);
    layout->addLayout(preferences);

    m_status = new QLabel(this);
    m_status->setObjectName("updateStatus");
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_status);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    layout->addWidget(m_progress);
    m_sessionHint = new QLabel("You can install the update when Barista is idle.", this);
    m_sessionHint->setObjectName("updateSessionHint");
    m_sessionHint->setWordWrap(true);
    m_sessionHint->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_sessionHint);
    auto* buttons = new QHBoxLayout;
    m_check = new QPushButton("Check for updates", this);
    m_check->setObjectName("checkUpdates");
    m_download = new QPushButton("Download update", this);
    m_download->setObjectName("downloadUpdate");
    m_install = new QPushButton("Close Barista and install", this);
    m_install->setObjectName("installUpdate");
    m_cancel = new QPushButton("Cancel", this);
    m_cancel->setObjectName("cancelUpdate");
    m_notes = new QPushButton("Release notes", this);
    m_notes->setObjectName("updateReleaseNotes");
    buttons->addWidget(m_check);
    buttons->addWidget(m_download);
    buttons->addWidget(m_install);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_notes);
    layout->addLayout(buttons);

    connect(m_notes, &QPushButton::clicked, this, [this] {
        const auto tag = (m_channel->currentData() == "preview" ? "build-" : "v") + m_available;
        QDesktopServices::openUrl(QUrl("https://github.com/BetaZay/Barista/releases/tag/" + tag));
    });
    connect(automatic, &QCheckBox::toggled, this, [smokeTest](bool enabled) {
        if (!smokeTest) QSettings().setValue("updates/enabled", enabled);
    });
    connect(m_channel, &QComboBox::currentIndexChanged, this, [this, checker, smokeTest] {
        if (smokeTest) return;
        checker->SetChannel(m_channel->currentData().toString());
        checker->Check(true);
    });
    connect(m_check, &QPushButton::clicked, this, [checker, smokeTest] {
        if (!smokeTest) checker->Check(true);
    });
    connect(m_download, &QPushButton::clicked, this, [this, checker, smokeTest] {
        if (!smokeTest && !m_available.isEmpty()) checker->Install(m_available);
    });
    connect(m_install, &QPushButton::clicked, this, [this] {
        if (m_ready.isEmpty() || m_sessionBusy || m_checkingSession) return;
        m_checkingSession = true;
        m_status->setText("Checking for active GamePad sessions…");
        RefreshActions();
        emit CheckServiceIdle(++m_request);
    });
    connect(m_cancel, &QPushButton::clicked, this, [this, checker] {
        m_ready.clear();
        m_checkingSession = false;
        checker->Cancel();
        RefreshActions();
    });
    connect(checker, &UpdateChecker::AvailabilityCleared, this, [this] {
        m_available.clear();
        m_ready.clear();
        m_checkingSession = false;
        RefreshActions();
    });
    connect(checker, &UpdateChecker::UpdateAvailable, this, [this](const QString& version) {
        m_available = version;
        RefreshActions();
    });
    connect(checker, &UpdateChecker::BusyChanged, this, [this](bool working) {
        m_working = working;
        RefreshActions();
    });
    connect(checker, &UpdateChecker::InstallReady, this, [this](const QString& version) {
        m_ready = version;
        RefreshActions();
    });
    RefreshActions();
}

void WindowsUpdatePanel::ServiceIdleChecked(quint64 request, const QString& reason)
{
    if (!m_checkingSession || request != m_request) return;
    m_checkingSession = false;
    RefreshActions();
    if (!reason.isEmpty()) m_status->setText(reason);
    else if (m_sessionBusy) m_status->setText("End the active Barista session before installing the update.");
    else if (!m_ready.isEmpty() && m_checker->LaunchInstaller()) emit InstallerLaunched();
}

void WindowsUpdatePanel::SetSessionBusy(bool busy)
{
    if (m_sessionBusy == busy) return;
    m_sessionBusy = busy;
    RefreshActions();
}

void WindowsUpdatePanel::RefreshActions()
{
    m_check->setEnabled(!m_working && !m_checkingSession);
    m_channel->setEnabled(!m_working && !m_checkingSession);
    m_download->setVisible(!m_available.isEmpty() && m_ready.isEmpty() && !m_working);
    m_install->setVisible(!m_ready.isEmpty() && !m_working);
    m_install->setEnabled(!m_sessionBusy && !m_checkingSession);
    m_sessionHint->setVisible(!m_ready.isEmpty() && m_sessionBusy);
    m_cancel->setVisible(m_working || !m_ready.isEmpty());
    m_notes->setVisible(!m_available.isEmpty());
    m_progress->setVisible(m_working || m_checkingSession);
}
