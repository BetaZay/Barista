#include "window.h"
#include "amiibo_catalog.h"
#ifdef Q_OS_WIN
#include "../windows/host_inventory.h"
#include "windows_update_panel.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUuid>
#endif
#include "../service_integration.h"
#include "desktop_streamer.h"
#include "desktop_backend.h"
#ifdef BARISTA_X11_CAPTURE
#include "x11_capture.h"
#endif
#include <QGuiApplication>
#include <QScreen>
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <QWindowCapture>
#endif
#include "cafe_icons.h"
#include "cafe_theme.h"
#include "ui_icons.h"
#include "pairing_pattern.h"
#include "update_checker.h"
#include "support_export.h"
#include "api/diagnostics.h"
#ifdef BARISTA_LINUX_CONTROL
#include "../gamepad_subnet_warning.h"
#endif
#include <QApplication>
#include <QButtonGroup>
#include <QTabBar>
#include <QScrollArea>
#include <QClipboard>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QColor>
#include <QDialogButtonBox>
#include <QDialog>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QGridLayout>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QShowEvent>
#include <QHideEvent>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QListWidget>
#include <QInputDialog>
#include <QMenu>
#include <QAction>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPainter>
#include <QImage>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QDir>
#include <array>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QUrl>
#include <QShortcut>
#include <QStyle>

namespace {
void OpenAppImageGuide()
{
    QDesktopServices::openUrl(QUrl("https://github.com/ProjectBarista/Barista/blob/main/docs/appimage.md"));
}

class PairingProgressLabel final : public QLabel
{
public:
    explicit PairingProgressLabel(QWidget* parent) : QLabel(parent)
    {
        m_opacity = new QGraphicsOpacityEffect(this);
        m_opacity->setOpacity(1.0);
        setGraphicsEffect(m_opacity);
        m_breathing = new QPropertyAnimation(m_opacity,"opacity",this);
        m_breathing->setObjectName("pairingBreathing");
        m_breathing->setDuration(4000);
        m_breathing->setStartValue(1.0);
        m_breathing->setEndValue(0.55);
        // A full, smoothly eased fade out and back in, without disappearing.
        m_breathing->setEasingCurve(QEasingCurve::SineCurve);
        m_breathing->setLoopCount(-1);
    }

    void SetBreathing(bool enabled)
    {
        m_enabled = enabled;
        UpdateAnimation();
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        QLabel::showEvent(event);
        UpdateAnimation();
    }

    void hideEvent(QHideEvent* event) override
    {
        QLabel::hideEvent(event);
        m_breathing->stop();
        m_opacity->setOpacity(1.0);
    }

private:
    void UpdateAnimation()
    {
        if (m_enabled && isVisible())
        {
            if (m_breathing->state() != QAbstractAnimation::Running) m_breathing->start();
        }
        else
        {
            m_breathing->stop();
            m_opacity->setOpacity(1.0);
        }
    }

    QGraphicsOpacityEffect* m_opacity;
    QPropertyAnimation* m_breathing;
    bool m_enabled = false;
};

enum class Tone { Neutral, Good, Warning, Bad };

bool ValidAdapterId(const QString& name)
{
#ifdef Q_OS_WIN
    const QUuid id(name);
    if (!id.isNull() && id.toString() == name) return true;
#endif
    return barista::api::ValidInterfaceName(name.toStdString());
}

QString InterfaceName(const QComboBox* combo)
{
    if (combo->isEditable() && ValidAdapterId(combo->currentText()))
        return combo->currentText();
    if (combo->isEditable() && combo->currentIndex() >= 0 &&
        combo->currentText() != combo->itemText(combo->currentIndex()))
        return combo->currentText();
    const QString data = combo->currentData().toString();
    return data.isEmpty() ? combo->currentText() : data;
}

void SelectInterface(QComboBox* combo, const QString& interface)
{
    const int index = combo->findData(interface);
    if (index >= 0) combo->setCurrentIndex(index);
    else if (ValidAdapterId(interface)) {
        combo->addItem(interface + " (saved adapter)",interface);
        combo->setCurrentIndex(combo->count() - 1);
    }
}

bool IsWifiInterface(const QNetworkInterface& interface)
{
    if (interface.type() == QNetworkInterface::Wifi)
        return true;

#ifdef Q_OS_LINUX
    return QFileInfo::exists(
        "/sys/class/net/" + interface.name() + "/phy80211");
#else
    return false;
#endif
}

QString LinuxAdapterLabel(const QString& interface)
{
    const QString device = QFileInfo("/sys/class/net/" + interface + "/device").canonicalFilePath();
    const QString driver = QFileInfo("/sys/class/net/" + interface + "/device/driver").canonicalFilePath();
    const bool usb = device.contains("/usb",Qt::CaseInsensitive) || driver.contains("8821au",Qt::CaseInsensitive);
    const QString model = driver.contains("8852be",Qt::CaseInsensitive) ? "Realtek RTL8852BE" :
        driver.contains("8821au",Qt::CaseInsensitive) || driver.contains("8821a",Qt::CaseInsensitive)
            ? "Realtek RTL8821AU" : "Wi-Fi adapter";
    return QString("%1 · %2 (%3)").arg(usb ? "USB" : "Internal",model,interface);
}

void SetTone(QLabel* label, Tone tone, bool bold = false)
{
    QString color = "#3d4842";
    if (tone == Tone::Good) color = "#1e6b45";
    if (tone == Tone::Warning) color = "#8a5300";
    if (tone == Tone::Bad) color = "#a3302a";
    label->setStyleSheet(QString("color: %1;%2").arg(color, bold ? " font-weight: 600;" : ""));
}

void Repolish(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

QFrame* Card(QWidget* parent, const QString& name = {})
{
    auto* card = new QFrame(parent);
    card->setProperty("card",true);
    if (!name.isEmpty()) card->setObjectName(name);
    return card;
}

QLabel* SectionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text,parent);
    label->setProperty("subheading",true);
    return label;
}

QIcon StateIcon(UiSymbol symbol, const QColor& off, const QColor& on)
{
    QIcon icon;
    for (const qreal ratio : {1.0, 2.0}) {
        icon.addPixmap(UiPixmap(symbol,off,18,ratio),QIcon::Normal,QIcon::Off);
        icon.addPixmap(UiPixmap(symbol,on,18,ratio),QIcon::Normal,QIcon::On);
    }
    return icon;
}

// A Home mode row: an icon tile, the mode name and a one-line summary.
QPushButton* ModeOption(UiSymbol symbol, const QString& title, const QString& detail, QWidget* parent)
{
    auto* button = new QPushButton(parent);
    button->setProperty("modeOption",true);
    button->setCheckable(true);
    button->setAccessibleName(title);
    button->setAccessibleDescription(detail);
    button->setMinimumHeight(54);
    button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    auto* row = new QHBoxLayout(button);
    row->setContentsMargins(12,9,12,9);
    row->setSpacing(12);
    auto* tile = new QLabel(button);
    tile->setProperty("modeTile",true);
    tile->setFixedSize(34,34);
    tile->setAlignment(Qt::AlignCenter);
    row->addWidget(tile);
    auto* text = new QVBoxLayout;
    text->setSpacing(1);
    auto* name = new QLabel(title,button);
    name->setProperty("modeTitle",true);
    auto* summary = new QLabel(detail,button);
    summary->setProperty("modeDetail",true);
    text->addWidget(name);
    text->addWidget(summary);
    row->addLayout(text,1);
    for (auto* label : {tile,name,summary}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto paint = [button,tile,symbol](bool checked) {
        const qreal ratio = 2.0;
        tile->setPixmap(UiPixmap(symbol,QColor(checked ? "#ffffff" : "#3d4842"),18,ratio));
        tile->setProperty("selected",checked);
        Repolish(tile);
    };
    QObject::connect(button,&QPushButton::toggled,button,paint);
    paint(false);
    return button;
}

void ConfigureForm(QFormLayout* form)
{
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(10);
}

QString SavedGamePadsFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/barista-wiiu/gamepads.ini";
}

QMap<QString,QString> LoadSavedGamePadsCache()
{
    QMap<QString,QString> records;
    QSettings settings(SavedGamePadsFile(),QSettings::IniFormat);
    const int count = settings.beginReadArray("gamepads");
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        const QString mac = settings.value("mac").toString();
        if (!mac.isEmpty()) records.insert(mac,settings.value("name").toString());
    }
    settings.endArray();
    return records;
}

void SaveSavedGamePadsCache(const QMap<QString,QString>& records)
{
    const QFileInfo file(SavedGamePadsFile());
    QDir().mkpath(file.absolutePath());
    QSettings settings(file.absoluteFilePath(),QSettings::IniFormat);
    settings.remove("gamepads");
    settings.beginWriteArray("gamepads");
    int index = 0;
    for (auto it = records.cbegin(); it != records.cend(); ++it) {
        settings.setArrayIndex(index++);
        settings.setValue("mac",it.key());
        settings.setValue("name",it.value());
    }
    settings.endArray();
    settings.sync();
}

QLabel* FormHint(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text,parent);
    label->setWordWrap(true);
    label->setProperty("hint",true);
    return label;
}

QPixmap AppLogoPreview(const QString& path)
{
    if (!path.endsWith(".i420")) return QPixmap(path);
    constexpr int width = 864, height = 480;
    constexpr qsizetype bytes = width * height * 3 / 2;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() != bytes) return {};
    const auto i420 = input.readAll();
    if (i420.size() != bytes) return {};
    const auto* data = reinterpret_cast<const uchar*>(i420.constData());
    const auto* u = data + width * height;
    const auto* v = u + width * height / 4;
    QImage image(width,height,QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        auto* output = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const int c = std::max(0,int(data[y * width + x]) - 16);
            const int d = int(u[(y / 2) * (width / 2) + x / 2]) - 128;
            const int e = int(v[(y / 2) * (width / 2) + x / 2]) - 128;
            output[x] = qRgb(std::clamp((298 * c + 409 * e + 128) >> 8,0,255),
                std::clamp((298 * c - 100 * d - 208 * e + 128) >> 8,0,255),
                std::clamp((298 * c + 516 * d + 128) >> 8,0,255));
        }
    }
    return QPixmap::fromImage(image);
}

QString SuggestedRegulatoryCountry()
{
    return QLocale::territoryToCode(QLocale::system().territory()).toUpper();
}
}

Window::Window(bool smokeTest)
{
    m_smokeTest = smokeTest;
    m_client.setParent(this);
    m_desktop = new DesktopStreamer(this);
    if (!smokeTest) {
        connect(m_desktop, &DesktopStreamer::Input, &m_client, &ControlClient::SubmitDesktopInput);
        connect(m_desktop, &DesktopStreamer::Text, &m_client, &ControlClient::SubmitDesktopText);
    }
    setWindowTitle("Barista");
    setWindowIcon(QIcon(":/barista/barista-logo.png"));
    // A tall companion window; it never asks for more than the screen can show.
    const QRect screenArea = QGuiApplication::primaryScreen()
        ? QGuiApplication::primaryScreen()->availableGeometry() : QRect(0,0,1280,800);
    resize(460,std::clamp(int(screenArea.height() * 0.92),600,860));
    setMinimumSize(420,560);
    ApplyCafeTheme(this);
    const QColor ink("#17212b"), secondary("#3d4842"), accent("#0a6fb3");

    auto* quitAction = new QAction("Quit Barista",this);
    quitAction->setObjectName("quitAction");
    quitAction->setShortcut(QKeySequence::Quit);
    addAction(quitAction);
    connect(quitAction,&QAction::triggered,this,&Window::Quit);

    auto* root = new QWidget(this);
    root->setObjectName("appRoot");
    auto* rootLayout = new QVBoxLayout(root);
    rootLayout->setContentsMargins(0,0,0,0);
    rootLayout->setSpacing(0);

    auto* header = new QWidget(root);
    header->setObjectName("header");
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(20,14,16,10);
    headerLayout->setSpacing(10);
    auto* logo = new QLabel(header);
    logo->setObjectName("homeLogo");
    logo->setPixmap(QPixmap(":/barista/barista-logo.png").scaled(60,60,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    logo->setScaledContents(true);
    logo->setFixedSize(30,30);
    headerLayout->addWidget(logo);
    auto* title = new QLabel("Barista",header);
    title->setObjectName("appTitle");
    headerLayout->addWidget(title);
    headerLayout->addStretch();
    m_status = new QLabel(header);
    m_status->setObjectName("sessionStatus");
    headerLayout->addWidget(m_status);
    auto* quitButton = new QPushButton(UiIcon(UiSymbol::Power,secondary),QString(),header);
    quitButton->setObjectName("quitButton");
    quitButton->setProperty("iconOnly",true);
    quitButton->setIconSize(QSize(18,18));
    quitButton->setToolTip("Quit Barista");
    quitButton->setAccessibleName("Quit Barista");
    quitButton->setFocusPolicy(Qt::TabFocus);
    connect(quitButton,&QPushButton::clicked,this,&Window::Quit);
    headerLayout->addWidget(quitButton);
    rootLayout->addWidget(header);

    auto* messageWrap = new QWidget(root);
    auto* messageWrapLayout = new QVBoxLayout(messageWrap);
    messageWrapLayout->setContentsMargins(20,0,20,10);
    m_messageFrame = new QFrame(messageWrap);
    m_messageFrame->setObjectName("message");
    auto* messageLayout = new QHBoxLayout(m_messageFrame);
    messageLayout->setContentsMargins(14,10,14,10);
    m_message = new QLabel(m_messageFrame);
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    messageLayout->addWidget(m_message);
    messageWrapLayout->addWidget(m_messageFrame);
    m_messageFrame->hide();
    rootLayout->addWidget(messageWrap);

    m_tabs = new QTabWidget(root);
    m_tabs->setObjectName("mainPages");
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->hide();
    rootLayout->addWidget(m_tabs,1);

    auto* navigation = new QWidget(root);
    navigation->setObjectName("bottomNav");
    auto* navLayout = new QHBoxLayout(navigation);
    navLayout->setContentsMargins(20,8,20,16);
    navLayout->setSpacing(4);
    auto* navGroup = new QButtonGroup(this);
    const QStringList pages{"Home","GamePads","Settings"};
    const std::array navIcons{UiSymbol::Home,UiSymbol::GamePads,UiSymbol::Settings};
    for (int i = 0; i < pages.size(); ++i) {
        auto* button = new QPushButton(StateIcon(navIcons[i],secondary,QColor("#ffffff")),pages[i],navigation);
        button->setObjectName("nav" + pages[i]);
        button->setProperty("nav",true);
        button->setCheckable(true);
        button->setIconSize(QSize(18,18));
        navGroup->addButton(button,i);
        navLayout->addWidget(button,1);
    }
    navGroup->button(0)->setChecked(true);
    connect(navGroup,&QButtonGroup::idClicked,m_tabs,&QTabWidget::setCurrentIndex);
    connect(m_tabs,&QTabWidget::currentChanged,this,[navGroup](int index) {
        if (auto* button = navGroup->button(index)) button->setChecked(true);
    });

    auto scrollPage = [](QWidget* parent, QWidget* content) {
        auto* scroll = new QScrollArea(parent);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidget(content);
        return scroll;
    };

    // ---- Home: connection path, live session, mode, primary action ----
    auto* home = new QWidget(m_tabs);
    home->setObjectName("homePage");
    home->setProperty("page",true);
    auto* homeLayout = new QVBoxLayout(home);
    homeLayout->setContentsMargins(0,0,0,0);
    homeLayout->setSpacing(0);
    auto* homeContent = new QWidget(home);
    auto* content = new QVBoxLayout(homeContent);
    content->setContentsMargins(20,2,20,12);
    content->setSpacing(14);

    m_pathCard = Card(homeContent,"connectionPath");
    auto* pathLayout = new QVBoxLayout(m_pathCard);
    pathLayout->setContentsMargins(12,12,12,10);
    pathLayout->setSpacing(0);
    const std::array nodeIcons{UiSymbol::Computer,UiSymbol::Wifi,UiSymbol::GamePad};
    const std::array nodeNames{"pcNode","adapterNode","gamepadNode"};
    for (size_t i = 0; i < m_nodes.size(); ++i) {
        auto& node = m_nodes[i];
        auto* row = new QHBoxLayout;
        row->setSpacing(12);
        auto* rail = new QVBoxLayout;
        rail->setSpacing(0);
        rail->setContentsMargins(0,6,0,0);
        node.dot = new QLabel(m_pathCard);
        node.dot->setObjectName(QString(nodeNames[i]) + "Dot");
        node.dot->setProperty("pathDot",true);
        node.dot->setProperty("symbol",static_cast<int>(nodeIcons[i]));
        node.dot->setFixedSize(40,40);
        node.dot->setAlignment(Qt::AlignCenter);
        rail->addWidget(node.dot,0,Qt::AlignHCenter);
        if (i + 1 < m_nodes.size()) {
            node.line = new QFrame(m_pathCard);
            node.line->setObjectName("pathLine");
            node.line->setFixedWidth(3);
            node.line->setMinimumHeight(14);
            rail->addWidget(node.line,1,Qt::AlignHCenter);
        } else rail->addStretch();
        row->addLayout(rail);
        node.column = new QVBoxLayout;
        node.column->setSpacing(4);
        node.column->setContentsMargins(0,0,0,i + 1 < m_nodes.size() ? 8 : 2);
        node.title = new QLabel(m_pathCard);
        node.title->setProperty("nodeTitle",true);
        node.title->setTextFormat(Qt::PlainText);
        node.title->setWordWrap(true);
        auto* detail = new PairingProgressLabel(m_pathCard);
        detail->setObjectName(QString(nodeNames[i]) + "Detail");
        detail->setProperty("nodeDetail",true);
        detail->setWordWrap(true);
        node.detail = detail;
        auto* text = new QVBoxLayout;
        text->setSpacing(2);
        text->setContentsMargins(10,8,10,8);
        text->addWidget(node.title);
        text->addWidget(node.detail);
        if (i == 1) {
            // The adapter step opens an inline picker instead of sending people to Settings.
            m_adapterNode = new QPushButton(m_pathCard);
            m_adapterNode->setObjectName("adapterNodeButton");
            m_adapterNode->setProperty("node",true);
            m_adapterNode->setAccessibleName("Choose the GamePad Wi-Fi adapter");
            auto* nodeRow = new QHBoxLayout(m_adapterNode);
            nodeRow->setContentsMargins(0,0,10,0);
            nodeRow->addLayout(text,1);
            auto* chevron = new QLabel(m_adapterNode);
            chevron->setObjectName("adapterChevron");
            chevron->setPixmap(UiPixmap(UiSymbol::ChevronRight,QColor("#7b867f"),16,2.0));
            nodeRow->addWidget(chevron);
            for (auto* label : {node.title,node.detail,chevron}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
            // A push button ignores its child layout when sizing, so give it the text's height.
            node.detail->setWordWrap(false);
            m_adapterNode->setMinimumHeight(58);
            m_adapterNode->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
            node.column->addWidget(m_adapterNode);
            m_adapterChoices = new QWidget(m_pathCard);
            m_adapterChoices->setObjectName("adapterChoices");
            m_adapterChoicesLayout = new QVBoxLayout(m_adapterChoices);
            m_adapterChoicesLayout->setContentsMargins(10,2,10,6);
            m_adapterChoicesLayout->setSpacing(6);
            m_adapterChoices->hide();
            node.column->addWidget(m_adapterChoices);
        } else {
            node.column->addLayout(text);
        }
        row->addLayout(node.column,1);
        pathLayout->addLayout(row);
    }
    m_deviceTitle = m_nodes[2].title;
    m_deviceTitle->setObjectName("deviceTitle");
    m_deviceTitle->setText("Wii U GamePad");
    m_homeDeviceDetail = m_nodes[2].detail;
    m_homeDeviceDetail->setText("Pair a GamePad to get started.");
    connect(m_adapterNode,&QPushButton::clicked,this,[this] {
        m_adapterPickerOpen = !m_adapterPickerOpen;
        RebuildAdapterChoices();
        ApplyStatus(m_lastStatus);
    });

    m_notice = new QFrame(m_pathCard);
    m_notice->setObjectName("pathNotice");
    m_notice->setProperty("notice","warn");
    auto* noticeLayout = new QVBoxLayout(m_notice);
    noticeLayout->setContentsMargins(12,10,12,10);
    noticeLayout->setSpacing(8);
    m_noticeText = new QLabel(m_notice);
    m_noticeText->setObjectName("pathNoticeText");
    m_noticeText->setWordWrap(true);
    m_noticeText->setTextFormat(Qt::PlainText);
    noticeLayout->addWidget(m_noticeText);
    auto* noticeActions = new QHBoxLayout;
    noticeActions->setSpacing(8);
    m_noticeFix = new QPushButton(m_notice);
    m_noticeFix->setObjectName("pathNoticeFix");
    m_noticeFix->setProperty("fix",true);
    m_errorRetry = new QPushButton("Retry",m_notice);
    m_errorRetry->setObjectName("errorRetryButton");
    m_errorRetry->setProperty("fix",true);
    m_errorDetails = new QPushButton("View details",m_notice);
    m_errorDetails->setObjectName("errorDetailsButton");
    noticeActions->addWidget(m_noticeFix);
    noticeActions->addWidget(m_errorRetry);
    noticeActions->addWidget(m_errorDetails);
    noticeActions->addStretch();
    noticeLayout->addLayout(noticeActions);
    m_errorDetails->hide(); m_errorRetry->hide(); m_noticeFix->hide();
    m_notice->hide();
    m_nodes[2].column->addWidget(m_notice);
    connect(m_errorDetails,&QPushButton::clicked,this,[this] {
        m_tabs->setCurrentIndex(2); m_settingsTabs->setCurrentIndex(2);
        RefreshDiagnostics();
    });
    connect(m_errorRetry,&QPushButton::clicked,this,[this] {
        if (!m_lastStatus.available) { m_client.Retry(); RefreshDiagnostics(); }
        else if (m_start->isEnabled()) m_start->click();
    });
    connect(m_noticeFix,&QPushButton::clicked,this,[this] {
        const QString action = m_noticeFix->property("action").toString();
        if (action == "service") { m_operationError.clear(); HideMessage(); m_client.Retry(); RefreshDiagnostics(); }
        else if (action == "appimage") OpenAppImageGuide();
        else if (action == "adapter") { m_adapterPickerOpen = true; RebuildAdapterChoices(); ApplyStatus(m_lastStatus); }
        else if (action == "settings") { m_tabs->setCurrentIndex(2); m_settingsTabs->setCurrentIndex(0); m_country->setFocus(); }
    });
    m_hint = new QLabel(m_pathCard);
    m_hint->setObjectName("homeHint");
    m_hint->setProperty("hint",true);
    m_hint->setWordWrap(true);
    m_hint->setContentsMargins(62,4,10,0);
    pathLayout->addWidget(m_hint);
    content->addWidget(m_pathCard);

    m_sessionPanel = Card(homeContent,"sessionPanel");
    auto* sessionLayout = new QVBoxLayout(m_sessionPanel);
    sessionLayout->setContentsMargins(16,14,16,16);
    sessionLayout->setSpacing(12);
    auto* sessionRow = new QHBoxLayout;
    sessionRow->setSpacing(8);
    auto* sessionIcon = new QLabel(m_sessionPanel);
    sessionIcon->setPixmap(UiPixmap(UiSymbol::Wifi,accent,18,2.0));
    sessionRow->addWidget(sessionIcon);
    m_sessionSummary = new QLabel(m_sessionPanel);
    m_sessionSummary->setObjectName("sessionSummary");
    m_sessionSummary->setWordWrap(true);
    sessionRow->addWidget(m_sessionSummary,1);
    m_gamepadBattery = new QLabel(m_sessionPanel);
    m_gamepadBattery->setObjectName("gamepadBattery");
    m_gamepadBattery->setAccessibleName("GamePad battery");
    m_gamepadBattery->setStyleSheet("font-weight: 600;");
    sessionRow->addWidget(m_gamepadBattery);
    sessionLayout->addLayout(sessionRow);
    m_appCard = new QFrame(m_sessionPanel);
    m_appCard->setObjectName("applicationCard");
    auto* appLayout = new QHBoxLayout(m_appCard);
    appLayout->setContentsMargins(0,0,0,0);
    appLayout->setSpacing(12);
    m_appLogo = new QLabel(m_appCard);
    m_appLogo->setObjectName("connectedAppLogo");
    m_appLogo->setFixedSize(56,56);
    m_appLogo->setAlignment(Qt::AlignCenter);
    m_appLogo->setStyleSheet("background: #eef1ec; border-radius: 12px;");
    m_appLogo->setPixmap(UiPixmap(UiSymbol::GamePad,secondary,28,2.0));
    appLayout->addWidget(m_appLogo);
    auto* appText = new QVBoxLayout;
    appText->setSpacing(2);
    m_appName = new QLabel(m_appCard);
    m_appName->setObjectName("applicationName");
    m_appName->setTextFormat(Qt::PlainText);
    m_appName->setWordWrap(true);
    m_appSummary = new QLabel(m_appCard);
    m_appSummary->setObjectName("applicationSummary");
    m_appSummary->setWordWrap(true);
    appText->addWidget(m_appName);
    appText->addWidget(m_appSummary);
    appLayout->addLayout(appText,1);
    sessionLayout->addWidget(m_appCard);
    m_homeCopy = new QPushButton(UiIcon(UiSymbol::Copy,ink),"Copy Barista launch prefix",m_sessionPanel);
    m_homeCopy->setObjectName("homeCopyButton");
    sessionLayout->addWidget(m_homeCopy);
    m_controllerNote = new QLabel(m_sessionPanel);
    m_controllerNote->setObjectName("controllerNote");
    m_controllerNote->setWordWrap(true);
    sessionLayout->addWidget(m_controllerNote);
    m_sessionPanel->hide();
    content->addWidget(m_sessionPanel);

    // Screen sharing for Desktop and Game mirroring. On X11 the source is chosen
    // before connecting; on Wayland the system picker opens after connecting.
    m_desktopPanel = Card(homeContent,"desktopSharingPanel");
    auto* sharing = new QVBoxLayout(m_desktopPanel);
    sharing->setContentsMargins(16,14,16,16);
    sharing->setSpacing(10);
    sharing->addWidget(SectionLabel("Screen to share",m_desktopPanel));
    m_desktopControlsHint = FormHint("Left stick moves the cursor · right stick scrolls · A / ZR clicks · B / ZL right-clicks · "
        "Plus is Enter · Minus is Escape · Y is Tab · X is Backspace · right-stick press opens the keyboard.",m_desktopPanel);
    m_desktopControlsHint->setObjectName("desktopControlsHint");
    sharing->addWidget(m_desktopControlsHint);
    m_desktopSource = new QComboBox(m_desktopPanel);
    m_desktopSource->setObjectName("desktopSourceCombo");
    m_desktopSource->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_desktopSource->setMinimumContentsLength(16);
    sharing->addWidget(m_desktopSource);
    const bool portalSharing = DesktopUsesPortal(QGuiApplication::platformName(), qEnvironmentVariable("XDG_SESSION_TYPE"));
    m_touchMouse = new QCheckBox("Touchscreen as mouse", m_desktopPanel);
    m_touchMouse->setObjectName("desktopTouchMouseCheck");
    m_touchMouse->setChecked(!smokeTest && QSettings().value("desktop/touchMouse", false).toBool());
    m_touchMouse->setVisible(portalSharing);
    m_touchMouse->setToolTip("Tap to click or hold and move to drag. Choose the screen again to enable pointer control. Turning this off releases the pointer immediately.");
    sharing->addWidget(m_touchMouse);
    connect(m_touchMouse, &QCheckBox::toggled, this, [this, portalSharing](bool enabled) {
        if (!m_smokeTest) QSettings().setValue("desktop/touchMouse", enabled);
        if (!enabled) m_desktop->SetTouchMouse(false);
        m_desktopSource->setVisible(!portalSharing || enabled);
        RefreshDesktopSources();
    });
    m_desktopSource->setVisible(!portalSharing || m_touchMouse->isChecked());
    if (portalSharing)
        sharing->addWidget(FormHint("After the GamePad connects, the system sharing picker lists your monitors and windows.",m_desktopPanel));
    m_systemAudio = new QCheckBox("Share system audio", m_desktopPanel);
    m_systemAudio->setObjectName("desktopSystemAudioCheck");
#ifdef BARISTA_DESKTOP_AUDIO
    m_systemAudio->setChecked(!smokeTest && QSettings().value("desktop/systemAudio", true).toBool());
#else
    m_systemAudio->hide();
#endif
    m_systemAudio->setToolTip("Sends all sound from the default PC audio output, including other applications. Does not record the microphone.");
    sharing->addWidget(m_systemAudio);
    connect(m_systemAudio, &QCheckBox::toggled, this, [this](bool enabled) {
        if (!m_smokeTest) QSettings().setValue("desktop/systemAudio", enabled);
        m_desktop->SetSystemAudio(enabled);
    });
    auto* shareRow = new QHBoxLayout;
    shareRow->setSpacing(8);
    m_desktopChoose = new QPushButton(m_desktopPanel);
    m_desktopChoose->setObjectName("desktopChooseSourceButton");
    m_desktopChoose->setText(portalSharing ? "Choose screen…" : "Share selected");
    m_desktopChoose->setToolTip(portalSharing ? "Connect in Desktop or Game mirroring mode, then choose a source in the system sharing picker." : "Stream the monitor or application selected above.");
    m_desktopStop = new QPushButton("Stop sharing",m_desktopPanel);
    m_desktopStop->setObjectName("desktopStopSharingButton");
    shareRow->addWidget(m_desktopChoose,1);
    shareRow->addWidget(m_desktopStop,1);
    sharing->addLayout(shareRow);
    auto* shareRow2 = new QHBoxLayout;
    shareRow2->setSpacing(8);
    m_desktopKeyboard = new QPushButton(UiIcon(UiSymbol::Keyboard,ink),"GamePad keyboard",m_desktopPanel);
    m_desktopKeyboard->setObjectName("desktopKeyboardButton");
    connect(m_desktopKeyboard,&QPushButton::clicked,m_desktop,&DesktopStreamer::ShowKeyboard);
    auto* refreshSources = new QPushButton(UiIcon(UiSymbol::Refresh,ink),"Refresh sources",m_desktopPanel);
    refreshSources->setObjectName("desktopRefreshSourcesButton");
    refreshSources->setVisible(!portalSharing);
    shareRow2->addWidget(m_desktopKeyboard,1);
    shareRow2->addWidget(refreshSources,1);
    sharing->addLayout(shareRow2);
    m_desktopStatus = FormHint("Start a desktop session to share your screen.",m_desktopPanel);
    m_desktopStatus->setObjectName("desktopSharingStatus");
    sharing->addWidget(m_desktopStatus);
    connect(m_desktop,&DesktopStreamer::Status,m_desktopStatus,&QLabel::setText);
    connect(m_desktopChoose,&QPushButton::clicked,this,&Window::StartDesktopSharing);
    connect(m_desktopStop,&QPushButton::clicked,this,[this] {
        m_desktopAttempted = true; m_desktop->Stop();
        m_desktopStatus->setText("Sharing stopped. Choose a source to resume.");
    });
    connect(refreshSources,&QPushButton::clicked,this,&Window::RefreshDesktopSources);
    RefreshDesktopSources();

    auto* modeHeader = new QHBoxLayout;
    modeHeader->setContentsMargins(4,4,4,0);
    auto* modeLabel = SectionLabel("Mode",homeContent);
    modeHeader->addWidget(modeLabel);
    modeHeader->addStretch();
    m_modeHint = new QLabel(homeContent);
    m_modeHint->setObjectName("modeHint");
    m_modeHint->setProperty("hint",true);
    modeHeader->addWidget(m_modeHint);
    content->addLayout(modeHeader);
    m_mode = new QComboBox(homeContent);
    m_mode->setObjectName("modeCombo");
    m_mode->addItem("Screen + controller","real");
#ifdef Q_OS_WIN
    if (smokeTest) {
#endif
    m_mode->addItem("Controller only","controller");
    m_mode->addItem("Desktop","desktop");
    m_mode->addItem("Game mirroring","game-mirroring");
#ifdef Q_OS_WIN
    }
#endif
    m_mode->hide();
    auto* modeButtons = new QButtonGroup(this);
    auto* modes = new QVBoxLayout;
    modes->setSpacing(3);
    m_screenMode = ModeOption(UiSymbol::GamePad,"Screen + controller","Video, audio and controls for supported apps",homeContent);
    m_controllerMode = ModeOption(UiSymbol::Controller,"Controller only","A standard PC gamepad · no screen",homeContent);
    m_desktopMode = ModeOption(UiSymbol::Desktop,"Desktop","Mirror a screen, drive it with the sticks",homeContent);
    m_gameMirroringMode = ModeOption(UiSymbol::Game,"Game mirroring","Steam and PC games with standard controls",homeContent);
    m_screenMode->setObjectName("screenModeButton");
    m_controllerMode->setObjectName("controllerModeButton");
    m_desktopMode->setObjectName("desktopModeButton");
    m_gameMirroringMode->setObjectName("gameMirroringModeButton");
    const std::array modeOptions{m_screenMode,m_controllerMode,m_desktopMode,m_gameMirroringMode};
    for (int i = 0; i < int(modeOptions.size()); ++i) {
        modeButtons->addButton(modeOptions[i],i);
        modes->addWidget(modeOptions[i]);
        // Windows builds offer only the modes their backend supports.
        modeOptions[i]->setVisible(i < m_mode->count());
    }
    connect(modeButtons,&QButtonGroup::idClicked,m_mode,&QComboBox::setCurrentIndex);
    connect(m_mode,qOverload<int>(&QComboBox::currentIndexChanged),this,[modeButtons](int index) {
        if (auto* button = modeButtons->button(index)) button->setChecked(true);
    });
    content->addLayout(modes);
    m_description = FormHint({},homeContent);
    m_description->setObjectName("modeDescription");
    m_description->setContentsMargins(4,0,4,0);
    content->addWidget(m_description);
    content->addWidget(m_desktopPanel);
    content->addStretch();
    homeLayout->addWidget(scrollPage(home,homeContent),1);
    auto* actions = new QWidget(home);
    auto* actionsLayout = new QVBoxLayout(actions);
    actionsLayout->setContentsMargins(20,8,20,0);
    m_start = new QPushButton("Connect GamePad",actions);
    m_start->setObjectName("startButton");
    m_start->setProperty("primary",true);
    m_stop = new QPushButton("Disconnect GamePad",actions);
    m_stop->setObjectName("stopButton");
    m_stop->setProperty("primary",true);
    m_stop->setProperty("quiet",true);
    actionsLayout->addWidget(m_start);
    actionsLayout->addWidget(m_stop);
    homeLayout->addWidget(actions);
    m_tabs->addTab(home,"Home");

    // ---- GamePads: inline pairing and saved pairings ----
    auto* gamepads = new QWidget(m_tabs);
    gamepads->setObjectName("gamepadsPage");
    gamepads->setProperty("page",true);
    auto* gamepadsOuter = new QVBoxLayout(gamepads);
    gamepadsOuter->setContentsMargins(0,0,0,0);
    auto* gamepadsContent = new QWidget(gamepads);
    auto* gamepadsLayout = new QVBoxLayout(gamepadsContent);
    gamepadsLayout->setContentsMargins(20,2,20,16);
    gamepadsLayout->setSpacing(14);
    m_pairPanel = Card(gamepadsContent,"pairingPanel");
    auto* pairingLayout = new QVBoxLayout(m_pairPanel);
    pairingLayout->setContentsMargins(20,18,20,20);
    pairingLayout->setSpacing(12);
    m_pairTitle = new QLabel("Pair a GamePad",m_pairPanel);
    m_pairTitle->setObjectName("pairingTitle");
    m_pairTitle->setProperty("heading",true);
    pairingLayout->addWidget(m_pairTitle);
    m_pairInstructions = new QLabel(m_pairPanel);
    m_pairInstructions->setObjectName("pairingInstructions");
    m_pairInstructions->setWordWrap(true);
    m_pairInstructions->setStyleSheet("color: #3d4842; font-size: 13px;");
    pairingLayout->addWidget(m_pairInstructions);
    m_pairContent = new QStackedWidget(m_pairPanel);
    m_pairContent->setObjectName("pairingContent");
    m_pairStage = new PairingProgressLabel(m_pairContent);
    m_pairStage->setObjectName("pairingStage");
    m_pairStage->setAlignment(Qt::AlignCenter);
    m_pairStage->setWordWrap(true);
    m_pairStage->setMinimumHeight(64);
    m_pairContent->addWidget(m_pairStage);
    m_pairSymbols = new QWidget(m_pairPanel);
    m_pairSymbols->setObjectName("pairingSymbols");
    auto* symbols = new QHBoxLayout(m_pairSymbols);
    symbols->setContentsMargins(0,0,0,0);
    symbols->setSpacing(8);
    m_code = new QLineEdit(m_pairPanel);
    m_code->setObjectName("pairingCode");
    m_code->setReadOnly(true);
    m_code->hide();
    for (size_t i = 0; i < m_pairSymbolLabels.size(); ++i) {
        auto* symbol = new QLabel(m_pairSymbols);
        symbol->setObjectName(QString("pairingSymbol%1").arg(i + 1));
        symbol->setProperty("pairSymbol",true);
        symbol->setAlignment(Qt::AlignCenter);
        symbol->setMinimumHeight(76);
        symbol->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        m_pairSymbolLabels[i] = symbol;
        symbols->addWidget(symbol,1);
    }
    InitializePairingPattern();
    m_pairContent->addWidget(m_pairSymbols);
    pairingLayout->addWidget(m_pairContent);
    auto* pairingHint = FormHint("Already paired? Connect from Home instead.",m_pairPanel);
    pairingHint->setObjectName("pairingHint");
    pairingLayout->addWidget(pairingHint);
    auto* pairButtons = new QHBoxLayout;
    pairButtons->setSpacing(8);
    m_pair = new QPushButton("Pair",m_pairPanel);
    m_pair->setObjectName("pairButton");
    m_pair->setProperty("primary",true);
    m_cancelPair = new QPushButton("Cancel",m_pairPanel);
    m_cancelPair->setObjectName("cancelPairButton");
    m_cancelPair->setProperty("primary",true);
    m_cancelPair->setProperty("quiet",true);
    pairButtons->addWidget(m_pair,1);
    pairButtons->addWidget(m_cancelPair,1);
    pairingLayout->addLayout(pairButtons);
    connect(m_cancelPair,&QPushButton::clicked,this,&Window::CancelPairing);
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape),m_pairPanel);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape,&QShortcut::activated,m_cancelPair,&QPushButton::click);
    connect(this,&Window::PairingStopRequested,&m_client,&ControlClient::Stop);
    gamepadsLayout->addWidget(m_pairPanel);
    auto* savedHeader = new QHBoxLayout;
    savedHeader->setContentsMargins(4,4,0,0);
    savedHeader->addWidget(SectionLabel("Saved",gamepadsContent),1);
    auto* refreshPads = new QPushButton(UiIcon(UiSymbol::Refresh,accent),"Refresh",gamepadsContent);
    refreshPads->setObjectName("refreshGamePadsButton");
    refreshPads->setProperty("link",true);
    connect(refreshPads,&QPushButton::clicked,this,&Window::RefreshSavedGamePads);
    savedHeader->addWidget(refreshPads);
    gamepadsLayout->addLayout(savedHeader);
    m_savedGamePads = new QListWidget(gamepadsContent);
    m_savedGamePads->setObjectName("savedGamePads");
    m_savedGamePads->setIconSize(QSize(28,28));
    m_savedGamePads->setSpacing(4);
    m_savedGamePads->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gamepadsLayout->addWidget(m_savedGamePads);
    m_noGamePads = FormHint("No saved GamePads yet. Pair one above to get started.",gamepadsContent);
    m_noGamePads->setObjectName("emptyGamePadsHint");
    m_noGamePads->setContentsMargins(4,0,4,0);
    gamepadsLayout->addWidget(m_noGamePads);
    auto* savedButtons = new QHBoxLayout;
    savedButtons->setSpacing(8);
    m_renamePair = new QPushButton("Rename",gamepadsContent);
    m_removePair = new QPushButton("Remove pairing…",gamepadsContent);
    m_renamePair->setObjectName("renameGamePadButton");
    m_removePair->setObjectName("removeGamePadButton");
    savedButtons->addWidget(m_renamePair,1);
    savedButtons->addWidget(m_removePair,1);
    gamepadsLayout->addLayout(savedButtons);
    auto* oneAtATime = FormHint("One GamePad session at a time. Pairing uses your GamePad Wi-Fi adapter.",gamepadsContent);
    oneAtATime->setContentsMargins(4,0,4,0);
    gamepadsLayout->addWidget(oneAtATime);

    // ---- amiibo: read a figure on the GamePad's NFC reader ----
    m_amiiboPanel = Card(gamepadsContent,"amiiboPanel");
    auto* amiiboLayout = new QVBoxLayout(m_amiiboPanel);
    amiiboLayout->setContentsMargins(20,18,20,20);
    amiiboLayout->setSpacing(10);
    auto* amiiboTitle = new QLabel("amiibo",m_amiiboPanel);
    amiiboTitle->setObjectName("amiiboTitle");
    amiiboTitle->setProperty("heading",true);
    amiiboLayout->addWidget(amiiboTitle);
    m_amiiboStatus = new QLabel(m_amiiboPanel);
    m_amiiboStatus->setObjectName("amiiboStatus");
    m_amiiboStatus->setWordWrap(true);
    m_amiiboStatus->setStyleSheet("color: #3d4842; font-size: 13px;");
    amiiboLayout->addWidget(m_amiiboStatus);
    m_amiiboResult = new QWidget(m_amiiboPanel);
    auto* resultLayout = new QHBoxLayout(m_amiiboResult);
    resultLayout->setContentsMargins(0,0,0,0);
    resultLayout->setSpacing(12);
    m_amiiboImage = new QLabel(m_amiiboResult);
    m_amiiboImage->setObjectName("amiiboImage");
    m_amiiboImage->setFixedSize(88,108);
    m_amiiboImage->setAlignment(Qt::AlignCenter);
    m_amiiboImage->hide();
    resultLayout->addWidget(m_amiiboImage);
    auto* figureDetails = new QVBoxLayout;
    figureDetails->setSpacing(6);
    figureDetails->setAlignment(Qt::AlignVCenter);
    m_amiiboName = new QLabel(m_amiiboResult);
    m_amiiboName->setObjectName("amiiboName");
    m_amiiboName->setProperty("nodeTitle",true);
    m_amiiboName->setTextFormat(Qt::PlainText);
    m_amiiboName->setWordWrap(true);
    m_amiiboName->hide();
    figureDetails->addWidget(m_amiiboName);
    m_amiiboDetail = new QLabel(m_amiiboResult);
    m_amiiboDetail->setObjectName("amiiboDetail");
    m_amiiboDetail->setTextFormat(Qt::PlainText);
    m_amiiboDetail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_amiiboDetail->setStyleSheet("font-family: monospace; font-size: 12px;");
    m_amiiboDetail->hide();
    figureDetails->addWidget(m_amiiboDetail);
    resultLayout->addLayout(figureDetails,1);
    amiiboLayout->addWidget(m_amiiboResult);
    m_amiiboCatalog = new AmiiboCatalog(this);
    connect(m_amiiboCatalog,&AmiiboCatalog::NameReady,this,[this](const QString& id,const QString& name) {
        if (id != m_amiiboModelId) return;
        m_amiiboName->setText(name);
        m_amiiboName->show();
        m_amiiboImage->setAccessibleName(name);
        UpdateAmiiboPanel(m_lastStatus);
    });
    connect(m_amiiboCatalog,&AmiiboCatalog::ImageReady,this,[this](const QString& id,const QImage& image) {
        if (id != m_amiiboModelId) return;
        const auto scale = m_amiiboImage->devicePixelRatioF();
        auto thumbnail = QPixmap::fromImage(image.scaled(m_amiiboImage->size() * scale,
                                                         Qt::KeepAspectRatio,Qt::SmoothTransformation));
        thumbnail.setDevicePixelRatio(scale);
        m_amiiboImage->setPixmap(thumbnail);
        m_amiiboImage->show();
    });
    connect(m_amiiboCatalog,&AmiiboCatalog::LookupFailed,this,[this](const QString& id) {
        if (id != m_amiiboModelId) return;
        m_amiiboLookupFailed = true;
        UpdateAmiiboPanel(m_lastStatus);
    });
    auto* amiiboButtons = new QHBoxLayout;
    amiiboButtons->setSpacing(8);
    m_amiiboScan = new QPushButton("Scan amiibo",m_amiiboPanel);
    m_amiiboScan->setObjectName("scanAmiiboButton");
    m_amiiboScan->setProperty("primary",true);
    m_amiiboCancel = new QPushButton("Cancel",m_amiiboPanel);
    m_amiiboCancel->setObjectName("cancelAmiiboButton");
    m_amiiboCancel->setProperty("primary",true);
    m_amiiboCancel->setProperty("quiet",true);
    m_amiiboSave = new QPushButton("Save dump…",m_amiiboPanel);
    m_amiiboSave->setObjectName("saveAmiiboButton");
    amiiboButtons->addWidget(m_amiiboScan,1);
    amiiboButtons->addWidget(m_amiiboCancel,1);
    amiiboButtons->addWidget(m_amiiboSave,1);
    amiiboLayout->addLayout(amiiboButtons);
    gamepadsLayout->addWidget(m_amiiboPanel);
    connect(m_amiiboScan,&QPushButton::clicked,this,[this] {
        m_amiiboScanRequested = true;
        m_amiiboError.clear();
        m_client.ScanNfc(15000);
        UpdateAmiiboPanel(m_lastStatus);
    });
    connect(m_amiiboCancel,&QPushButton::clicked,this,[this] { m_client.CancelNfc(); });
    connect(m_amiiboSave,&QPushButton::clicked,this,&Window::SaveAmiiboDump);
    connect(&m_client,&ControlClient::NfcError,this,[this](const QString& error) {
        m_amiiboScanRequested = false;
        m_amiiboError = error.isEmpty() ? QString("The GamePad didn't accept the scan request.") : error;
        UpdateAmiiboPanel(m_lastStatus);
    });
    UpdateAmiiboPanel(m_lastStatus);
    gamepadsLayout->addStretch();
    gamepadsOuter->addWidget(scrollPage(gamepads,gamepadsContent));
    m_tabs->addTab(gamepads,"GamePads");

    connect(m_savedGamePads,&QListWidget::currentRowChanged,this,[this] { ApplyStatus(m_lastStatus); });
    connect(m_renamePair,&QPushButton::clicked,this,[this] {
        auto* item = m_savedGamePads->currentItem(); if (!item) return;
        const QString mac = item->data(Qt::UserRole).toString();
        bool ok = false; const QString name = QInputDialog::getText(this,"Rename GamePad","Name:",QLineEdit::Normal,item->data(Qt::UserRole + 1).toString(),&ok);
        if (!ok) return;
        m_client.RenameGamePad({mac.toStdString(), name.toStdString()});
        auto records = LoadSavedGamePadsCache(); records.insert(mac,name); SaveSavedGamePadsCache(records);
        ApplyGamePads({});
    });
    connect(m_removePair,&QPushButton::clicked,this,[this] {
        auto* item = m_savedGamePads->currentItem(); if (!item) return;
        const QString mac = item->data(Qt::UserRole).toString();
        if (QMessageBox::question(this,"Remove saved GamePad?",QString("Remove %1? It will need to be paired again.").arg(item->data(Qt::UserRole + 1).toString())) != QMessageBox::Yes) return;
        m_client.RemoveGamePad({mac.toStdString()});
        auto records = LoadSavedGamePadsCache(); records.remove(mac); SaveSavedGamePadsCache(records);
        ApplyGamePads({});
    });
    QTimer::singleShot(0,this,&Window::RefreshSavedGamePads);

    // ---- Settings: General, Session, Support, About ----
    auto* settingsPage = new QWidget;
    settingsPage->setObjectName("settingsPage");
    auto* settingsLayout = new QVBoxLayout(settingsPage);
    settingsLayout->setContentsMargins(0,14,0,16);
    settingsLayout->setSpacing(14);
    auto* adapterCard = Card(settingsPage);
    auto* adapterLayout = new QVBoxLayout(adapterCard);
    adapterLayout->setContentsMargins(18,16,18,18);
    adapterLayout->setSpacing(8);
    auto* adapterLabel = SectionLabel("GamePad Wi-Fi adapter",adapterCard);
    adapterLayout->addWidget(adapterLabel);
    m_interface = new QComboBox(adapterCard);
    m_interface->setObjectName("interfaceCombo");
    m_interface->setEditable(false);
    m_interface->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_interface->setMinimumContentsLength(12);
    m_interface->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    adapterLabel->setBuddy(m_interface);
    if (smokeTest) m_availableInterfaces = {"wlan0"};
    else m_availableInterfaces = DiscoverAdapterNames();
    for (const auto& interface : m_availableInterfaces)
        m_interface->addItem(AdapterLabel(interface),interface);
    if (!m_interface->count()) m_interface->addItem("No Wi-Fi adapters found");
    auto* adapterRow = new QHBoxLayout;
    adapterRow->setSpacing(8);
    adapterRow->addWidget(m_interface,1);
    m_refreshAdapters = new QPushButton(UiIcon(UiSymbol::Refresh,ink),QString(),adapterCard);
    m_refreshAdapters->setObjectName("refreshAdaptersButton");
    m_refreshAdapters->setProperty("iconOnly",true);
    m_refreshAdapters->setToolTip("Refresh the adapter list");
    m_refreshAdapters->setAccessibleName("Refresh adapters");
    adapterRow->addWidget(m_refreshAdapters);
    adapterLayout->addLayout(adapterRow);
#ifdef Q_OS_WIN
    auto* usbSharing = new QPushButton("USB sharing…", adapterCard);
    adapterLayout->addWidget(usbSharing);
    auto* shareProcess = new QProcess(this);
    connect(usbSharing, &QPushButton::clicked, this, [this, usbSharing, shareProcess] {
        const auto adapter = InterfaceName(m_interface);
        if (QUuid(adapter).isNull()) return;
        QMessageBox dialog(QMessageBox::Question, "USB sharing",
            QString("Share %1 with usbipd-win? Sharing persists until you unshare the adapter. "
                    "Other computers permitted by your usbipd-win firewall settings may access it while shared.").arg(AdapterLabel(adapter)),
            QMessageBox::Cancel, this);
        auto* share = dialog.addButton("Share adapter", QMessageBox::AcceptRole);
        auto* unshare = dialog.addButton("Unshare adapter", QMessageBox::ActionRole);
        dialog.exec();
        if (dialog.clickedButton() != share && dialog.clickedButton() != unshare) return;
        usbSharing->setEnabled(false);
        shareProcess->start(QCoreApplication::applicationDirPath() + "/barista-cli.exe",
            {dialog.clickedButton() == share ? "--share" : "--unshare", "--interface", adapter});
    });
    connect(shareProcess, &QProcess::errorOccurred, this, [this, usbSharing, shareProcess](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        usbSharing->setEnabled(true);
        QMessageBox::warning(this, "USB sharing", shareProcess->errorString());
    });
    connect(shareProcess, &QProcess::finished, this, [this, usbSharing, shareProcess](int code, QProcess::ExitStatus exit) {
        usbSharing->setEnabled(true);
        if (exit == QProcess::NormalExit && code == 0)
            QMessageBox::information(this, "USB sharing", QString::fromUtf8(shareProcess->readAllStandardOutput()).trimmed());
        else
            QMessageBox::warning(this, "USB sharing", QString::fromUtf8(shareProcess->readAllStandardError()).trimmed());
    });
#endif
    adapterLayout->addWidget(FormHint("Barista takes this adapter over while a session runs. Internet through it pauses until you disconnect.",adapterCard));
    connect(m_refreshAdapters,&QPushButton::clicked,this,&Window::RefreshAdapters);
    adapterLayout->addSpacing(6);
    auto* countryLabel = SectionLabel("Country",adapterCard);
    adapterLayout->addWidget(countryLabel);
    m_country = new QLineEdit(adapterCard);
    m_country->setObjectName("regulatoryCountry");
    m_country->setMaxLength(2);
    m_country->setFixedWidth(96);
    m_country->setValidator(new QRegularExpressionValidator(QRegularExpression("[A-Za-z]{0,2}"),m_country));
    m_country->setPlaceholderText("System");
    countryLabel->setBuddy(m_country);
    adapterLayout->addWidget(m_country);
    adapterLayout->addWidget(FormHint("Use your physical country's two-letter code. Temporary radio settings are restored when the session ends.",adapterCard));
    connect(m_country,&QLineEdit::textEdited,this,[this](const QString& value) {
        m_country->setText(value.toUpper());
        ApplyStatus(m_lastStatus);
    });
    settingsLayout->addWidget(adapterCard);
    if (!smokeTest) {
        QSettings settings;
        SelectInterface(m_interface,settings.value("interface",InterfaceName(m_interface)).toString());
        if (!m_availableInterfaces.contains(InterfaceName(m_interface)) &&
            ValidAdapterId(InterfaceName(m_interface)))
            m_interface->setItemText(m_interface->currentIndex(),InterfaceName(m_interface) + " (unavailable)");
        m_mode->setCurrentIndex(std::max(0,m_mode->findData(settings.value("mode","real"))));
        m_country->setText(settings.value("regulatoryCountry",SuggestedRegulatoryCountry()).toString().toUpper());
    }
    modeButtons->button(m_mode->currentIndex())->setChecked(true);
    auto* videoCard = Card(settingsPage);
    auto* videoLayout = new QVBoxLayout(videoCard);
    videoLayout->setContentsMargins(18,16,18,18);
    videoLayout->setSpacing(8);
    videoLayout->addWidget(SectionLabel("GamePad video",videoCard));
    auto* periodicKeyframes = new QCheckBox("Periodic keyframes",videoCard);
    periodicKeyframes->setObjectName("periodicKeyframesCheck");
    periodicKeyframes->setChecked(!smokeTest && QSettings().value("video/periodicKeyframes",false).toBool());
    videoLayout->addWidget(periodicKeyframes);
    auto* videoHint = FormHint("A full refresh about once a second can clear lingering image corruption "
        "but may make motion less smooth. Changes apply the next time you connect.",videoCard);
    periodicKeyframes->setAccessibleDescription(videoHint->text());
    videoLayout->addWidget(videoHint);
    connect(periodicKeyframes,&QCheckBox::toggled,this,[smokeTest](bool enabled) {
        if (!smokeTest) QSettings().setValue("video/periodicKeyframes",enabled);
    });
    settingsLayout->addWidget(videoCard);

    auto* windowCard = Card(settingsPage);
    auto* windowLayout = new QVBoxLayout(windowCard);
    windowLayout->setContentsMargins(18,16,18,18);
    windowLayout->setSpacing(8);
    windowLayout->addWidget(SectionLabel("Window",windowCard));
    m_background = new QCheckBox("Keep running when the window closes",windowCard);
    m_background->setObjectName("backgroundCheck");
    m_background->setChecked(smokeTest || QSettings().value("background",true).toBool());
    windowLayout->addWidget(m_background);
    windowLayout->addWidget(FormHint("Your session continues in the system tray.",windowCard));
    connect(m_background,&QCheckBox::toggled,this,[smokeTest](bool enabled) {
        if (!smokeTest) QSettings().setValue("background",enabled);
    });
    settingsLayout->addWidget(windowCard);
    settingsLayout->addStretch();

    auto* connectionPage = new QWidget;
    connectionPage->setObjectName("advancedPanel");
    auto* connectionLayout = new QVBoxLayout(connectionPage);
    connectionLayout->setContentsMargins(0,14,0,16);
    connectionLayout->setSpacing(14);
    auto* sessionDetails = new QGroupBox("Current session",connectionPage);
    auto* detailsForm = new QFormLayout(sessionDetails);
    ConfigureForm(detailsForm);
    m_gamepadState = new QLabel(sessionDetails);
    m_gamepadPhase = new QLabel(sessionDetails);
    m_gamepadMode = new QLabel(sessionDetails);
    m_gamepadIface = new QLabel(sessionDetails);
    for (auto* label : {m_gamepadState,m_gamepadPhase,m_gamepadMode,m_gamepadIface}) {
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    detailsForm->addRow("GamePad:",m_gamepadState);
    detailsForm->addRow("Session:",m_gamepadPhase);
    detailsForm->addRow("Mode:",m_gamepadMode);
    detailsForm->addRow("Wi-Fi adapter:",m_gamepadIface);
    connectionLayout->addWidget(sessionDetails);
    auto* sessionNote = FormHint("Connect and disconnect from Home.",connectionPage);
    sessionNote->setContentsMargins(4,0,4,0);
    connectionLayout->addWidget(sessionNote);

    auto* advanced = new QWidget;
    advanced->setObjectName("supportPanel");
    auto* advancedLayout = new QVBoxLayout(advanced);
    advancedLayout->setContentsMargins(0,14,0,16);
    advancedLayout->setSpacing(14);
    auto* healthBox = new QGroupBox("Health",advanced);
    auto* healthLayout = new QVBoxLayout(healthBox);
    auto* healthForm = new QFormLayout;
    ConfigureForm(healthForm);
    const QList<QPair<QString,QString>> checks{
        {"service","Barista service:"}, {"networkManagerRunning","NetworkManager:"},
        {"polkitRunning","Authorization service:"}, {"engineInstalled","Radio engine:"},
        {"hostapdInstalled","Wi-Fi helper:"}, {"controllerSupported","Virtual controller:"},
        {"tools","Required tools:"}
    };
    for (const auto& [key,label] : checks) {
        auto* value = new QLabel("Checking…",healthBox);
        value->setWordWrap(true);
        value->setMinimumWidth(100);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_health.insert(key,value);
        healthForm->addRow(label,value);
    }
    healthLayout->addLayout(healthForm);
    healthLayout->addSpacing(6);
    auto* serviceIntegration = FormHint("Configured service integration: " + barista::ServiceIntegrationName() +
        "\nService startup command: " + barista::ServiceRecoveryCommand(), healthBox);
    serviceIntegration->setObjectName("serviceIntegration");
    serviceIntegration->setTextInteractionFlags(Qt::TextSelectableByMouse);
    healthLayout->addWidget(serviceIntegration);
    auto* maintenance = new QHBoxLayout;
    maintenance->setSpacing(8);
    auto* refresh = new QPushButton(UiIcon(UiSymbol::Refresh,ink),"Check again",healthBox);
    refresh->setObjectName("refreshButton");
    m_prepare = new QPushButton("Prepare system…",healthBox);
    m_prepare->setObjectName("prepareButton");
    maintenance->addWidget(refresh,1);
    maintenance->addWidget(m_prepare,1);
    healthLayout->addLayout(maintenance);
    advancedLayout->addWidget(healthBox);
    connect(refresh,&QPushButton::clicked,this,[this] {
        m_operationError.clear(); HideMessage(); m_client.Retry(); RefreshDiagnostics();
    });
    connect(m_prepare,&QPushButton::clicked,this,[this] {
        if (QMessageBox::question(this,"Prepare system?",
            barista::SystemPreparationDescription() + " No packages will be installed and no GamePad session will start.",
            QMessageBox::Ok | QMessageBox::Cancel,QMessageBox::Cancel) != QMessageBox::Ok) return;
        HideMessage();
        m_client.Prepare();
    });
    auto* appBox = new QGroupBox("Connected application",advanced);
    auto* appBoxLayout = new QVBoxLayout(appBox);
    m_appLock = new QLabel(appBox);
    m_appIdleLogo = new QLabel(appBox);
    m_appLastSeen = new QLabel(appBox);
    m_appSocket = new QLabel(appBox);
    for (auto* label : {m_appLock,m_appIdleLogo,m_appLastSeen,m_appSocket}) {
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
    }
    auto* appForm = new QFormLayout;
    ConfigureForm(appForm);
    appForm->addRow("Access:",m_appLock);
    appForm->addRow("Idle logo:",m_appIdleLogo);
    appForm->addRow("Last activity:",m_appLastSeen);
    appForm->addRow("Media socket:",m_appSocket);
    appBoxLayout->addLayout(appForm);
    m_endpoint = new QLineEdit(appBox);
    m_endpoint->setReadOnly(true);
    m_endpoint->setObjectName("mediaEndpoint");
    m_endpoint->setPlaceholderText("Available while Screen + controller is running");
    m_endpoint->setAccessibleName("App socket");
    appBoxLayout->addWidget(m_endpoint);
    m_copy = new QPushButton(UiIcon(UiSymbol::Copy,ink),"Copy Barista launch prefix",appBox);
    appBoxLayout->addWidget(m_copy);
    advancedLayout->addWidget(appBox);

    auto* support = new QGroupBox("Support logs",advanced);
    auto* supportLayout = new QVBoxLayout(support);
    supportLayout->setSpacing(8);
    supportLayout->addWidget(FormHint(
        "These logs contain coded session events and system details that are safe to share. Network addresses, pairing codes, credentials and raw Wi-Fi-helper output are excluded.", support));
    m_supportId = new QLabel("Support ID: not available",support);
    m_supportId->setObjectName("supportId");
    m_supportId->setTextInteractionFlags(Qt::TextSelectableByMouse);
    supportLayout->addWidget(m_supportId);
    m_logFiles = new QComboBox(support);
    m_logFiles->setObjectName("supportLogFiles");
    m_logFiles->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_logFiles->setMinimumContentsLength(16);
    supportLayout->addWidget(m_logFiles);
    m_includeLog = new QCheckBox("Include the selected session log",support);
    m_includeLog->setObjectName("includeSessionLog");
    m_includeLog->setChecked(true);
    m_includeLog->setEnabled(false);
    supportLayout->addWidget(m_includeLog);
    auto* supportButtons = new QGridLayout;
    supportButtons->setSpacing(8);
    m_copyDiagnostics = new QPushButton(UiIcon(UiSymbol::Copy,ink),"Copy report",support);
    m_copyDiagnostics->setObjectName("copyDiagnosticsButton");
    m_saveDiagnostics = new QPushButton("Save report…",support);
    m_saveDiagnostics->setObjectName("saveDiagnosticsButton");
    m_viewLog = new QPushButton("View log",support);
    m_viewLog->setObjectName("viewLogButton");
    m_openLogs = new QPushButton("Open log folder",support);
    m_openLogs->setObjectName("openLogsButton");
    auto* refreshLogs = new QPushButton(UiIcon(UiSymbol::Refresh,ink),"Refresh",support);
    refreshLogs->setObjectName("refreshLogsButton");
    supportButtons->addWidget(m_copyDiagnostics,0,0);
    supportButtons->addWidget(m_saveDiagnostics,0,1);
    supportButtons->addWidget(m_viewLog,1,0);
    supportButtons->addWidget(m_openLogs,1,1);
    supportButtons->addWidget(refreshLogs,2,0);
    supportLayout->addLayout(supportButtons);
#ifdef Q_OS_WIN
    auto* windowsBox = new QGroupBox("Windows backend",advanced);
    auto* windowsLayout = new QVBoxLayout(windowsBox);
    windowsLayout->setSpacing(8);
    auto* checkGuest = new QPushButton("Check Linux backend", windowsBox);
    auto* prepareGuest = new QPushButton("Set up Windows hypervisor…", windowsBox);
    auto* usbSetup = new QPushButton("Set up USB support…", windowsBox);
    for (auto* button : {checkGuest, prepareGuest, usbSetup}) windowsLayout->addWidget(button);
    const QString usbScript = QCoreApplication::applicationDirPath() + "/../runtime/usb/setup-usb.ps1";
    usbSetup->setVisible(QFileInfo::exists(usbScript));
    auto* guestResult = new QLabel(windowsBox);
    guestResult->setWordWrap(true);
    windowsLayout->addWidget(guestResult);
    auto* probe = new QProcess(this);
    auto setActionsEnabled = [checkGuest, prepareGuest, usbSetup](bool enabled) {
        checkGuest->setEnabled(enabled);
        prepareGuest->setEnabled(enabled);
        usbSetup->setEnabled(enabled);
    };
    auto runGuestAction = [setActionsEnabled, guestResult, probe](const QString& action, const QString& text) {
        setActionsEnabled(false);
        guestResult->setText(text);
        probe->start(QCoreApplication::applicationDirPath() + "/barista-cli.exe", {action});
    };
    connect(usbSetup, &QPushButton::clicked, this, [this, setActionsEnabled, usbScript, probe, guestResult] {
        if (QMessageBox::question(this, "Set up USB support",
            "Install usbipd-win for USB Wi-Fi adapters? Windows may request administrator access.") != QMessageBox::Yes)
            return;
        setActionsEnabled(false);
        guestResult->setText("Checking USB support…");
        probe->start(qEnvironmentVariable("SystemRoot") + "/System32/WindowsPowerShell/v1.0/powershell.exe",
            {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", usbScript});
    });
    connect(checkGuest, &QPushButton::clicked, this, [runGuestAction] {
        runGuestAction("--check-guest", "Starting the Linux backend for an offline status check…");
    });
    connect(prepareGuest, &QPushButton::clicked, this, [this, runGuestAction] {
        if (QMessageBox::question(this, "Set up Windows hypervisor",
            "Enable Windows Hypervisor Platform if needed? Windows may request administrator access. "
            "You can restart later if setup requires it.") == QMessageBox::Yes)
            runGuestAction("--prepare", "Checking Windows Hypervisor Platform…");
    });
    connect(probe, &QProcess::errorOccurred, this, [setActionsEnabled, guestResult, probe](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            setActionsEnabled(true);
            guestResult->setText(probe->errorString());
        }
    });
    connect(probe, &QProcess::finished, this, [setActionsEnabled, guestResult, probe](int code, QProcess::ExitStatus exit) {
        setActionsEnabled(true);
        const auto output = probe->readAllStandardOutput().trimmed();
        const auto status = QJsonDocument::fromJson(output).object();
        QString errors = QString::fromUtf8(probe->readAllStandardError()).trimmed();
        if (exit == QProcess::NormalExit &&
            ((code == 0 && probe->arguments().contains("--prepare")) ||
             ((code == 0 || code == 3010) && probe->arguments().contains("-File"))))
            guestResult->setText(QString::fromUtf8(output));
        else if (exit == QProcess::NormalExit && code == 0 && status.contains("phase"))
            guestResult->setText(QString("Linux service %1 · %2 during the check. The test guest has shut down.").arg(
                status.value("serviceVersion").toString(), status.value("phase").toString()));
        else guestResult->setText(errors.isEmpty() ? QStringLiteral("Guest status check failed.") : errors);
    });
#endif
    advancedLayout->addWidget(support);
#ifdef Q_OS_WIN
    advancedLayout->addWidget(windowsBox);
#endif
    m_viewLog->setEnabled(false);
    m_openLogs->setEnabled(false);
    m_copyDiagnostics->setEnabled(false);
    m_saveDiagnostics->setEnabled(false);
    connect(m_viewLog,&QPushButton::clicked,this,&Window::ViewSelectedLog);
    connect(m_openLogs,&QPushButton::clicked,this,[this] {
        if (!m_logDirectory.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(m_logDirectory));
    });
    connect(m_copyDiagnostics,&QPushButton::clicked,this,[this] {
        QString error;
        const QString report = SupportExport(error);
        if (!error.isEmpty()) { ShowMessage(error); return; }
        QApplication::clipboard()->setText(report);
        ShowMessage("Support report copied. You can paste it into a bug report.");
    });
    connect(m_saveDiagnostics,&QPushButton::clicked,this,[this] {
        QString error;
        const QString report = SupportExport(error);
        if (!error.isEmpty()) { ShowMessage(error); return; }
        const QString suggested = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
            "/barista-support-" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss") + ".txt";
        const QString path = QFileDialog::getSaveFileName(this,"Save Barista support report",suggested,"Text files (*.txt)");
        if (path.isEmpty()) return;
        QSaveFile output(path);
        const QByteArray contents = report.toUtf8();
        if (!output.open(QIODevice::WriteOnly | QIODevice::Text) ||
            output.write(contents) != contents.size() || !output.commit()) {
            QMessageBox::warning(this,"Could not save report",output.errorString());
            return;
        }
        ShowMessage("Support report saved to " + path);
    });
    connect(refreshLogs,&QPushButton::clicked,this,&Window::RefreshDiagnostics);
    m_details = new QLabel(advanced);
    m_details->setObjectName("supportDetails");
    m_details->setWordWrap(true);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setProperty("hint",true);
    m_details->setContentsMargins(4,0,4,0);
    advancedLayout->addWidget(m_details);
    advancedLayout->addStretch();
    connectionLayout->addStretch();

    m_settingsTabs = new QTabWidget(m_tabs);
    m_settingsTabs->setObjectName("settingsTabs");
    m_settingsTabs->setDocumentMode(true);
    m_settingsTabs->tabBar()->setExpanding(true);
    m_settingsTabs->tabBar()->setDrawBase(false);
    auto* settingsWrap = new QWidget(m_tabs);
    settingsWrap->setObjectName("settingsWrap");
    settingsWrap->setProperty("page",true);
    auto* settingsWrapLayout = new QVBoxLayout(settingsWrap);
    settingsWrapLayout->setContentsMargins(20,2,20,0);
    settingsWrapLayout->addWidget(m_settingsTabs);
    m_settingsTabs->addTab(scrollPage(m_settingsTabs,settingsPage),"General");
    m_settingsTabs->addTab(scrollPage(m_settingsTabs,connectionPage),"Session");
    m_settingsTabs->addTab(scrollPage(m_settingsTabs,advanced),"Support");
    m_tabs->addTab(settingsWrap,"Settings");

    auto* about = new QWidget;
    about->setObjectName("aboutPage");
    auto* aboutLayout = new QVBoxLayout(about);
    aboutLayout->setContentsMargins(0,14,0,16);
    aboutLayout->setSpacing(14);
    auto* aboutCard = Card(about);
    auto* aboutCardLayout = new QVBoxLayout(aboutCard);
    aboutCardLayout->setContentsMargins(22,22,22,22);
    aboutCardLayout->setSpacing(8);
    auto* aboutHeader = new QHBoxLayout;
    aboutHeader->setSpacing(14);
    auto* aboutLogo = new QLabel(aboutCard);
    aboutLogo->setPixmap(QPixmap(":/barista/barista-logo.png").scaled(112,112,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    aboutLogo->setScaledContents(true);
    aboutLogo->setFixedSize(56,56);
    aboutHeader->addWidget(aboutLogo);
    auto* aboutText = new QVBoxLayout;
    aboutText->setSpacing(2);
    auto* aboutTitle = new QLabel("Barista",aboutCard);
    aboutTitle->setProperty("heading",true);
    aboutText->addWidget(aboutTitle);
    auto* aboutVersion = FormHint("Version " + qApp->applicationVersion(),aboutCard);
    if (qApp->applicationVersion().endsWith(".0"))
        aboutVersion->setText(aboutVersion->text() + " · Local development build");
    aboutText->addWidget(aboutVersion);
    aboutHeader->addLayout(aboutText,1);
    aboutCardLayout->addLayout(aboutHeader);
    auto* aboutCopy = new QLabel("Your Wii U GamePad as a wireless screen, controller and speaker for your PC. "
        "Barista handles pairing and the GamePad Wi-Fi connection.\n\nNot affiliated with Nintendo.",aboutCard);
    aboutCopy->setWordWrap(true);
    aboutCopy->setStyleSheet("color: #3d4842;");
    aboutCardLayout->addSpacing(6);
    aboutCardLayout->addWidget(aboutCopy);
    aboutLayout->addWidget(aboutCard);
    auto* updatesCard = Card(about);
    auto* updatesLayout = new QVBoxLayout(updatesCard);
    updatesLayout->setContentsMargins(18,16,18,18);
    updatesLayout->setSpacing(8);
    updatesLayout->addWidget(SectionLabel("Updates",updatesCard));
    auto* updates = new UpdateChecker(this);
#ifdef Q_OS_WIN
    m_windowsUpdates = new WindowsUpdatePanel(updates, smokeTest, updatesCard);
    m_updateStatus = m_windowsUpdates->Status();
    updatesLayout->addWidget(m_windowsUpdates);
    if (!smokeTest)
        connect(m_windowsUpdates, &WindowsUpdatePanel::CheckServiceIdle, &m_client, &ControlClient::CheckUpdateIdle);
    connect(&m_client, &ControlClient::UpdateIdleChecked, m_windowsUpdates, &WindowsUpdatePanel::ServiceIdleChecked);
    connect(m_windowsUpdates, &WindowsUpdatePanel::InstallerLaunched, this, [this] {
        m_quitting = true;
        QApplication::quit();
    });
#else
    const QString channel = UpdateChecker::Channel();
    m_updateStatus = FormHint(channel.isEmpty() ? "Updates: repository setup required" : "Updates: " + channel,updatesCard);
    m_updateStatus->setObjectName("updateStatus");
    updatesLayout->addWidget(m_updateStatus);
    if (UpdateChecker::IsAppImage())
        updatesLayout->addWidget(FormHint("Keep the service and AppImage on the same version. Download new AppImages from GitHub Releases.",updatesCard));
    auto* automaticUpdates = new QCheckBox("Check for updates daily",updatesCard);
    automaticUpdates->setObjectName("automaticUpdates");
    automaticUpdates->setChecked(smokeTest || QSettings().value("updates/enabled",true).toBool());
    updatesLayout->addWidget(automaticUpdates);
    auto* updateButtons = new QHBoxLayout;
    updateButtons->setSpacing(8);
    auto* checkUpdates = new QPushButton("Check now",updatesCard);
    checkUpdates->setObjectName("checkUpdates");
    auto* updateHelp = new QPushButton(UpdateChecker::IsAppImage() ? "AppImage guide" : "Update setup",updatesCard);
    updateHelp->setObjectName("updateHelp");
    updateHelp->setToolTip("Open the update setup and instructions");
    updateButtons->addWidget(checkUpdates,1);
    updateButtons->addWidget(updateHelp,1);
    updatesLayout->addLayout(updateButtons);
    connect(automaticUpdates,&QCheckBox::toggled,this,[smokeTest](bool enabled) {
        if (!smokeTest) QSettings().setValue("updates/enabled",enabled);
    });
    connect(checkUpdates,&QPushButton::clicked,this,[updates,smokeTest] { if (!smokeTest) updates->Check(true); });
    connect(updateHelp,&QPushButton::clicked,this,[] {
        if (UpdateChecker::IsAppImage()) OpenAppImageGuide();
        else QDesktopServices::openUrl(QUrl("https://github.com/ProjectBarista/Barista/blob/main/docs/updates.md"));
    });
#endif
    aboutLayout->addWidget(updatesCard);
    aboutLayout->addStretch();
    m_settingsTabs->addTab(scrollPage(m_settingsTabs,about),"About");
    connect(updates,&UpdateChecker::Status,this,[this](const QString& text) {
        if (!m_restartRequired) m_updateStatus->setText(text);
    });
    auto* updateNotice = new QFrame(homeContent);
    updateNotice->setObjectName("updateNotice");
    updateNotice->setProperty("notice","info");
    auto* noticeRow = new QVBoxLayout(updateNotice);
    noticeRow->setContentsMargins(14,12,14,12);
    noticeRow->setSpacing(8);
    auto* noticeTextLabel = new QLabel(updateNotice);
    noticeTextLabel->setWordWrap(true);
    noticeRow->addWidget(noticeTextLabel);
    auto* noticeButtons = new QHBoxLayout;
    noticeButtons->setSpacing(8);
#ifdef Q_OS_WIN
    auto* notesButton = new QPushButton("View update",updateNotice);
    notesButton->setObjectName("viewUpdate");
    connect(notesButton,&QPushButton::clicked,this,[this,about] {
        m_tabs->setCurrentIndex(2);
        for (int i = 0; i < m_settingsTabs->count(); ++i)
            if (auto* scroll = qobject_cast<QScrollArea*>(m_settingsTabs->widget(i)); scroll && scroll->widget() == about)
                m_settingsTabs->setCurrentIndex(i);
    });
    connect(updates,&UpdateChecker::AvailabilityCleared,updateNotice,&QWidget::hide);
#else
    auto* notesButton = new QPushButton("View changes",updateNotice);
    connect(notesButton,&QPushButton::clicked,this,[notesButton] {
        const auto url = UpdateChecker::ReleaseNotes(UpdateChecker::Channel(), notesButton->property("version").toString());
        if (!url.isEmpty()) QDesktopServices::openUrl(url);
    });
#endif
    auto* dismissButton = new QPushButton("Dismiss",updateNotice);
    noticeButtons->addWidget(notesButton);
    noticeButtons->addWidget(dismissButton);
    noticeButtons->addStretch();
    noticeRow->addLayout(noticeButtons);
    content->insertWidget(0,updateNotice);
    updateNotice->hide();
    connect(updates,&UpdateChecker::UpdateAvailable,this,[noticeTextLabel,updateNotice,notesButton,dismissButton](const QString& version) {
        if (QSettings().value("updates/dismissed").toString() == version) return;
#ifdef Q_OS_WIN
        noticeTextLabel->setText("Barista " + version + " is available.");
#else
        noticeTextLabel->setText("Barista " + version + (UpdateChecker::IsAppImage()
            ? " is available. Update the service and download the matching AppImage."
            : " is available. Use your system updater to install it."));
#endif
        notesButton->setProperty("version",version);
        dismissButton->setProperty("version",version);
        updateNotice->show();
    });
    connect(dismissButton,&QPushButton::clicked,this,[dismissButton,updateNotice] {
        QSettings().setValue("updates/dismissed",dismissButton->property("version"));
        updateNotice->hide();
    });
    if (!smokeTest) {
        auto* adapterTimer = new QTimer(this);
        connect(adapterTimer,&QTimer::timeout,this,&Window::RefreshAdapters);
        adapterTimer->start(3000);
        QTimer::singleShot(0,updates,[updates] { updates->Check(); });
        auto* updateTimer = new QTimer(this);
        connect(updateTimer,&QTimer::timeout,this,[this,updates] {
            CheckInstalledVersion();
            updates->Check();
        });
        updateTimer->start(60000);
    }
    rootLayout->addWidget(navigation);
    setCentralWidget(root);

    auto describe = [this] {
        m_description->setText(Mode() == barista::api::SessionMode::Real
            ? "Use the GamePad with apps that support Barista, including compatible builds of Cemu and Azahar."
            : Mode() == barista::api::SessionMode::Desktop
                ? "Mirror a monitor or application and navigate your desktop with the GamePad."
                : Mode() == barista::api::SessionMode::GameMirroring
                    ? "Mirror a Steam game or other PC game and use the GamePad as a standard controller. No game integration needed."
                : "Use the GamePad as a standard PC controller without streaming video.");
        m_desktopPanel->setVisible(barista::api::IsMirroringMode(Mode()));
        m_desktopControlsHint->setVisible(Mode() == barista::api::SessionMode::Desktop);
        m_desktopKeyboard->setVisible(Mode() == barista::api::SessionMode::Desktop);
        m_touchMouse->setEnabled(Mode() == barista::api::SessionMode::Desktop);
    };
    connect(m_mode,qOverload<int>(&QComboBox::currentIndexChanged),this,[describe](int) { describe(); });
    connect(m_interface,&QComboBox::currentTextChanged,this,[this] {
        RebuildAdapterChoices();
        ApplyStatus(m_lastStatus);
    });
    describe();

    const auto sessionRequest = [this,periodicKeyframes](const QString& interface, const QString& country) {
        return barista::api::StartSessionRequest{interface.toStdString(), Mode(), country.toStdString(),
            periodicKeyframes->isChecked()};
    };
    connect(m_start,&QPushButton::clicked,this,[this,sessionRequest] {
        CheckInstalledVersion();
        if (m_restartRequired) return;
#ifdef Q_OS_WIN
        if (NeedsInitialPairing()) { OpenPairing(); return; }
#endif
        ShowWindow();
        const QString interface = InterfaceName(m_interface);
        if (!ConfirmWifi(false,interface)) return;
        QSettings settings;
        settings.setValue("interface",interface);
        settings.setValue("pairInterface",interface);
        settings.setValue("mode",QString::fromLatin1(barista::api::SessionModeName(Mode())));
        const QString country = m_country->text().trimmed().toUpper();
        settings.setValue("regulatoryCountry",country);
        HideMessage();
        ShowConnectionProgress();
        m_client.Start(sessionRequest(interface,country));
    });
    connect(m_stop,&QPushButton::clicked,&m_client,&ControlClient::Stop);
    connect(m_pair,&QPushButton::clicked,this,[this,sessionRequest] {
        CheckInstalledVersion();
        if (m_restartRequired) return;
        const QString interface = InterfaceName(m_interface);
        if (!ConfirmWifi(true,interface)) return;
        QSettings settings;
        settings.setValue("interface",interface);
        settings.setValue("pairInterface",interface);
        const QString country = m_country->text().trimmed().toUpper();
        settings.setValue("regulatoryCountry",country);
        HideMessage();
        const auto code = barista::api::ParsePairCode(m_code->text().toStdString());
        if (!code) return;
        m_pairingRequested = true;
        m_client.Pair({sessionRequest(interface,country), *code});
        ApplyStatus(m_lastStatus);
    });
    auto copyPrefix = [this] {
        QApplication::clipboard()->setText("env BARISTA_MUG_SOCKET=" + m_endpoint->text() + " ");
        ShowMessage("Copied the Barista launch prefix. Run the app as your normal user.");
    };
    connect(m_copy,&QPushButton::clicked,this,copyPrefix);
    connect(m_homeCopy,&QPushButton::clicked,this,copyPrefix);

    m_tray = new QSystemTrayIcon(QIcon(":/barista/barista-logo.png"),this);
    auto* trayMenu = new QMenu(this);
    trayMenu->addAction("Open Barista",this,&Window::ShowWindow);
    trayMenu->addSeparator();
    m_trayStart = trayMenu->addAction("Connect GamePad",m_start,&QPushButton::click);
    m_trayStop = trayMenu->addAction("Disconnect GamePad",m_stop,&QPushButton::click);
    trayMenu->addSeparator();
    trayMenu->addAction("Quit Barista",this,&Window::Quit);
    m_tray->setContextMenu(trayMenu);
    m_tray->setToolTip("Barista");
    connect(m_tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) ShowWindow();
    });
    if (!smokeTest) m_tray->show();

    connect(&m_client,&ControlClient::Status,this,&Window::ApplyStatus);
    connect(&m_client,&ControlClient::GamePads,this,[this](const auto& pads) {
#ifdef Q_OS_WIN
        m_confirmedEmptyPads = pads.empty();
#endif
        ApplyGamePads(pads);
        ApplyStatus(m_lastStatus);
    });
    connect(&m_client,&ControlClient::Diagnostics,this,
        [this](const QString& report,const QString& directory,const QStringList& files,const QString& sessionId) {
            const QString selected = m_logFiles->currentText();
            m_supportReport = report; m_logDirectory = directory;
            m_logFiles->clear(); m_logFiles->addItems(files);
            const int previous = m_logFiles->findText(selected);
            if (previous >= 0) m_logFiles->setCurrentIndex(previous);
            else {
                const auto match = QRegularExpression("(?:^|\\n)run_log=([^\\n]+)").match(report);
                const int currentRun = m_logFiles->findText(match.captured(1));
                if (currentRun >= 0) m_logFiles->setCurrentIndex(currentRun);
            }
            m_includeLog->setEnabled(!files.isEmpty());
            m_viewLog->setEnabled(!files.isEmpty());
            m_openLogs->setEnabled(!directory.isEmpty());
            m_copyDiagnostics->setEnabled(!report.isEmpty());
            m_saveDiagnostics->setEnabled(!report.isEmpty());
            m_supportId->setText(sessionId.isEmpty() ? "Support ID: not available" : "Support ID: " + sessionId.left(8));
        });
    connect(&m_client,&ControlClient::Error,this,[this](const QString& error) {
        m_pairingRequested = false;
        m_connectionRequested = false;
        if (!isVisible()) ShowWindow();
#ifdef Q_OS_WIN
        m_operationError = error;
#else
        const QString code = QString::fromLatin1(barista::api::ClassifyDiagnosticMessage(error.toStdString()));
        const auto advice = barista::api::AdviceForDiagnostic(code.toStdString());
        m_operationError = error + "\n\nCode: " + code + "\nTry this: " +
            QString::fromUtf8(advice.action.data(),static_cast<qsizetype>(advice.action.size()));
#endif
        // The failure is shown on the connection step it belongs to.
        RefreshDiagnostics();
        ApplyStatus(m_lastStatus);
    });
#ifdef Q_OS_WIN
    connect(&m_client, &ControlClient::RadioSetupProgress, this, [this](const QString& stage) {
        m_radioSetupProgress = stage;
        ApplyStatus(m_lastStatus);
    });
#endif
    connect(&m_client,&ControlClient::Pending,this,[this](bool pending) {
        m_pending = pending;
#ifdef Q_OS_WIN
        m_radioSetupProgress.clear();
#endif
        if (pending) m_operationError.clear();
        ApplyStatus(m_lastStatus);
    });
    connect(&m_client,&ControlClient::Stopped,this,[this](bool) {
        m_connectionRequested = false;
        ApplyStatus(m_lastStatus);
        if (m_quitting) QApplication::quit();
    });
    connect(m_mode,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int) { ApplyStatus(m_lastStatus); });
    connect(m_tabs,&QTabWidget::currentChanged,this,[this](int index) {
        if (!m_smokeTest && index == 2 && m_settingsTabs->currentIndex() == 2) RefreshDiagnostics();
    });
    connect(m_settingsTabs,&QTabWidget::currentChanged,this,[this](int index) {
        if (!m_smokeTest && index == 2) RefreshDiagnostics();
    });
    RebuildAdapterChoices();
    m_tabs->setFocus();
    barista::api::SessionStatus initialStatus;
    initialStatus.activating = !smokeTest;
    ApplyStatus(initialStatus);
    if (!smokeTest) {
        auto* timer = new QTimer(this);
        connect(timer,&QTimer::timeout,this,[this] {
            m_client.Refresh();
            if (!isVisible() && !QSystemTrayIcon::isSystemTrayAvailable()) showMinimized();
        });
        timer->start(1000);
        m_client.Refresh();
    }
}

void Window::ShowMessage(const QString& text)
{
    m_message->setText(text);
    m_messageFrame->show();
}

void Window::HideMessage()
{
    m_messageFrame->hide();
}

void Window::SetNode(int index, NodeState state, const QString& title, const QString& detail)
{
    auto& node = m_nodes[static_cast<size_t>(index)];
    if (!title.isNull()) node.title->setText(title);
    if (!detail.isNull()) node.detail->setText(detail);
    const char* name = state == NodeState::Lit ? "lit" : state == NodeState::Active ? "active" :
        state == NodeState::Error ? "error" : "idle";
    const auto symbol = static_cast<UiSymbol>(node.dot->property("symbol").toInt());
    const QColor iconColor = state == NodeState::Lit ? QColor("#ffffff") : state == NodeState::Active ? QColor("#0a6fb3") :
        state == NodeState::Error ? QColor("#8a5300") : QColor("#7b867f");
    if (node.dot->property("state").toString() != name) {
        node.dot->setProperty("state",name);
        node.dot->setPixmap(UiPixmap(state == NodeState::Error ? UiSymbol::Alert : symbol,iconColor,18,2.0));
        Repolish(node.dot);
    }
    const bool active = state == NodeState::Active;
    if (node.detail->property("active").toBool() != active) {
        node.detail->setProperty("active",active);
        Repolish(node.detail);
    }
    static_cast<PairingProgressLabel*>(node.detail)->SetBreathing(active);
}

void Window::PlaceNotice(int index)
{
    auto* column = m_nodes[static_cast<size_t>(index)].column;
    if (column->indexOf(m_notice) >= 0) return;
    for (auto& node : m_nodes) node.column->removeWidget(m_notice);
    column->addWidget(m_notice);
}

void Window::RebuildAdapterChoices()
{
    while (auto* item = m_adapterChoicesLayout->takeAt(0)) {
        if (auto* widget = item->widget()) { widget->hide(); widget->deleteLater(); }
        delete item;
    }
    const QString selected = InterfaceName(m_interface);
    if (m_availableInterfaces.isEmpty()) {
        m_adapterChoicesLayout->addWidget(FormHint("No Wi-Fi adapters found. Plug one in, then refresh.",m_adapterChoices));
        auto* refresh = new QPushButton(UiIcon(UiSymbol::Refresh,QColor("#17212b")),"Refresh",m_adapterChoices);
        connect(refresh,&QPushButton::clicked,this,&Window::RefreshAdapters);
        m_adapterChoicesLayout->addWidget(refresh);
        return;
    }
    for (const auto& name : m_availableInterfaces) {
        auto* choice = new QPushButton(AdapterLabel(name),m_adapterChoices);
        choice->setProperty("choice",true);
        choice->setCheckable(true);
        choice->setChecked(name == selected);
        connect(choice,&QPushButton::clicked,this,[this,name] {
            m_adapterPickerOpen = false;
            const int index = m_interface->findData(name);
            if (index >= 0) m_interface->setCurrentIndex(index);
            RebuildAdapterChoices();
            ApplyStatus(m_lastStatus);
        });
        m_adapterChoicesLayout->addWidget(choice);
    }
    auto* settings = new QPushButton("Adapter settings",m_adapterChoices);
    settings->setProperty("link",true);
    connect(settings,&QPushButton::clicked,this,[this] { m_tabs->setCurrentIndex(2); m_settingsTabs->setCurrentIndex(0); });
    m_adapterChoicesLayout->addWidget(settings,0,Qt::AlignLeft);
}


void Window::ShowWindow() { showNormal(); raise(); activateWindow(); }
void Window::OpenSupportSettings()
{
    m_tabs->setCurrentIndex(2);
    m_settingsTabs->setCurrentIndex(2);
}
void Window::CheckInstalledVersion()
{
    QFile info(QStringLiteral(BARISTA_BUILD_INFO_PATH));
    if (!m_smokeTest && info.open(QIODevice::ReadOnly)) {
        const auto lines = info.read(4096).split('\n');
        for (const auto& line : lines) {
            if (line.startsWith("version=") && QString::fromUtf8(line.mid(8)) != qApp->applicationVersion())
                m_restartRequired = true;
        }
    }
#ifndef Q_OS_WIN
    if (!m_lastStatus.serviceVersion.empty() &&
        QString::fromStdString(m_lastStatus.serviceVersion) != qApp->applicationVersion())
        m_restartRequired = true;
#else
    if (m_lastStatus.available && m_lastStatus.apiVersion != barista::api::ApiVersion)
        m_restartRequired = true;
#endif
    if (m_restartRequired) {
        const QString message = UpdateChecker::IsAppImage()
            ? "Install the same version of the AppImage and Barista service, then restart Barista."
            : "Restart Barista to finish updating. New sessions are paused until you restart.";
        m_updateStatus->setText(message);
        ShowMessage(message);
        m_start->setEnabled(false);
        m_pair->setEnabled(false);
        m_trayStart->setEnabled(false);
    }
}
void Window::OpenPairing()
{
    CheckInstalledVersion();
    if (m_restartRequired) return;
    ShowWindow();
    m_tabs->setCurrentIndex(1);
    m_pair->setFocus();
}

void Window::CancelPairing()
{
    const auto phase = m_lastStatus.phase;
    const bool ownedPairing = m_lastStatus.ownedByCaller &&
        (phase == barista::api::SessionPhase::Pairing ||
         ((phase == barista::api::SessionPhase::Starting || phase == barista::api::SessionPhase::Preparing) &&
          m_lastStatus.pairingStep != barista::api::PairingStep::None));
    const bool shouldStop = m_pairingRequested || ownedPairing;
    m_pairingRequested = false;
    if (shouldStop && phase != barista::api::SessionPhase::Stopping)
    {
        // Stop queues behind an outstanding Pair/authorization request, so
        // cancelling early cannot leave a session starting in the background.
        emit PairingStopRequested();
    }
}

void Window::InitializePairingPattern()
{
    const auto pattern = NewPairingPattern(*QRandomGenerator::global());
    const QStringList names{"Spade","Heart","Diamond","Club"};
    QString code;
    for (size_t i = 0; i < pattern.size(); ++i) {
        m_pairSymbolLabels[i]->setPixmap(PairSymbolPixmap(pattern[i],QColor("#ffffff"),40,2.0));
        m_pairSymbolLabels[i]->setProperty("symbol",names[pattern[i]]);
        m_pairSymbolLabels[i]->setAccessibleName(QString("Pairing symbol %1: %2").arg(i + 1).arg(names[pattern[i]]));
        code += QString::number(pattern[i]);
    }
    m_code->setText(code);
}
void Window::closeEvent(QCloseEvent* event)
{
    if (m_quitting) { event->accept(); return; }
    event->ignore();
    if (!m_background->isChecked()) { Quit(); return; }
    RunInBackground();
}
void Window::RunInBackground()
{
    if (!m_smokeTest && QSystemTrayIcon::isSystemTrayAvailable()) {
        hide();
        if (!m_backgroundNotice) {
            m_tray->showMessage("Barista is still running","Your session continues. Open Barista from the tray or app launcher; choose Quit to stop it.");
            m_backgroundNotice = true;
        }
    } else {
        showMinimized();
        ShowMessage("Barista is running in the background. Use the power button or the tray menu to quit.");
    }
}
void Window::Quit()
{
    if ((m_lastStatus.running && m_lastStatus.ownedByCaller) || m_pending) {
        ShowWindow();
        if (QMessageBox::question(this,"Quit Barista?","Quit and stop your GamePad session? The Wi-Fi adapter will be released.",
            QMessageBox::Yes | QMessageBox::Cancel,QMessageBox::Cancel) != QMessageBox::Yes) return;
    }
    m_quitting = true;
    if (m_lastStatus.running || m_pending) {
        m_client.Stop();
        return;
    }
    QApplication::quit();
}
bool Window::ConfirmWifi(bool pairing, const QString& interface)
{
    RefreshAdapters();
    if (!ValidAdapterId(interface) || !m_availableInterfaces.contains(interface)) {
        ShowMessage("Choose an available Wi-Fi adapter on Home or in Settings → General first."); return false;
    }
#ifdef Q_OS_WIN
    QMessageBox warning(QMessageBox::Question, pairing ? "Pair your GamePad?" : "Start Barista?",
        QString("Use %1 for this GamePad session?").arg(AdapterLabel(interface)), QMessageBox::NoButton, this);
    QString information = "Barista temporarily shares the selected disconnected USB Wi-Fi adapter through usbipd-win. "
        "The session releases its temporary share when it ends. Other computers permitted by your usbipd-win firewall settings may access the adapter while shared.";
    if (pairing) information += " Pairing can replace the GamePad’s saved Wii U connection.";
#else
    QMessageBox warning(QMessageBox::Warning, pairing ? "Pair your GamePad?" : "Start Barista?",
        QString("Barista will take over Wi-Fi adapter %1 for your GamePad. Internet access through this adapter will be interrupted. Use Ethernet or another Wi-Fi adapter to stay online.")
            .arg(interface), QMessageBox::NoButton, this);
    QString information = pairing
        ? "This can replace your saved pairing and disconnect the GamePad from its Wii U. Stop releases the adapter; you may need to reconnect to your Wi-Fi network."
        : (barista::ServiceIntegrationName() == "systemd"
            ? "Stop releases the adapter; you may need to reconnect to your Wi-Fi network. Barista starts NetworkManager and loads controller support if needed. Your desktop may ask for permission."
            : "Stop releases the adapter; you may need to reconnect to your Wi-Fi network. NetworkManager must already be enabled. Barista loads controller support if needed. Your desktop may ask for permission.");
#endif
    const QString country = m_country->text().trimmed().toUpper();
    if (!country.isEmpty())
        information += QString(" If the system is using the world regulatory domain, Barista will temporarily apply %1 system-wide and restore the prior setting when this session stops. Confirm %1 matches your physical location.").arg(country);
#ifdef BARISTA_LINUX_CONTROL
    const QString subnetWarning = barista::GamePadSubnetWarning(interface.toStdString());
    if (!subnetWarning.isEmpty()) information += "\n\n" + subnetWarning;
#endif
    warning.setInformativeText(information);
    auto* proceed = warning.addButton(pairing ? "Pair GamePad" : "Start",QMessageBox::AcceptRole);
    auto* cancel = warning.addButton(QMessageBox::Cancel);
    warning.setDefaultButton(cancel);
    warning.setEscapeButton(cancel);
    warning.exec();
    return warning.clickedButton() == proceed;
}
barista::api::SessionMode Window::Mode() const
{
    return barista::api::ParseSessionMode(m_mode->currentData().toString().toStdString())
        .value_or(barista::api::SessionMode::Real);
}
void Window::RefreshSavedGamePads()
{
#ifdef Q_OS_WIN
    m_confirmedEmptyPads = false;
#endif
    ApplyGamePads({});
    ApplyStatus(m_lastStatus);
    if (!m_smokeTest) m_client.RefreshGamePads();
}
#ifdef Q_OS_WIN
bool Window::NeedsInitialPairing() const
{
    return m_confirmedEmptyPads && m_lastStatus.needsPairing && m_lastStatus.available &&
        !m_lastStatus.running && !m_lastStatus.busy && !m_pending &&
        m_lastStatus.phase == barista::api::SessionPhase::Idle;
}
#endif
void Window::RefreshDiagnostics()
{
    if (!m_smokeTest) m_client.RefreshDiagnostics();
}

QStringList Window::DiscoverAdapterNames()
{
#ifdef Q_OS_WIN
    const auto inventory = barista::windows::DiscoverRadios();
    m_windowsAdapterLabels.clear();
    for (auto it = inventory.radios.cbegin(); it != inventory.radios.cend(); ++it)
        m_windowsAdapterLabels.insert(it.key(), it.value().Label());
    return m_windowsAdapterLabels.keys();
#else
    QStringList names;
    for (const auto& adapter : QNetworkInterface::allInterfaces())
        if (IsWifiInterface(adapter)) names.push_back(adapter.name());
    return names;
#endif
}

QString Window::AdapterLabel(const QString& name) const
{
#ifdef Q_OS_WIN
    return m_windowsAdapterLabels.value(name, name);
#else
    return LinuxAdapterLabel(name);
#endif
}

void Window::RefreshAdapters()
{
    if (m_lastStatus.running || m_lastStatus.busy || m_pending) return;
    ApplyAdapters(m_smokeTest ? m_availableInterfaces : DiscoverAdapterNames());
}

void Window::ApplyAdapters(const QStringList& interfaces)
{
    QStringList available;
    for (const auto& interface : interfaces)
        if (ValidAdapterId(interface)) available.push_back(interface);
    available.removeDuplicates();
    available.sort();
    if (available == m_availableInterfaces) {
#ifdef Q_OS_WIN
        for (const auto& name : available) {
            const int index = m_interface->findData(name);
            if (index >= 0 && m_interface->itemText(index) != AdapterLabel(name))
                m_interface->setItemText(index, AdapterLabel(name));
        }
#endif
        return;
    }
    const QString selected = InterfaceName(m_interface);
    m_availableInterfaces = available;
    {
        const QSignalBlocker blocker(m_interface);
        m_interface->clear();
        for (const auto& interface : available)
            m_interface->addItem(AdapterLabel(interface),interface);
        if (ValidAdapterId(selected)) {
            if (!available.contains(selected)) m_interface->addItem(selected + " (unavailable)",selected);
            m_interface->setCurrentIndex(m_interface->findData(selected));
        }
        if (!m_interface->count()) m_interface->addItem("No Wi-Fi adapters found");
    }
    RebuildAdapterChoices();
    ApplyStatus(m_lastStatus);
}

QString Window::SupportExport(QString& error) const
{
    return barista::BuildSupportExport(m_supportReport,m_logDirectory,
        m_includeLog->isChecked() ? m_logFiles->currentText() : QString(),error);
}

void Window::ViewSelectedLog()
{
    const QString name = m_logFiles->currentText();
    if (m_logDirectory.isEmpty() || name.isEmpty() || QFileInfo(name).fileName() != name) return;
    QFile input(QDir(m_logDirectory).filePath(name));
    if (!input.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this,"Could not open log",input.errorString());
        return;
    }
    QDialog viewer(this);
    viewer.setWindowTitle(name);
    auto* layout = new QVBoxLayout(&viewer);
    auto* text = new QPlainTextEdit(QString::fromUtf8(input.readAll()),&viewer);
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(text);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close,&viewer);
    connect(buttons,&QDialogButtonBox::rejected,&viewer,&QDialog::reject);
    layout->addWidget(buttons);
    viewer.resize(820,560);
    viewer.exec();
}
void Window::ApplyGamePads(const std::vector<barista::api::GamePad>& gamePads)
{
    const QString selected = m_savedGamePads->currentItem()
        ? m_savedGamePads->currentItem()->data(Qt::UserRole).toString() : QString();
#ifdef Q_OS_WIN
    // The Windows service persists its own per-account list across guest boots.
    QMap<QString,QString> records;
#else
    auto records = m_smokeTest ? QMap<QString,QString>{} : LoadSavedGamePadsCache();
#endif
    for (const auto& gamePad : gamePads)
        records.insert(QString::fromStdString(gamePad.mac), QString::fromStdString(gamePad.name));
#ifndef Q_OS_WIN
    if (!m_smokeTest) SaveSavedGamePadsCache(records);
#endif
    m_savedGamePads->clear();
    for (auto it = records.cbegin(); it != records.cend(); ++it) {
        const QString name = it.value().isEmpty() ? "Wii U GamePad" : it.value();
        auto* item = new QListWidgetItem(UiIcon(UiSymbol::GamePad,QColor("#3d4842")),name + "\nWii U GamePad · saved pairing",m_savedGamePads);
        item->setSizeHint(QSize(0,64));
        item->setData(Qt::UserRole,it.key());
        item->setData(Qt::UserRole + 1,name);
        if (it.key() == selected) m_savedGamePads->setCurrentItem(item);
    }
    if (!m_savedGamePads->currentItem() && m_savedGamePads->count()) m_savedGamePads->setCurrentRow(0);
    m_savedGamePads->setFixedHeight(std::clamp(m_savedGamePads->count() * 72 + 8,80,300));
    m_savedGamePads->setVisible(m_savedGamePads->count() > 0);
    m_noGamePads->setVisible(m_savedGamePads->count() == 0);
    UpdateHomeDevice();
}

void Window::UpdateHomeDevice()
{
    const int count = m_savedGamePads->count();
    m_deviceTitle->setText(count == 1 ? m_savedGamePads->item(0)->data(Qt::UserRole + 1).toString() : "Wii U GamePad");
    m_homeDeviceDetail->setText(m_lastStatus.gamePadConnected ? "Connected" :
        m_lastStatus.running ? "Turn on your paired GamePad and keep it nearby." :
        count == 0 ? "No saved GamePads yet. Pair one under GamePads." :
        count == 1 ? QString("Saved · ready to reconnect") :
        QString("%1 saved GamePads · ready to reconnect").arg(count));
}
void Window::ShowConnectionProgress()
{
    // Pending(false) may arrive before the first updated service status.
    // Retain the user's request across that stale idle snapshot.
    m_connectionRequested = true;
    m_tabs->setCurrentIndex(0);
    ApplyStatus(m_lastStatus);
}

void Window::UpdateAmiiboPanel(const barista::api::SessionStatus& status)
{
    using barista::api::NfcScanState;
    const auto& nfc = status.nfc;
    const bool ready = status.capabilities.nfc && status.ownedByCaller && status.gamePadConnected;
    // The service reports Scanning once the request lands; until then the
    // click itself counts as scanning so the button cannot be pressed twice.
    if (nfc.state != NfcScanState::Idle && nfc.generation != m_amiiboGeneration) {
        m_amiiboGeneration = nfc.generation;
        m_amiiboScanRequested = false;
        m_amiiboError.clear();
    }
    if (!ready) m_amiiboScanRequested = false;
    const bool scanning = ready && (nfc.state == NfcScanState::Scanning || m_amiiboScanRequested);
    const bool writing = ready && nfc.state == NfcScanState::Writing;
    const bool found = (nfc.state == NfcScanState::Found || nfc.state == NfcScanState::Written) && nfc.tag && !scanning;
    QString modelId;
    if (found) {
        if (const auto id = barista::api::AmiiboId(*nfc.tag))
            modelId = QString::fromStdString(barista::api::HexEncode(*id)).toLower();
    }
    if (modelId != m_amiiboModelId) {
        m_amiiboModelId = modelId;
        m_amiiboLookupFailed = false;
        m_amiiboName->clear();
        m_amiiboName->hide();
        m_amiiboImage->clear();
        m_amiiboImage->setAccessibleName({});
        m_amiiboImage->hide();
        if (!m_smokeTest) m_amiiboCatalog->Lookup(modelId);
    }
    QString text;
    if (!status.capabilities.nfc && status.ownedByCaller && status.gamePadConnected)
        text = "This Barista service doesn't support the GamePad NFC reader yet.";
    else if (!ready)
        text = "Connect your GamePad, then hold an amiibo over the NFC mark at the bottom left of the GamePad's screen.";
    else if (scanning)
        text = "Hold the amiibo flat over the NFC mark at the bottom left of the GamePad's screen…";
    else switch (nfc.state) {
    case NfcScanState::Writing: text = "Saving amiibo… Keep the figure on the GamePad."; break;
    case NfcScanState::Written: text = "Amiibo save verified."; break;
    case NfcScanState::Found:
        if (modelId.isEmpty()) text = "Tag read, but it doesn't look like an amiibo.";
        else if (m_amiiboLookupFailed) text = "amiibo read. Catalog details are unavailable.";
        else if (m_amiiboName->isHidden()) text = "amiibo read. Looking up the name…";
        break;
    case NfcScanState::NotFound: text = "No amiibo found. Hold it over the NFC mark and try again."; break;
    case NfcScanState::Failed:
        text = nfc.message.empty() ? QString("The scan failed. Try again.")
            : QString::fromStdString(nfc.message);
        break;
    case NfcScanState::Cancelled: text = "Scan cancelled."; break;
    default: text = "Press Scan amiibo, then hold the figure over the NFC mark at the bottom left of the GamePad's screen.";
    }
    if (!scanning && !writing && !m_amiiboError.isEmpty()) text = m_amiiboError;
    m_amiiboStatus->setText(text);
    m_amiiboStatus->setVisible(!text.isEmpty());
    QString detail;
    if (found) {
        QStringList uidBytes;
        for (const auto byte : nfc.tag->uid) uidBytes << QString("%1").arg(byte,2,16,QChar('0')).toUpper();
        detail = "UID        " + uidBytes.join(':');
        if (!modelId.isEmpty()) detail += "\namiibo ID  " + modelId.toUpper();
        detail += QString("\nSize       %1 bytes").arg(nfc.tag->pages.size());
    }
    m_amiiboDetail->setText(detail);
    m_amiiboDetail->setVisible(!detail.isEmpty());
    m_amiiboResult->setVisible(found);
    m_amiiboScan->setEnabled(ready && !scanning && !writing);
    m_amiiboScan->setVisible(!scanning);
    m_amiiboCancel->setVisible(scanning);
    m_amiiboSave->setEnabled(found);
}
void Window::SaveAmiiboDump()
{
    const auto& nfc = m_lastStatus.nfc;
    if (!nfc.tag || (nfc.state != barista::api::NfcScanState::Found &&
        nfc.state != barista::api::NfcScanState::Written)) return;
    const auto id = barista::api::AmiiboId(*nfc.tag);
    const QString suggested = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(
        QString("amiibo-%1.bin").arg(id ? QString::fromStdString(barista::api::HexEncode(*id))
                                        : QString::fromStdString(barista::api::HexEncode(nfc.tag->uid))));
    const QString path = QFileDialog::getSaveFileName(this,"Save amiibo dump",suggested,"amiibo dump (*.bin);;All files (*)");
    if (path.isEmpty()) return;
    const auto dump = barista::api::AmiiboDump(*nfc.tag);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(dump.data()), qint64(dump.size())) != qint64(dump.size()) ||
        !file.commit()) {
        ShowMessage("Couldn't save the amiibo dump: " + file.errorString());
        return;
    }
    m_amiiboStatus->setText("Saved " + QFileInfo(path).fileName() + ".");
    m_amiiboStatus->show();
}
void Window::ApplyStatus(const barista::api::SessionStatus& status)
{
    const auto previousPhase = m_lastStatus.phase;
    const bool previousRunning = m_lastStatus.running;
    const bool previouslyConnected = m_lastStatus.gamePadConnected;
    m_lastStatus = status;
    UpdateAmiiboPanel(status);
    if (status.running && status.mode && Mode() != *status.mode) {
        // Show the mode the running session actually uses, e.g. after reopening Barista.
        const int index = m_mode->findData(QString::fromLatin1(barista::api::SessionModeName(*status.mode)));
        if (index >= 0) { m_mode->setCurrentIndex(index); return; }
    }
    CheckInstalledVersion();
    const bool available = status.available;
    const bool running = status.running;
    const bool busy = m_pending || status.busy;
    const bool owned = status.ownedByCaller;
    const bool connected = status.gamePadConnected;
    const auto phase = status.phase;
    if (running || connected || status.error || (!available && !status.activating) ||
        phase == barista::api::SessionPhase::Failed || phase == barista::api::SessionPhase::Stopping)
        m_connectionRequested = false;
    if (!busy && (!available || status.error || phase == barista::api::SessionPhase::Failed ||
        phase == barista::api::SessionPhase::Stopping ||
        (phase == barista::api::SessionPhase::Idle && previousPhase != barista::api::SessionPhase::Idle)))
        m_pairingRequested = false;
#ifdef Q_OS_WIN
    m_windowsUpdates->SetSessionBusy(running || busy || status.activating || m_connectionRequested || m_pairingRequested);
#endif
    UpdateHomeDevice();
    const QString phaseText = QString::fromLatin1(barista::api::SessionPhaseName(phase));
    if (previousRunning && !running) RefreshDiagnostics();
    if (m_pairingRequested && phase == barista::api::SessionPhase::Runtime && connected) {
        RefreshSavedGamePads();
        m_pairingRequested = false;
        m_tabs->setCurrentIndex(0);
        const QString paired = "GamePad paired. A session is now running.";
        ShowMessage(paired);
        QTimer::singleShot(6000,this,[this,paired] {
            if (m_message->text() == paired) HideMessage();
        });
    }
    const bool activating = status.activating;
#ifdef Q_OS_WIN
    const QString setupStage = m_radioSetupProgress.isEmpty() ? QStringLiteral("Preparing the Windows backend…") : m_radioSetupProgress;
#else
    const QString setupStage = QStringLiteral("Waiting for permission…");
#endif
    const auto error = m_operationError.isEmpty()
        ? status.error ? QString::fromStdString(status.error->message) : QString()
        : m_operationError;
    const bool hasError = !error.isEmpty() && !activating;

    // Header pill and the plain-language hint under the connection path.
    QString pill, hint;
    Tone tone = Tone::Neutral;
    bool serviceDown = false;
    if (activating) {
        pill = "Starting"; tone = Tone::Warning;
        hint = "Starting Barista in the background…";
    } else if (!available && status.error && status.error->diagnosticCode == "WINDOWS_RADIO_SESSION_UNAVAILABLE") {
        pill = "Unavailable"; tone = Tone::Bad; serviceDown = true;
        hint = QString::fromStdString(status.error->message);
    } else if (!available) {
        pill = "Unavailable"; tone = Tone::Bad; serviceDown = true;
        hint = "Automatic startup did not complete.";
    } else if (phase == barista::api::SessionPhase::Stopping) {
        pill = "Stopping"; tone = Tone::Warning;
        hint = "Releasing the Wi-Fi adapter…";
    } else if (busy) {
        pill = "Preparing"; tone = Tone::Warning;
#ifdef Q_OS_WIN
        hint = setupStage;
#else
        hint = "Complete any permission prompt, then allow a moment for setup.";
#endif
    } else if (running && !owned) {
        pill = "In use"; tone = Tone::Warning;
        hint = "Another Barista window owns the current session.";
    } else if (connected) {
        pill = "Connected"; tone = Tone::Good;
        hint = "Connected. Start your supported app when you are ready.";
    } else if (running) {
        pill = "Waiting"; tone = Tone::Warning;
        hint = "Turn on your paired GamePad and keep it nearby.";
    } else if (hasError) {
        pill = "Needs attention"; tone = Tone::Warning;
    } else {
        pill = "Ready";
        hint = "Turn on your GamePad, then connect. New GamePad? Pair it under GamePads.";
    }
    m_status->setText(pill);
    m_status->setAccessibleName("Session status: " + pill);
    const char* toneName = tone == Tone::Good ? "good" : tone == Tone::Warning ? "warning" : tone == Tone::Bad ? "bad" : "neutral";
    if (m_status->property("tone").toString() != toneName) {
        m_status->setProperty("tone",toneName);
        Repolish(m_status);
    }

    const bool startingConnection = m_connectionRequested || activating || busy ||
        phase == barista::api::SessionPhase::Starting ||
        phase == barista::api::SessionPhase::Preparing;
    const auto sessionMode = status.mode.value_or(barista::api::SessionMode::Real);
    const auto ifaceName = QString::fromStdString(status.interfaceName);
    const QString selectedInterface = InterfaceName(m_interface);
    const QString sessionInterface = ifaceName.isEmpty() ? selectedInterface : ifaceName;
    const std::string country = m_country->text().trimmed().toUpper().toStdString();
    const bool validCountry = country.empty() || barista::api::ValidRegulatoryCountry(country);
    const bool validAdapter = m_availableInterfaces.contains(selectedInterface);
    const bool supported = Mode() == barista::api::SessionMode::Real || status.capabilities.controller ||
        status.capabilities.controllerSetup;

    // ---- Connection path ----
    SetNode(0, serviceDown ? NodeState::Error : activating ? NodeState::Active :
        available ? NodeState::Lit : NodeState::Idle, "This PC",
        activating ? "Starting Barista service…" : available ? "Barista service running" : "Barista service unavailable");
    NodeState adapterState = NodeState::Idle;
    QString adapterDetail;
    const QString countryText = country.empty() ? QString() : " · " + QString::fromStdString(country);
    if (running && phase != barista::api::SessionPhase::Starting && phase != barista::api::SessionPhase::Preparing) {
        adapterState = NodeState::Lit;
        adapterDetail = "GamePad network up" + countryText;
    } else if (startingConnection && available) {
        adapterState = NodeState::Active;
        switch (status.pairingStep)
        {
        case barista::api::PairingStep::CheckingAdapter: adapterDetail = "Checking adapter…"; break;
        case barista::api::PairingStep::SettingUpAdapter: adapterDetail = "Setting up adapter…"; break;
        case barista::api::PairingStep::CreatingNetwork: adapterDetail = "Creating network…"; break;
        case barista::api::PairingStep::None:
            adapterDetail = activating ? QStringLiteral("Waiting for the service…") :
                busy && phase == barista::api::SessionPhase::Idle ? setupStage : QStringLiteral("Starting connection…");
            break;
        }
    } else if (!validAdapter) {
        adapterDetail = ValidAdapterId(selectedInterface) ? "Saved adapter is unavailable" : "No adapter selected";
    } else {
        adapterDetail = AdapterLabel(selectedInterface) + countryText;
    }
    const QString adapterTitle = "Wi-Fi adapter";
    const bool canPickAdapter = !running && !busy && available;
    if (!canPickAdapter) m_adapterPickerOpen = false;
    m_adapterNode->setEnabled(canPickAdapter);
    m_adapterNode->findChild<QLabel*>("adapterChevron")->setVisible(canPickAdapter);
    m_adapterChoices->setVisible(m_adapterPickerOpen);
    m_adapterNode->setProperty("expanded",m_adapterPickerOpen);
    NodeState padState = connected ? NodeState::Lit :
        (running && !startingConnection) ? NodeState::Active : NodeState::Idle;
    if (startingConnection && running && phase == barista::api::SessionPhase::Runtime) padState = NodeState::Active;

    // Problems are shown on the step they belong to, with the fix beside them.
    int noticeNode = -1;
    QString noticeText, fixText, fixAction;
    const bool adapterProblem = available && !running && !busy && !validAdapter;
    const bool countryProblem = available && !running && !busy && !validCountry;
    if (serviceDown && UpdateChecker::IsAppImage()) {
        noticeNode = 0;
        noticeText = "This AppImage needs the Barista service. Install or start version " + qApp->applicationVersion() + ".";
        hint.clear();
        fixText = "AppImage guide"; fixAction = "appimage";
    } else if (hasError) {
        const QString code = status.error && !status.error->diagnosticCode.empty()
            ? QString::fromStdString(status.error->diagnosticCode)
            : QString::fromLatin1(barista::api::ClassifyDiagnosticMessage(error.toStdString()));
        const bool radioCode = code.contains("ADAPTER") || code.startsWith("AP_") || code.contains("REGULATORY") ||
            code.contains("INTERFACE") || code.contains("RADIO") || code.contains("WIFI");
        noticeNode = !available ? 0 : radioCode ? 1 : 2;
        noticeText = status.error && !status.error->action.empty()
            ? QString::fromStdString(status.error->message) + "\n" + QString::fromStdString(status.error->action)
            : error.section("\n\n",0,0);
        if (code == "AP_REGULATORY_BLOCKED") { fixText = "Check country"; fixAction = "settings"; }
        else if (radioCode && canPickAdapter) { fixText = "Choose adapter"; fixAction = "adapter"; }
    } else if (serviceDown) {
        noticeNode = 0;
        noticeText = hint;
        fixText = "Check again"; fixAction = "service";
    } else if (adapterProblem) {
        noticeNode = 1;
        noticeText = m_availableInterfaces.isEmpty()
            ? "No Wi-Fi adapter found. Plug in your GamePad adapter, then choose it here."
            : "Choose an available Wi-Fi adapter for your GamePad.";
        if (!m_adapterPickerOpen) { fixText = "Choose adapter"; fixAction = "adapter"; }
    } else if (countryProblem) {
        noticeNode = 1;
        noticeText = "Check your country code. It needs two letters, like US or GB.";
        fixText = "Open Settings"; fixAction = "settings";
    }
    if (noticeNode == 1 && adapterState == NodeState::Idle) adapterState = NodeState::Error;
    if (noticeNode == 2 && padState == NodeState::Idle) padState = NodeState::Error;
    SetNode(1, adapterState, adapterTitle, adapterDetail);
    SetNode(2, padState, QString(), QString());
    m_nodes[0].line->setProperty("lit", adapterState == NodeState::Lit);
    m_nodes[1].line->setProperty("lit", padState == NodeState::Lit);
    for (int i = 0; i < 2; ++i) Repolish(m_nodes[static_cast<size_t>(i)].line);
    if (noticeNode >= 0) PlaceNotice(noticeNode);
    m_notice->setVisible(noticeNode >= 0);
    m_noticeText->setText(noticeText);
    m_noticeFix->setText(fixText);
    m_noticeFix->setProperty("action",fixAction);
    m_noticeFix->setVisible(!fixText.isEmpty() && !(fixAction == "adapter" && m_adapterPickerOpen));
    m_errorRetry->setProperty("fix",fixText.isEmpty());
    Repolish(m_errorRetry);
    const bool hintRepeatsNotice = (noticeNode >= 0 && hint == noticeText) || hint == m_homeDeviceDetail->text();
    m_hint->setText(hint);
    m_hint->setVisible(!hint.isEmpty() && !hintRepeatsNotice && !connected);

    // ---- Live session ----
    const bool live = running && connected;
    m_pathCard->setVisible(!live);
    m_sessionPanel->setVisible(live);
    const QString modeName = sessionMode == barista::api::SessionMode::Controller ? "Controller only" :
        sessionMode == barista::api::SessionMode::Desktop ? "Desktop" :
        sessionMode == barista::api::SessionMode::GameMirroring ? "Game mirroring" : "Screen + controller";
    m_sessionSummary->setText(QString("%1 · %2").arg(modeName, sessionInterface));
    m_gamepadPhase->setText(running ? phaseText : "Idle");
    m_gamepadMode->setText(modeName);
    m_gamepadIface->setText(sessionInterface);
    if (status.batteryPercent)
        m_gamepadBattery->setText(QString("%1%").arg(*status.batteryPercent));
    else
        m_gamepadBattery->setText("—");
    m_gamepadBattery->setVisible(status.batteryPercent.has_value());
    m_gamepadBattery->setAccessibleName("GamePad battery");
    if (connected) {
        m_gamepadState->setText("Connected (5 GHz GamePad Wi-Fi)");
        SetTone(m_gamepadState, Tone::Good, true);
    } else if (running) {
        m_gamepadState->setText("Waiting for GamePad (searching…)");
        SetTone(m_gamepadState, Tone::Warning, true);
    } else if (phase == barista::api::SessionPhase::Pairing) {
        m_gamepadState->setText("Pairing mode active");
        SetTone(m_gamepadState, Tone::Warning, true);
    } else {
        m_gamepadState->setText("Session not started");
        SetTone(m_gamepadState, Tone::Neutral, false);
    }

    bool appConnected = status.application.connected;
    QString appName = QString::fromStdString(status.application.name);
    qint64 appPid = status.application.pid;
    qint64 appLastSeen = static_cast<qint64>(status.application.lastSeen);
    QString appIdleLogo = QString::fromStdString(status.application.idleLogo);
    const QString mediaEndpoint = QString::fromStdString(status.mediaEndpoint);

    // Fallback: check lock file directly if mediaEndpoint is known
    if (!appConnected && !mediaEndpoint.isEmpty())
    {
        QFile file(mediaEndpoint + ".lock");
        if (file.open(QIODevice::ReadOnly | QIODevice::Text))
        {
            while (!file.atEnd())
            {
                const QString line = QString::fromUtf8(file.readLine()).trimmed();
                const int eq = line.indexOf('=');
                if (eq > 0)
                {
                    const QString k = line.left(eq), v = line.mid(eq + 1);
                    if (k == "app") appName = v;
                    else if (k == "pid") appPid = v.toLongLong();
                    else if (k == "last_seen") appLastSeen = v.toLongLong();
                    else if (k == "idle_logo" || k == "logo") appIdleLogo = v;
                }
            }
            if (appPid > 0) appConnected = true;
        }
    }

    if (appIdleLogo.isEmpty() && !mediaEndpoint.isEmpty() && QFile::exists(mediaEndpoint + ".idle.i420"))
    {
        appIdleLogo = mediaEndpoint + ".idle.i420";
    }

    auto updateAppLogo = [this,appConnected,appIdleLogo] {
        const QString source = appConnected ? appIdleLogo : QString();
        if (source == m_appLogoSource) return;
        m_appLogoSource = source;
        const QPixmap logo = source.isEmpty() ? QPixmap{} : AppLogoPreview(source);
        m_appLogo->setText({});
        if (logo.isNull()) {
            m_appLogo->setPixmap(UiPixmap(UiSymbol::GamePad,QColor("#3d4842"),28,2.0));
            return;
        }
        m_appLogo->setPixmap(logo.scaled(m_appLogo->size(),Qt::KeepAspectRatio,Qt::SmoothTransformation));
    };
    updateAppLogo();

    if (!running) {
        m_appName->setText("No session running");
        SetTone(m_appName, Tone::Neutral, false);
        m_appLock->setText("—");
        SetTone(m_appLock, Tone::Neutral, false);
        if (m_appIdleLogo) m_appIdleLogo->setText("—");
        m_appLastSeen->setText("—");
        m_appSocket->setText("—");
    } else if (sessionMode == barista::api::SessionMode::Controller) {
        m_appName->setText("PC controller ready");
        SetTone(m_appName, Tone::Good, false);
        m_appLock->setText("Not applicable in controller mode");
        SetTone(m_appLock, Tone::Neutral, false);
        if (m_appIdleLogo) m_appIdleLogo->setText("Default (Barista)");
        m_appLastSeen->setText("Active");
        m_appSocket->setText("Internal controller bridge");
    } else if (appConnected) {
        m_appName->setText(appName.isEmpty() ? "Connected application" : appName);
        m_appName->setToolTip(appPid > 0 ? QString("Process ID: %1").arg(appPid) : QString{});
        m_appName->setStyleSheet({});
        m_appLock->setText(QString("Locked by %1").arg(appName.isEmpty() ? "active app" : appName));
        SetTone(m_appLock, Tone::Good, false);
        if (m_appIdleLogo) {
            m_appIdleLogo->setText(appIdleLogo.isEmpty() ? "Default (Barista)" : QFileInfo(appIdleLogo).fileName());
        }
        qint64 now = QDateTime::currentSecsSinceEpoch();
        qint64 diff = (appLastSeen > 0 && now >= appLastSeen) ? (now - appLastSeen) : 0;
        m_appLastSeen->setText(diff == 0 ? "Active just now" : QString("%1s ago").arg(diff));
        m_appSocket->setText(mediaEndpoint.isEmpty() ? "Active" : mediaEndpoint);
    } else {
        m_appName->setText("Waiting for an app");
        m_appName->setStyleSheet({});
        m_appLock->setText("Unlocked");
        SetTone(m_appLock, Tone::Neutral, false);
        if (m_appIdleLogo) {
            m_appIdleLogo->setText("Default (Barista)");
        }
        m_appLastSeen->setText("—");
        m_appSocket->setText(mediaEndpoint.isEmpty() ? "Listening" : mediaEndpoint);
    }
    m_appSummary->setText(!running ? "Connect your GamePad to get started." :
        appConnected ? "Screen, audio and controls connected." :
        "Open a supported app. The GamePad shows the Barista screen until then.");
    if (!appConnected) m_appName->setToolTip({});
    const bool appMode = sessionMode == barista::api::SessionMode::Real;
    m_appCard->setVisible(appMode);
    m_homeCopy->setVisible(appMode && !appConnected);
    m_controllerNote->setVisible(!appMode);
    m_controllerNote->setText(sessionMode == barista::api::SessionMode::Controller
        ? "Your GamePad is a standard PC controller. Nothing is streamed to its screen."
        : "Choose what the GamePad shows below.");

    // ---- Actions ----
    m_start->setVisible(!running);
#ifdef Q_OS_WIN
    const bool pairFirst = NeedsInitialPairing();
    m_start->setText(pairFirst ? "Pair a GamePad" : "Connect GamePad");
    m_trayStart->setText(pairFirst ? "Pair a GamePad" : "Connect GamePad");
#endif
    m_stop->setVisible(running);
    m_start->setEnabled(!m_restartRequired && available && !running && !busy && supported && validCountry && validAdapter);
    m_pair->setEnabled(!m_restartRequired && available && !running && !busy && supported &&
        barista::api::ParsePairCode(m_code->text().toStdString()).has_value() &&
        validCountry && validAdapter);
    m_stop->setEnabled(available && running && !busy && owned && phase != barista::api::SessionPhase::Stopping);
    m_stop->setText(startingConnection && !connected ? "Cancel" : "Disconnect GamePad");
#ifdef Q_OS_WIN
    const bool canEditPair = false;
    m_renamePair->setToolTip("Renaming saved GamePads is unavailable in the Windows backend.");
    m_removePair->setToolTip("Removing saved GamePads is unavailable in the Windows backend.");
#else
    const bool canEditPair = available && !running && !busy && m_savedGamePads->currentItem();
#endif
    m_renamePair->setEnabled(canEditPair);
    m_removePair->setEnabled(canEditPair);
    m_renamePair->setVisible(m_savedGamePads->count() > 0);
    m_removePair->setVisible(m_savedGamePads->count() > 0);
    m_trayStart->setEnabled(m_start->isEnabled());
    m_trayStop->setEnabled(m_stop->isEnabled());
    m_tray->setToolTip("Barista — " + pill);
    m_prepare->setEnabled(available && !running && !busy && status.capabilities.systemPreparation);
    m_health["service"]->setText(available ? "Ready" : activating ? "Starting…" : "Not available");
    SetTone(m_health["service"],available ? Tone::Good : activating ? Tone::Warning : Tone::Bad);
    const std::array healthChecks{
        std::pair{"networkManagerRunning", status.health.networkManagerRunning},
        std::pair{"polkitRunning", status.health.authorizationRunning},
        std::pair{"engineInstalled", status.health.engineInstalled},
        std::pair{"hostapdInstalled", status.health.hostapdInstalled},
        std::pair{"controllerSupported", status.capabilities.controller},
    };
    for (const auto& [key,ready] : healthChecks) {
        QString text = "Not checked";
        Tone checkTone = Tone::Neutral;
        if (available) {
            if (QString(key) == "networkManagerRunning") { text = ready ? "Running" : "Will start when needed"; checkTone = ready ? Tone::Good : Tone::Warning; }
            else if (QString(key) == "polkitRunning") { text = ready ? "Running" : "Not available"; checkTone = ready ? Tone::Good : Tone::Bad; }
            else if (QString(key) == "controllerSupported") {
                text = ready ? "Ready" : status.capabilities.controllerSetup ? "Can prepare" : "Unavailable";
                checkTone = ready ? Tone::Good : status.capabilities.controllerSetup ? Tone::Warning : Tone::Bad;
            } else { text = ready ? "Installed" : "Not available"; checkTone = ready ? Tone::Good : Tone::Bad; }
        }
        m_health[key]->setText(text);
        SetTone(m_health[key],checkTone);
    }
    QStringList missing;
    for (const auto& tool : status.health.missingTools)
        missing.push_back(QString::fromStdString(tool));
    m_health["tools"]->setText(!available ? "Not checked" : missing.isEmpty() ? "Ready" : "Missing: " + missing.join(", "));
    SetTone(m_health["tools"],!available ? Tone::Neutral : missing.isEmpty() ? Tone::Good : Tone::Bad);
    m_interface->setEnabled(!running && !busy);
    m_mode->setEnabled(!running && !busy);
    const bool modeLocked = running || busy;
    for (auto* option : {m_screenMode,m_controllerMode,m_desktopMode,m_gameMirroringMode}) option->setEnabled(!modeLocked);
    m_modeHint->setText(modeLocked ? "Disconnect to change mode" : QString());
    const bool desktopOwned = running && owned && barista::api::IsMirroringMode(sessionMode);
    m_desktop->SetGamePadConnected(connected);
    m_desktopChoose->setEnabled(desktopOwned && connected && !busy);
    m_desktopStop->setEnabled(desktopOwned && m_desktop->Requested());
    m_desktopKeyboard->setEnabled(desktopOwned && connected && m_desktop->KeyboardAvailable());
    if (!desktopOwned) {
        if (m_desktop->Requested()) m_desktop->Stop();
        m_desktopStatus->setText("Sharing starts when you connect in this mode.");
        m_desktopAttempted = false;
    } else if (!connected) {
        const bool portalSharing = DesktopUsesPortal(QGuiApplication::platformName(), qEnvironmentVariable("XDG_SESSION_TYPE"));
        m_desktopStatus->setText(m_desktop->Requested()
            ? "GamePad connection lost. Screen sharing is retained and will resume when it reconnects."
            : portalSharing ? "Turn on your GamePad. The sharing picker opens when it connects." : "Waiting for your GamePad.");
    } else if (!m_smokeTest && !m_desktopAttempted) {
        StartDesktopSharing();
    } else if (m_desktop->Requested() && !previouslyConnected) {
        m_desktopStatus->setText("GamePad reconnected. Screen sharing resumed.");
    }
    m_country->setEnabled(!running && !busy);

    // ---- Pairing ----
    const bool pairingError = status.error.has_value() || !m_operationError.isEmpty() ||
        phase == barista::api::SessionPhase::Failed;
    const bool preparing = available && (busy || (!pairingError &&
        (phase == barista::api::SessionPhase::Starting || phase == barista::api::SessionPhase::Preparing ||
        (m_pairingRequested && phase == barista::api::SessionPhase::Idle))));
    const bool pairNow = available && running && owned && !preparing && !pairingError &&
        phase == barista::api::SessionPhase::Pairing;
    m_pairTitle->setText(pairNow ? "Press SYNC on your GamePad" : "Pair a GamePad");
    m_pairInstructions->setText(pairNow
        ? "Then enter these symbols on its screen, from left to right."
        : preparing ? "Keep your GamePad nearby. The symbols appear in a moment."
        : "Turn on your GamePad and keep it nearby, then start pairing. This can replace its pairing with a Wii U.");
    QString stage;
    Tone stageTone = Tone::Neutral;
    if (!available) {
        stage = "Barista isn't ready.\nCheck Settings → Support, then try again.";
        stageTone = Tone::Bad;
    } else if (preparing) {
        switch (status.pairingStep)
        {
        case barista::api::PairingStep::CheckingAdapter: stage = "Checking adapter…"; break;
        case barista::api::PairingStep::SettingUpAdapter: stage = "Setting up adapter…"; break;
        case barista::api::PairingStep::CreatingNetwork: stage = "Creating network…"; break;
        case barista::api::PairingStep::None:
            stage = phase == barista::api::SessionPhase::Idle
                ? setupStage : QStringLiteral("Starting pairing…");
            break;
        }
    } else if (pairingError) {
        stage = status.error && status.error->diagnosticCode == "AP_REGULATORY_BLOCKED"
            ? "Check your Wi-Fi country in Settings → General.\nSee Settings → Support if pairing still won't start."
            : "Pairing couldn't start. Try again.\nSee Settings → Support for help.";
        stageTone = Tone::Bad;
    } else if (running && !pairNow) {
        stage = "Disconnect the current session on Home before pairing.";
        stageTone = Tone::Warning;
    } else if (!supported) {
        stage = "Choose Screen + controller on Home.";
        stageTone = Tone::Warning;
    } else if (!validAdapter) {
        stage = "Choose an available Wi-Fi adapter on Home or in Settings.";
    } else if (!validCountry) {
        stage = "Check your country code in Settings → General.";
        stageTone = Tone::Warning;
    }
    m_pairStage->setText(stage);
    SetTone(m_pairStage,stageTone,true);
    m_pairContent->setCurrentWidget(pairNow ? m_pairSymbols : m_pairStage);
    m_pairContent->setVisible(pairNow || !stage.isEmpty());
    static_cast<PairingProgressLabel*>(m_pairStage)->SetBreathing(preparing);
    m_pair->setEnabled(m_pair->isEnabled() && !preparing);
    m_pair->setText(preparing ? "Starting…" : pairNow ? "Pairing…" : "Pair");
    const bool pairingActive = m_pairingRequested || (owned &&
        (phase == barista::api::SessionPhase::Pairing ||
         ((phase == barista::api::SessionPhase::Starting || phase == barista::api::SessionPhase::Preparing) &&
          status.pairingStep != barista::api::PairingStep::None)));
    m_cancelPair->setVisible(pairingActive && phase != barista::api::SessionPhase::Stopping);
    m_endpoint->setText(mediaEndpoint);
    m_copy->setEnabled(!m_endpoint->text().isEmpty());
    m_homeCopy->setEnabled(!m_endpoint->text().isEmpty());
    if (!error.isEmpty()) {
        QString details = error;
        if (status.error && !status.error->diagnosticCode.empty())
            details += "\n\nCode: " + QString::fromStdString(status.error->diagnosticCode);
        if (status.error && !status.error->action.empty())
            details += "\nTry this: " + QString::fromStdString(status.error->action);
        m_details->setText(details);
    }
    else if (available && !supported) m_details->setText("Controller support cannot be prepared automatically. Check kernel module tools and uinput support.");
    else if (available) m_details->setText(QString("Service: %1\nSession: %2\nMode: %3")
        .arg(QString::fromStdString(status.platform),phaseText,
            QString::fromLatin1(barista::api::SessionModeName(sessionMode))));
    const bool retryable = !status.error || (status.error->code != barista::api::ErrorCode::Unauthorized &&
        status.error->code != barista::api::ErrorCode::Unsupported &&
        status.error->code != barista::api::ErrorCode::InvalidArgument);
    m_errorDetails->setVisible(hasError);
    m_errorRetry->setVisible(hasError);
    m_errorRetry->setEnabled(hasError && retryable && !running && !busy &&
        (!available || m_start->isEnabled()));
    m_refreshAdapters->setEnabled(!running && !busy);
}

void Window::RefreshDesktopSources()
{
    const auto previous = m_desktopSource->currentData().toString();
    m_desktopSource->clear();
    const bool portal = DesktopUsesPortal(QGuiApplication::platformName(), qEnvironmentVariable("XDG_SESSION_TYPE"));
    if (portal && !m_touchMouse->isChecked()) {
        m_desktopSource->addItem("Choose a monitor or application in the screen-sharing picker");
        m_desktopSource->setEnabled(false);
        return;
    }
    const auto screens = QGuiApplication::screens();
    for (auto* screen : screens)
        m_desktopSource->addItem("Monitor: " + screen->name(), screen->name());
    m_desktopSource->setEnabled(true);
    const auto selected = previous.isEmpty() ? QSettings().value("desktop/monitor").toString() : previous;
    const int selectedIndex = m_desktopSource->findData(selected);
    if (selectedIndex >= 0) m_desktopSource->setCurrentIndex(selectedIndex);
    if (portal) return;
#ifdef BARISTA_X11_CAPTURE
    if (QGuiApplication::platformName() == "xcb") {
        if (!m_smokeTest)
            for (const auto& window : X11Capture().Windows())
                m_desktopSource->addItem("Application: " + window.title, QVariant::fromValue(window.id));
        return;
    }
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (!m_smokeTest)
        for (const auto& window : QWindowCapture::capturableWindows())
            m_desktopSource->addItem("Application: " + window.description(), QVariant::fromValue(window));
#endif
}
void Window::StartDesktopSharing()
{
    if (m_smokeTest) return;
    m_desktopAttempted = true;
    const bool desktopControls = m_lastStatus.mode == barista::api::SessionMode::Desktop;
    m_desktop->SetTouchMouse(m_touchMouse->isChecked());
    m_desktop->SetSystemAudio(m_systemAudio->isChecked());
    const auto selection = m_desktopSource->currentData();
    if (desktopControls && m_touchMouse->isChecked())
        QSettings().setValue("desktop/monitor", selection.toString());
    if (selection.metaType().id() == QMetaType::UInt) {
        m_desktop->Start(QString::fromStdString(m_lastStatus.mediaEndpoint), nullptr, selection, desktopControls);
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (selection.canConvert<QCapturableWindow>()) {
        m_desktop->Start(QString::fromStdString(m_lastStatus.mediaEndpoint), nullptr, selection, desktopControls);
        return;
    }
#endif
    {
        QScreen* selected = QGuiApplication::primaryScreen();
        for (auto* screen : QGuiApplication::screens())
            if (screen->name() == selection.toString()) selected = screen;
        m_desktop->Start(QString::fromStdString(m_lastStatus.mediaEndpoint), selected, {}, desktopControls);
    }
}
