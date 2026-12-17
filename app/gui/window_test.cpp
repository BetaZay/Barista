#include "window.h"
#include "amiibo_catalog.h"
#include "desktop_streamer.h"
#ifdef BARISTA_DESKTOP_CLIENT
#include "api/controller_input.h"
#endif
#include "desktop_backend.h"
#include "cafe_icons.h"
#include "ui_icons.h"
#include "pairing_pattern.h"
#include "support_export.h"
#ifdef Q_OS_WIN
#include "update_checker.h"
#include "windows_update_panel.h"
#endif
#include <QApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTabBar>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QAbstractItemView>
#include <QTimer>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QListWidget>
#include <QFileInfo>
#include <QFile>
#include <QTemporaryDir>
#include <QClipboard>
#include <QImage>
#include <QDir>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolBar>
#include <QMenuBar>
#include <QAction>
#include <QDialog>
#include <QSet>
#include <QSvgRenderer>
#include <QShortcut>
#include <QStackedWidget>
#include <algorithm>
#include <iostream>
#include <stdexcept>

void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
int main(int argc, char** argv)
{
    QApplication app(argc,argv);
    try {
        Check(DesktopUsesPortal("wayland", ""), "native Wayland selects portal");
        Check(DesktopUsesPortal("wayland-egl", "wayland"), "Wayland EGL selects portal");
        Check(DesktopUsesPortal("xcb", "wayland"), "XWayland still selects the Wayland portal");
        Check(!DesktopUsesPortal("xcb", "x11"), "native X11 uses direct capture");
        Check(!DesktopUsesPortal("xcb", ""), "X11 without session metadata uses direct capture");
        Check(!DesktopUsesPortal("offscreen", "wayland"), "offscreen tests never open the live portal");
#ifdef BARISTA_DESKTOP_CLIENT
        barista_input input{};
        input.raw[1] = 0x34;
        input.raw[2] = 0x80;
        input.acceleration_g[0] = -0.25f;
        input.gyro_dps[1] = 42.0f;
        auto bytes = barista::api::EncodeControllerInput(input);
        barista::GamePadMotion motion;
        Check(bytes.size() == 152 && bytes[2] == 0x80 && bytes[130] == 0x80 && bytes[131] == 0xbe &&
              bytes[146] == 0x28 && bytes[147] == 0x42, "mirroring keeps the existing D-Bus input layout");
        Check(barista::api::DecodeControllerInput(bytes, motion) && motion.sequence == 0x34 &&
              motion.accelerationG[0] == -0.25f && motion.angularVelocityDegreesPerSecond[1] == 42.0f,
              "mirroring preserves calibrated motion");
        bytes[147] = 0x7f;
        Check(barista::api::DecodeControllerInput(bytes, motion) && motion.accelerationG[0] == 0.0f &&
              motion.angularVelocityDegreesPerSecond[1] == 0.0f, "invalid calibration falls back to raw input");
        Check(barista::api::DecodeControllerInput(input.raw, motion) && motion.sequence == 0x34 &&
              !barista::api::DecodeControllerInput(std::span(bytes).first(151), motion),
              "accept raw reports and reject truncated motion data");
#endif
#ifdef Q_OS_LINUX
        {
            qputenv("BARISTA_APPIMAGE","1");
            Window image(true);
            auto* help = image.findChild<QPushButton*>("updateHelp");
            auto* fix = image.findChild<QPushButton*>("pathNoticeFix");
            auto* notice = image.findChild<QLabel*>("pathNoticeText");
            auto* updates = image.findChild<QLabel*>("updateStatus");
            Check(help && help->text() == "AppImage guide" && fix && notice && updates,
                "AppImage offers setup instructions in About");
            barista::api::SessionStatus service;
            auto applyService = [&] {
                Check(QMetaObject::invokeMethod(&image,"ApplyStatus",Qt::DirectConnection,
                    Q_ARG(barista::api::SessionStatus,service)),"apply AppImage service status");
            };
            service.error.emplace().message = "Service missing";
            applyService();
            Check(notice->text().contains("Barista service") && !fix->isHidden() &&
                fix->property("action").toString() == "appimage","missing service offers the AppImage guide");
            service.error.reset();
            service.available = true;
            applyService();
            Check(fix->property("action").toString() != "appimage","service recovery clears the setup action");
            service.serviceVersion = "9.9.999";
            applyService();
            Check(updates->text().contains("same version") &&
                !image.findChild<QPushButton*>("startButton")->isEnabled(),
                "mismatched AppImage and service block new sessions and explain how to recover");
            qunsetenv("BARISTA_APPIMAGE");
        }
#endif
        Window window(true); window.show();
        QApplication::processEvents();
        auto screenshot = [&](const QString& name) {
            const QString directory = qEnvironmentVariable("BARISTA_QOL_SCREENSHOT_DIR");
            if (directory.isEmpty()) return;
            Check(QDir().mkpath(directory),"create screenshot directory");
            QApplication::processEvents();
            Check(window.grab().save(QDir(directory).filePath(name)),"save QoL screenshot");
        };
        auto* start = window.findChild<QPushButton*>("startButton");
        auto* stop = window.findChild<QPushButton*>("stopButton");
        auto* pair = window.findChild<QPushButton*>("pairButton");
        auto* country = window.findChild<QLineEdit*>("regulatoryCountry");
        auto* advanced = window.findChild<QWidget*>("advancedPanel");
        Check(start && stop && pair && country && advanced,"required controls");
        Check(!window.findChild<QToolBar*>("sessionToolbar"),"session controls are not duplicated in a toolbar");
        Check(!window.findChild<QMenuBar*>(),"window has no top menu bar");
        auto* quitButton = window.findChild<QPushButton*>("quitButton");
        auto* quitAction = window.findChild<QAction*>("quitAction");
        Check(quitButton && quitAction && quitAction->shortcut() == QKeySequence(QKeySequence::Quit),"Quit retains its keyboard shortcut");
        Check(!start->isEnabled() && !stop->isEnabled(),"service missing disables actions");
        auto* tabs = window.findChild<QTabWidget*>("mainPages");
        auto* settingsTabs = window.findChild<QTabWidget*>("settingsTabs");
        Check(tabs->count() == 3 && tabs->tabText(2) == "Settings", "bottom navigation has only Home, GamePads and Settings");
        Check(settingsTabs && settingsTabs->count() == 4 && settingsTabs->tabText(0) == "General" &&
            settingsTabs->tabText(1) == "Session" && settingsTabs->tabText(2) == "Support" &&
            settingsTabs->tabText(3) == "About", "Settings contains the four requested tabs");
        Check(!window.findChild<QPushButton*>("navConnection") && !window.findChild<QPushButton*>("navAbout"),
            "Connection and About are not top-level pages");
        Check(!window.findChild<QDialog*>("pairingDialog") && !window.findChild<QDialog*>("waitingDialog"),
            "pairing and connection progress are inline, not dialogs");
        Check(!window.findChild<QPushButton*>("connectionStartButton") &&
            !window.findChild<QPushButton*>("connectionStopButton") && advanced->findChildren<QPushButton*>().isEmpty(),
            "Session info is read-only without duplicated connection actions");
        auto* preferences = window.findChild<QPushButton*>("navSettings");
        auto* back = window.findChild<QPushButton*>("navHome");
        auto* screenMode = window.findChild<QPushButton*>("screenModeButton");
        auto* controllerMode = window.findChild<QPushButton*>("controllerModeButton");
        auto* desktopMode = window.findChild<QPushButton*>("desktopModeButton");
        auto* gameMirroringMode = window.findChild<QPushButton*>("gameMirroringModeButton");
        Check(gameMirroringMode, "game mirroring mode exists");
        auto* systemAudio = window.findChild<QCheckBox*>("desktopSystemAudioCheck");
        Check(systemAudio && !systemAudio->isChecked(), "smoke tests do not capture system sound");
        auto* desktopPanel = window.findChild<QWidget*>("desktopSharingPanel");
        auto* touchMouse = window.findChild<QCheckBox*>("desktopTouchMouseCheck");
        Check(touchMouse && !touchMouse->isChecked(), "touch pointer control requires explicit opt-in");
        QImage tall(100,200,QImage::Format_RGB888); tall.fill(Qt::red);
        const auto mirrored = DesktopStreamer::Letterbox(tall);
        Check(mirrored.size() == QSize(864,480) && mirrored.pixelColor(427,240) == QColor(Qt::red) &&
              mirrored.pixelColor(20,240) == QColor(Qt::black) && mirrored.pixelColor(860,240) == QColor(Qt::black),
              "desktop mirroring preserves aspect ratio and coded padding");
        Check(desktopMode && desktopPanel && desktopPanel->isHidden(), "desktop capture controls hidden outside desktop mode");
        Check(preferences && back && screenMode && controllerMode,"navigation and mode controls");
        Check(screenMode->parentWidget()->window() == &window && screenMode->isVisibleTo(tabs->widget(0)),
            "modes are chosen on Home");
        const QSize initialSize = window.size();
        Check(window.findChild<QLabel*>("homeLogo"),"Home displays Barista branding");
        Check(!QFileInfo::exists(":/barista/app/branding/gamepad.svg"),"previous standalone icon is no longer bundled");
        for (const QString name : {"home","gamepad-alt","signal-high","cog","info-circle","plus","caret-right",
                "stop","reload","copy","external","save","pencil","trash","exit","computer"}) {
            QSvgRenderer svg(":/barista/icons/kenney/" + name + ".svg");
            Check(svg.isValid(),"every interface icon is a valid bundled Kenney SVG");
        }
        for (int symbol = 0; symbol <= static_cast<int>(CafeSymbol::Computer); ++symbol) {
            const auto icon = CafeIcon(static_cast<CafeSymbol>(symbol));
            for (const int size : {20,24,48}) {
                const QImage pixels = icon.pixmap(size,size).toImage();
                int visible = 0;
                for (int y = 0; y < pixels.height(); ++y)
                    for (int x = 0; x < pixels.width(); ++x)
                        if (pixels.pixelColor(x,y).alpha() > 100) ++visible;
                Check(visible > size * size / 10,"icon has enough visual weight at button, sidebar and high-DPI sizes");
            }
        }
        const QColor iconColor("#927456");
        const auto gamePadIcon = CafeIcon(CafeSymbol::GamePad,iconColor);
        const auto normalIcon = gamePadIcon.pixmap(84,84).toImage();
        const auto disabledIcon = gamePadIcon.pixmap(84,84,QIcon::Disabled).toImage();
        int normalAlpha = 0, disabledAlpha = 0;
        for (int y = 0; y < normalIcon.height(); ++y) {
            for (int x = 0; x < normalIcon.width(); ++x) {
                const auto pixel = normalIcon.pixelColor(x,y);
                normalAlpha += pixel.alpha();
                disabledAlpha += disabledIcon.pixelColor(x,y).alpha();
                if (pixel.alpha() == 255)
                    Check(pixel == iconColor,"GamePad SVG uses the requested theme color");
            }
        }
        Check(normalAlpha > 0 && disabledAlpha > 0 && disabledAlpha < normalAlpha,
            "GamePad SVG renders visible artwork and a dimmed disabled state");
        for (int symbol = 0; symbol <= static_cast<int>(UiSymbol::Alert); ++symbol) {
            const QImage pixels = UiPixmap(static_cast<UiSymbol>(symbol),QColor("#17212b"),24,2.0).toImage();
            int visible = 0;
            for (int y = 0; y < pixels.height(); ++y)
                for (int x = 0; x < pixels.width(); ++x)
                    if (pixels.pixelColor(x,y).alpha() > 100) ++visible;
            Check(visible > 20,"every companion icon renders visible strokes");
        }
        for (int symbol = 0; symbol < 4; ++symbol)
            Check(!PairSymbolPixmap(symbol,Qt::white,40).isNull(),"pairing symbols render as drawn shapes");
        auto* sidebarStatus = window.findChild<QLabel*>("sessionStatus");
        Check(!window.findChild<QWidget*>("sidebar"),"the sidebar has been replaced by bottom navigation");
        Check(sidebarStatus && quitButton->parentWidget()->objectName() == "header" &&
            sidebarStatus->parentWidget()->objectName() == "header","status and Quit share the header");
        Check(!quitButton->accessibleName().isEmpty(),"icon-only Quit has an accessible name");
        const QColor ground("#edefea");
        auto nearGround = [&](const QColor& color) {
            return std::abs(color.red() - ground.red()) < 6 && std::abs(color.green() - ground.green()) < 6 &&
                std::abs(color.blue() - ground.blue()) < 6;
        };
        for (const QString name : {"Home","GamePads","Settings"}) {
            auto* nav = window.findChild<QPushButton*>("nav" + name);
            Check(nav && !nav->icon().pixmap(24,24).isNull(),"navigation has self-contained icons");
            nav->click();
            Check(nav->isChecked() && tabs->tabText(tabs->currentIndex()) == name,"navigation selects the correct page");
            QApplication::processEvents();
            const auto pageImage = window.grab().toImage();
            if (!nearGround(pageImage.pixelColor(4,4)) || !nearGround(pageImage.pixelColor(10,pageImage.height() / 2)))
                std::cerr << name.toStdString() << " " << pageImage.pixelColor(4,4).name().toStdString() << " " << pageImage.pixelColor(10,pageImage.height() / 2).name().toStdString() << "\n";
            Check(nearGround(pageImage.pixelColor(4,4)) && nearGround(pageImage.pixelColor(10,pageImage.height() / 2)),
                "every page sits on the companion ground colour");
            Check(quitButton->isVisible(),"Quit is available on every page");
        }
        for (int index = 0; index < settingsTabs->count(); ++index) {
            settingsTabs->setCurrentIndex(index);
            QApplication::processEvents();
            const auto settingsImage = window.grab().toImage();
            Check(nearGround(settingsImage.pixelColor(10,settingsImage.height() / 2)),
                "all Settings tabs share the ground colour");
        }
        settingsTabs->setCurrentIndex(0);
        QApplication::processEvents();
        auto* periodicKeyframes = settingsTabs->widget(0)->findChild<QCheckBox*>("periodicKeyframesCheck");
        Check(periodicKeyframes && periodicKeyframes->isVisible() && !periodicKeyframes->isChecked() &&
            periodicKeyframes->text() == "Periodic keyframes", "General offers periodic keyframes, off by default");
        Check(periodicKeyframes->accessibleDescription().contains("next time you connect"),
            "keyframe preference explains when it takes effect");
        periodicKeyframes->click();
        Check(periodicKeyframes->isChecked(),"periodic keyframes can be enabled");
        auto* settingsBar = settingsTabs->tabBar();
        Check(std::abs(settingsBar->width() - settingsTabs->width()) <= 2 &&
            settingsBar->tabRect(3).right() >= settingsTabs->width() - 2,
            "Settings tabs expand across the full content width");
        window.resize(initialSize.width() + 180,initialSize.height());
        QApplication::processEvents();
        Check(settingsBar->tabRect(3).right() >= settingsTabs->width() - 2,
            "Settings tabs continue to fill the width after resizing");
        window.resize(initialSize);
        back->click();
        window.findChild<QPushButton*>("navSettings")->click();
        Check(quitButton->isVisible(),"Quit is available in the sidebar");
        back->click();
        Check(!advanced->isVisible(),"technical details not on General");
        preferences->click();
        settingsTabs->setCurrentIndex(1);
        Check(advanced->isVisible(),"Session tab opens session details");
        back->click(); Check(tabs->currentIndex() == 0 && window.size() == initialSize,"navigation preserves window size");
        preferences->click();
        Check(!window.findChild<QWidget*>("supportPanel")->isVisible(),"diagnostics are separate from Connection");
        settingsTabs->setCurrentIndex(2);
        Check(window.findChild<QWidget*>("supportPanel")->isVisible(),"Support tab opens diagnostics directly");
        Check(!window.findChild<QPushButton*>("supportToggle"),"Support no longer needs an expansion toggle");
        Check(window.findChild<QLineEdit*>("mediaEndpoint")->isReadOnly(),"automatic socket is not editable");
        Check(!window.findChild<QPushButton*>("prepareButton")->isEnabled(),"no repair without service");
        auto* viewLog = window.findChild<QPushButton*>("viewLogButton");
        auto* openLogs = window.findChild<QPushButton*>("openLogsButton");
        auto* copyDiagnostics = window.findChild<QPushButton*>("copyDiagnosticsButton");
        auto* saveDiagnostics = window.findChild<QPushButton*>("saveDiagnosticsButton");
        Check(viewLog && openLogs && copyDiagnostics && saveDiagnostics,"support log controls exist");
        Check(!viewLog->isEnabled() && !copyDiagnostics->isEnabled(),"support controls wait for diagnostics");
        auto* client = window.findChild<ControlClient*>();
        Check(client,"control client exists");
        int operations = 0;
        QObject::connect(client,&ControlClient::Pending,[&](bool pending) { if (pending) ++operations; });
        emit client->Diagnostics("safe report","/var/log/barista/support",{"run-test.log","pairing-test.log"},"12345678-abcd");
        Check(viewLog->isEnabled() && openLogs->isEnabled() && copyDiagnostics->isEnabled() &&
            saveDiagnostics->isEnabled(),"support controls enable with diagnostics");
        Check(window.findChild<QComboBox*>("supportLogFiles")->count() == 2,"support logs are listed");
        Check(window.findChild<QLabel*>("supportId")->text().contains("12345678"),"support ID is shown");
        barista::api::SessionStatus status;
        status.available = true;
        status.capabilities.controller = true;
        auto apply = [&] {
            Check(QMetaObject::invokeMethod(&window,"ApplyStatus",Qt::DirectConnection,
                Q_ARG(barista::api::SessionStatus,status)),"apply status");
        };
        apply(); Check(start->isEnabled() && pair->isEnabled() && !stop->isEnabled(),"idle actions");
        {
            auto* scan = window.findChild<QPushButton*>("scanAmiiboButton");
            auto* cancelScan = window.findChild<QPushButton*>("cancelAmiiboButton");
            auto* saveDump = window.findChild<QPushButton*>("saveAmiiboButton");
            auto* amiiboStatus = window.findChild<QLabel*>("amiiboStatus");
            auto* amiiboDetail = window.findChild<QLabel*>("amiiboDetail");
            auto* amiiboName = window.findChild<QLabel*>("amiiboName");
            auto* amiiboImage = window.findChild<QLabel*>("amiiboImage");
            auto* catalog = window.findChild<AmiiboCatalog*>();
            Check(amiiboName && amiiboImage && catalog, "amiibo catalog result widgets exist");
            Check(scan && cancelScan && saveDump && amiiboStatus && amiiboDetail,"amiibo controls exist");
            Check(!scan->isEnabled() && !saveDump->isEnabled(),"amiibo scan waits for an owned connected GamePad");
            auto nfcStatus = status;
            nfcStatus.running = true; nfcStatus.ownedByCaller = true; nfcStatus.gamePadConnected = true;
            nfcStatus.phase = barista::api::SessionPhase::Runtime;
            nfcStatus.mode = barista::api::SessionMode::Real;
            nfcStatus.capabilities.nfc = true;
            auto applyNfc = [&] {
                Check(QMetaObject::invokeMethod(&window,"ApplyStatus",Qt::DirectConnection,
                    Q_ARG(barista::api::SessionStatus,nfcStatus)),"apply NFC status");
            };
            applyNfc();
            Check(scan->isEnabled() && cancelScan->isHidden(),"amiibo scan is offered once connected");
            nfcStatus.nfc.state = barista::api::NfcScanState::Scanning;
            nfcStatus.nfc.generation = 1;
            applyNfc();
            Check(scan->isHidden() && !cancelScan->isHidden() && amiiboStatus->text().contains("NFC mark"),
                "scanning shows cancel and guidance");
            barista::api::NfcTag tag;
            tag.uid = {0x04,0x11,0x22,0x33,0x44,0x55,0x66};
            tag.pages.assign(barista::api::Ntag215Bytes,0);
            tag.pages[12] = 0xf1; tag.pages[13] = 0x10; tag.pages[14] = 0xff; tag.pages[15] = 0xee;
            const auto bowserId = QByteArray::fromHex("0005000003730102");
            std::copy(bowserId.begin(), bowserId.end(), tag.pages.begin() + 84);
            nfcStatus.nfc.state = barista::api::NfcScanState::Found;
            nfcStatus.nfc.tag = tag;
            applyNfc();
            Check(saveDump->isEnabled() && !amiiboDetail->isHidden() &&
                amiiboDetail->text().contains("04:11:22:33:44:55:66") &&
                amiiboDetail->text().contains("0005000003730102"),"found amiibo shows UID and amiibo ID");
            emit catalog->NameReady("0005000003730102", "Bowser (Wedding Outfit)");
            QImage figure(8, 8, QImage::Format_RGB32);
            figure.fill(Qt::red);
            emit catalog->ImageReady("0005000003730102", figure);
            applyNfc();
            Check(!amiiboName->isHidden() && amiiboName->text() == "Bowser (Wedding Outfit)" &&
                !amiiboImage->isHidden() && !amiiboImage->pixmap().isNull(),
                "model name and artwork remain visible across status polls");
            nfcStatus.nfc.state = barista::api::NfcScanState::Writing;
            ++nfcStatus.nfc.generation;
            applyNfc();
            Check(!scan->isEnabled() && cancelScan->isHidden() && !saveDump->isEnabled() &&
                amiiboStatus->text().contains("Keep the figure"), "a save in progress keeps the reader busy");
            nfcStatus.nfc.state = barista::api::NfcScanState::Written;
            applyNfc();
            Check(scan->isEnabled() && saveDump->isEnabled() && amiiboStatus->text().contains("verified"),
                "the verified figure can be exported");
            emit client->NfcError("NFC needs a connected GamePad");
            Check(amiiboStatus->text() == "NFC needs a connected GamePad" && scan->isEnabled(),
                "refused scan explains itself and can be retried");
            apply();
            emit catalog->NameReady("0005000003730102", "Bowser (Wedding Outfit)");
            emit catalog->ImageReady("0005000003730102", figure);
            Check(amiiboName->isHidden() && amiiboImage->isHidden(),
                "late catalog events leave an ended scan clear");
            Check(!scan->isEnabled() && !saveDump->isEnabled(),"amiibo controls disable after the session ends");
        }
#ifdef Q_OS_WIN
        {
            auto* checker = window.findChild<UpdateChecker*>();
            auto* channel = window.findChild<QComboBox*>("updateChannel");
            auto* download = window.findChild<QPushButton*>("downloadUpdate");
            auto* install = window.findChild<QPushButton*>("installUpdate");
            auto* cancel = window.findChild<QPushButton*>("cancelUpdate");
            auto* view = window.findChild<QPushButton*>("viewUpdate");
            auto* hint = window.findChild<QLabel*>("updateSessionHint");
            Check(checker && channel && channel->count() == 2 && download && install && cancel && view && hint,
                "Windows update controls exist");
            Check(download->isHidden() && install->isHidden(), "no update action before discovery");
            tabs->setCurrentIndex(0);
            emit checker->UpdateAvailable("9.8.765");
            Check(!download->isHidden() && install->isHidden() && view->isVisible(), "new update is offered on Home");
            view->click();
            Check(tabs->currentIndex() == 2 && settingsTabs->tabText(settingsTabs->currentIndex()) == "About",
                "update notice opens Windows updater");
            emit checker->BusyChanged(true);
            Check(!channel->isEnabled() && cancel->isVisible() && !download->isVisible(),
                "download exposes cancellation and locks channel selection");
            emit checker->BusyChanged(false);
            emit checker->InstallReady("9.8.765");
            Check(install->isVisible() && install->isEnabled(), "verified update waits for an install click");
            status.busy = true; apply();
            Check(!install->isEnabled() && hint->isVisible(), "another session blocks update installation");
            status.busy = false; status.running = true; apply();
            Check(!install->isEnabled(), "running GamePad session blocks update installation");
            status.running = false; apply();
            Check(install->isEnabled() && hint->isHidden(), "verified update remains ready after session ends");
            auto* panel = window.findChild<WindowsUpdatePanel*>();
            quint64 request = 0;
            QObject observer;
            QObject::connect(panel, &WindowsUpdatePanel::CheckServiceIdle, &observer, [&](quint64 id) { request = id; });
            install->click();
            Check(request && !install->isEnabled() && !channel->isEnabled(), "install waits for a fresh service reply");
            emit client->UpdateIdleChecked(request, "Another account is pairing a GamePad.");
            Check(install->isEnabled() && panel->Status()->text().contains("Another account"),
                "a late active session leaves the verified update ready for retry");
            install->click();
            const auto cancelledRequest = request;
            cancel->click();
            emit client->UpdateIdleChecked(cancelledRequest, "stale failure");
            Check(!panel->Status()->text().contains("stale failure") && install->isHidden(),
                "cancelling the idle check ignores its late result");
            emit checker->AvailabilityCleared();
            Check(download->isHidden() && install->isHidden() && !view->isVisible(),
                "a cleared update cannot be installed from a stale notice");
            settingsTabs->setCurrentIndex(0);
            tabs->setCurrentIndex(0);
        }
        status.needsPairing = true; apply();
        Check(start->text() == "Connect GamePad", "unknown saved-pad list retains Connect");
        emit client->GamePads({});
        Check(start->text() == "Pair a GamePad", "empty fresh profile offers first pairing");
        start->click();
        Check(tabs->currentIndex() == 1 && window.findChild<QWidget*>("pairingPanel")->isVisible() && operations == 0,
            "first use opens pairing before any radio operation");
        tabs->setCurrentIndex(0);
        emit client->GamePads({{"00:11:22:33:44:55","Saved GamePad"}});
        Check(start->text() == "Connect GamePad", "a known pad retains Connect");
        status.needsPairing = false; apply();
        emit client->GamePads({});
        Check(start->text() == "Connect GamePad", "an empty list with existing pairing state retains Connect");
#endif
        gameMirroringMode->click();
        Check(gameMirroringMode->isChecked() && !desktopPanel->isHidden(), "game mirroring shows sharing controls");
        Check(window.findChild<QPushButton*>("desktopKeyboardButton")->isHidden(), "game mirroring hides desktop keyboard");
        Check(window.findChild<QLabel*>("modeDescription")->text().contains("standard controller"), "game mirroring describes controller input");
        desktopMode->click();
        Check(!window.findChild<QPushButton*>("desktopKeyboardButton")->isHidden(), "desktop restores keyboard control");
        if (!qEnvironmentVariable("BARISTA_QOL_SCREENSHOT_DIR").isEmpty())
        {
            const int previousPage = tabs->currentIndex();
            tabs->setCurrentIndex(0);
            QApplication::processEvents();
            for (auto* parent = desktopPanel->parentWidget(); parent; parent = parent->parentWidget())
                if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                {
                    scroll->ensureWidgetVisible(desktopPanel);
                    break;
                }
            screenshot("desktop-system-audio.png");
            tabs->setCurrentIndex(previousPage);
        }
        screenMode->click();
        Check(desktopPanel->isHidden(), "app mode hides sharing controls");
        auto* pattern = window.findChild<QLineEdit*>("pairingCode");
        Check(!window.findChild<QPushButton*>("newPairingPatternButton"),"pairing has no pattern editing action");
        Check(pattern && pattern->isReadOnly() && barista::api::ParsePairCode(pattern->text().toStdString()).has_value(),"startup generates a valid read-only pairing pattern");
        const QString originalPattern = pattern->text();
        emit client->GamePads({{"00:11:22:33:44:55","Living room GamePad"}});
        Check(window.findChild<QListWidget*>("savedGamePads")->count() == 1,"startup pattern preserves saved GamePads");
        Check(operations == 0,"generating a pattern does not call the service or replace credentials");
        const QStringList shapes{"Spade","Heart","Diamond","Club"};
        for (int i = 0; i < 4; ++i) {
            auto* symbol = window.findChild<QLabel*>(QString("pairingSymbol%1").arg(i + 1));
            Check(symbol && symbol->property("symbol").toString() == shapes[pattern->text()[i].digitValue()] &&
                !symbol->pixmap().isNull() && symbol->accessibleName().contains(shapes[pattern->text()[i].digitValue()]),
                "display-only symbols match the submitted code");
            Check(!symbol->accessibleName().isEmpty(),"pairing symbols have accessible names");
        }
        window.OpenPairing();
        auto* pairDialog = window.findChild<QWidget*>("pairingPanel");
        Check(pairDialog && pairDialog->isVisible() && tabs->currentIndex() == 1,"pairing opens inline on GamePads");
        Check(pairDialog->findChildren<QComboBox*>().isEmpty(),"pairing has no adapter or symbol selectors");
        Check(!window.findChild<QLabel*>("pairingStatus"),"pairing no longer has a separate status paragraph");
        auto* pairingInstructions = window.findChild<QLabel*>("pairingInstructions");
        auto* pairingStage = window.findChild<QLabel*>("pairingStage");
        auto* pairingContent = window.findChild<QWidget*>("pairingContent");
        auto* pairingSymbols = window.findChild<QWidget*>("pairingSymbols");
        Check(pairingInstructions && pairingStage && pairingContent && pairingSymbols,"pairing has instructions and a central stage");
        Check(pairingInstructions->text().contains("Turn on") && pairingContent->isHidden() && !pairingSymbols->isVisible(),
            "idle pairing shows only basic instructions, not symbols");
        auto* cancelPairButton = window.findChild<QPushButton*>("cancelPairButton");
        Check(cancelPairButton && cancelPairButton->isHidden(),"Cancel appears only while pairing is under way");
        back->click();
        window.OpenPairing();
        Check(pattern->text() == originalPattern,"reopening pairing preserves the startup pattern");
        back->click();
        QRandomGenerator seeded(12345);
        QSet<QString> generated;
        for (int i = 0; i < 64; ++i) {
            const auto code = NewPairingPattern(seeded);
            const auto encoded = barista::api::PairCodeName(code);
            Check(barista::api::ParsePairCode(encoded).has_value(),"generated pattern stays within protocol alphabet");
            generated.insert(QString::fromStdString(encoded));
        }
        Check(generated.size() > 1,"generator does not return a fixed pattern");
        back->click();
        Check(start->isVisible() && !stop->isVisible(),"idle shows only connect action");
        controllerMode->click();
        Check(controllerMode->isChecked() && !screenMode->isChecked() &&
            window.findChild<QComboBox*>("modeCombo")->currentData() == "controller","segmented mode updates session mode");
        desktopMode->click();
        Check(desktopMode->isChecked() && !controllerMode->isChecked() &&
            window.findChild<QComboBox*>("modeCombo")->currentData() == "desktop" &&
            !desktopPanel->isHidden(), "desktop mode exposes source selection");
        Check(!window.findChild<QPushButton*>("desktopChooseSourceButton")->isEnabled(),
            "desktop sharing cannot start without an owned connected session");
        auto* keyboardButton = window.findChild<QPushButton*>("desktopKeyboardButton");
        Check(keyboardButton && !keyboardButton->isEnabled(), "keyboard requires active desktop sharing");
        screenMode->click();
        Check(desktopPanel->isHidden(), "desktop source panel hides when leaving mode");
        Check(pairingContent->isHidden() && pair->text() == "Pair","pairing is initially instruction-only");
        auto* adapterStep = window.findChild<QLabel*>("adapterNodeDetail");
        auto* gamepadStep = window.findChild<QLabel*>("gamepadNodeDetail");
        auto* pathCard = window.findChild<QWidget*>("connectionPath");
        auto* sessionPanel = window.findChild<QWidget*>("sessionPanel");
        auto* notice = window.findChild<QWidget*>("pathNotice");
        Check(adapterStep && gamepadStep && pathCard && sessionPanel && notice,"Home shows the connection path inline");
        Check(QMetaObject::invokeMethod(&window,"ShowConnectionProgress",Qt::DirectConnection),
            "show connection progress without accessing a live service");
        Check(tabs->currentIndex() == 0,"connecting brings Home forward");
        emit client->Pending(true);
        emit client->Pending(false);
        apply();
        Check(adapterStep->property("active").toBool(),"connection progress survives Pending(false) followed by stale idle status");
        status.phase = barista::api::SessionPhase::Runtime;
        status.running = true; status.ownedByCaller = true; apply();
        Check(gamepadStep->property("active").toBool() && pathCard->isVisible() && !sessionPanel->isVisible(),
            "the GamePad step stays active while the running AP waits for a GamePad");
        Check(stop->text() == "Disconnect GamePad","a running session offers Disconnect");
        status.gamePadConnected = true; apply();
        Check(!pathCard->isVisible() && sessionPanel->isVisible(),"a connected GamePad swaps the path for the live session");
        status.gamePadConnected = false; status.running = false;
        status.phase = barista::api::SessionPhase::Idle; apply();
        QMetaObject::invokeMethod(&window,"ShowConnectionProgress",Qt::DirectConnection);
        emit client->Error("Test startup failure");
        Check(!adapterStep->property("active").toBool() && notice->isVisible() &&
            window.findChild<QLabel*>("pathNoticeText")->text().contains("Test startup failure"),
            "startup errors end progress and appear on the connection path");
        emit client->Pending(true); emit client->Pending(false);
        operations = 0;
        QApplication::processEvents();
        status.busy = true; apply();
#ifdef Q_OS_WIN
        Check(pairingStage->text() == "Preparing the Windows backend…" && pairingSymbols->isHidden(),
            "pending Windows setup hides symbols before readiness");
        for (const QString stage : {"Preparing the USB Wi-Fi adapter…", "Starting the Linux guest and GamePad network…"}) {
            emit client->RadioSetupProgress(stage);
            Check(pairingStage->text() == stage && adapterStep->text() == stage && pairingSymbols->isHidden(),
                "Windows progress follows the active USB setup or guest startup step");
        }
#else
        Check(pairingStage->text() == "Waiting for permission…" && pairingSymbols->isHidden(),
            "pending authorization hides symbols even before the service phase changes");
        Check(adapterStep->text() == "Waiting for permission…",
            "the connection path reports pending authorization");
#endif
        status.busy = false; status.phase = barista::api::SessionPhase::Preparing; apply();
        Check(pairingStage->text() == "Starting pairing…" && !pair->isEnabled() && pairingSymbols->isHidden(),
            "the service Preparing phase shows progress and prevents a duplicate request");
        status.busy = true; status.phase = barista::api::SessionPhase::Starting; apply();
        for (const auto& [step, message] : std::array{
            std::pair{barista::api::PairingStep::CheckingAdapter, "Checking adapter…"},
            std::pair{barista::api::PairingStep::SettingUpAdapter, "Setting up adapter…"},
            std::pair{barista::api::PairingStep::CreatingNetwork, "Creating network…"}})
        {
            status.pairingStep = step; apply();
            Check(pairingStage->text() == message && pairingSymbols->isHidden() && !pair->isEnabled(),
                "live startup steps replace symbols until pairing is ready");
            Check(adapterStep->text() == message,
                "the adapter step reports the detailed live startup step");
        }
        back->click();
        auto* startBreathing = adapterStep->findChild<QPropertyAnimation*>("pairingBreathing");
        Check(startBreathing && startBreathing->state() == QAbstractAnimation::Running,
            "the visible active connection step breathes");
        tabs->setCurrentIndex(1);
        Check(startBreathing->state() == QAbstractAnimation::Stopped,
            "a hidden connection step stops its animation");
        const QString frozenPattern = pattern->text();
        Check(pattern->text() == originalPattern,"pairing pattern cannot change during startup");
        window.OpenPairing();
        Check(pairingStage->isVisible() && pairingStage->text() == "Creating network…" &&
            !pairingSymbols->isVisible() && !pair->isEnabled(),"startup shows current progress in place of the hidden symbols");
        auto* breathing = pairingStage->findChild<QPropertyAnimation*>("pairingBreathing");
        auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(pairingStage->graphicsEffect());
        Check(breathing && opacity && breathing->state() == QAbstractAnimation::Running,
            "visible pairing progress breathes");
        breathing->setCurrentTime(2000);
        Check(qAbs(opacity->opacity() - 0.55) < 0.01,"progress fades gently without disappearing");
        apply();
        Check(breathing->currentTime() == 2000,"status refresh does not restart the breathing cycle");
        breathing->setCurrentTime(4000);
        Check(qAbs(opacity->opacity() - 1.0) < 0.01,"progress fades back to full opacity");
        back->click();
        Check(breathing->state() == QAbstractAnimation::Stopped && opacity->opacity() == 1.0,
            "leaving GamePads stops the pairing animation");
        window.OpenPairing();
        Check(breathing->state() == QAbstractAnimation::Running,"reopened progress resumes breathing");
        Check(pairingStage->isVisible() && !pairingSymbols->isVisible(),"reopening during startup does not reveal symbols");
        status.ownedByCaller = true;
        status.pairingStep = barista::api::PairingStep::None;
        status.busy = false; status.running = true; status.phase = barista::api::SessionPhase::Pairing; apply();
        Check(breathing->state() == QAbstractAnimation::Stopped && opacity->opacity() == 1.0,
            "ready symbols do not breathe");
        Check(pattern->text() == frozenPattern && window.findChild<QLabel*>("pairingSymbol1")->isEnabled(),"active pairing keeps symbols unchanged and readable");
        Check(window.findChild<QLabel*>("pairingTitle")->text().contains("SYNC") && cancelPairButton->isVisible() &&
            pairingInstructions->text().contains("symbols") && pairingSymbols->isVisible() &&
            !pairingStage->isVisible() && pair->text() == "Pairing…","symbols appear only when pairing is ready");
        status.busy = true; apply();
        Check(!pairingSymbols->isVisible() && pairingStage->text() == "Starting pairing…","a busy Pairing phase does not reveal symbols early");
        status.busy = false; status.ownedByCaller = false; apply();
        Check(!pairingSymbols->isVisible(),"another user's pairing session does not reveal our startup pattern");
        status.ownedByCaller = true;
        status.phase = barista::api::SessionPhase::Failed; apply();
        Check(breathing->state() == QAbstractAnimation::Stopped && opacity->opacity() == 1.0,
            "error guidance remains fully readable");
        Check(!pairingSymbols->isVisible() && pairingStage->text().contains("Try again"),
            "failure replaces ready symbols with retry guidance even without error details");
        status.running = false; status.phase = barista::api::SessionPhase::Idle; apply();
        Check(pairingContent->isHidden() && !pairingSymbols->isVisible(),"returning to idle hides symbols again");
        back->click();
        status.batteryPercent = 100; apply();
        Check(window.findChild<QLabel*>("gamepadBattery") && window.findChild<QLabel*>("gamepadBattery")->text() == "100%","GamePad battery is shown");
        status.error = barista::api::Error{.code=barista::api::ErrorCode::Failed,.message="Adapter failed",
            .diagnosticCode="ADAPTER_UNSUPPORTED",.action="Select another adapter."};
        apply();
        auto* supportDetails = window.findChild<QLabel*>("supportDetails");
        Check(supportDetails && supportDetails->text().contains("ADAPTER_UNSUPPORTED") &&
            supportDetails->text().contains("Select another adapter"),"diagnostic guidance is shown");
        status.running = true;
        status.error = barista::api::Error{.code=barista::api::ErrorCode::Failed,.message="Regulatory domain blocked",
            .diagnosticCode="AP_REGULATORY_BLOCKED",.action="Configure the country code."};
        apply();
        Check(pairingStage->text().contains("country") && pairingStage->text().contains("Settings") &&
            pairingSymbols->isHidden(),"regulatory failure gives a simple next step without exposing symbols");
        status.running = false;
        status.error.reset(); apply();
        country->setText("U"); apply();
        Check(!start->isEnabled() && !pair->isEnabled(),"invalid regulatory country disables session actions");
        country->setText("US"); apply();
        Check(start->isEnabled() && pair->isEnabled(),"valid regulatory country enables session actions");
        auto* interfaceCombo = window.findChild<QComboBox*>("interfaceCombo");
        const auto selectedName = [](QComboBox* combo) {
            return combo->currentText().contains(' ') ? combo->currentData().toString() : combo->currentText();
        };
        Check(interfaceCombo,"Settings contains the adapter selector");
        Check(!interfaceCombo->isEditable() && !interfaceCombo->lineEdit(),"adapter is selection-only");
        QSvgRenderer dropdownArrow(QStringLiteral(":/barista/icons/dropdown.svg"));
        Check(dropdownArrow.isValid(),"dropdown uses the bundled cafe-colored Kenney caret");
        window.ApplyAdapters({"wlan0","wlan1"});
        interfaceCombo->setCurrentIndex(interfaceCombo->findData("wlan0"));
        Check(selectedName(interfaceCombo) == "wlan0","Settings selects the pairing adapter");
        interfaceCombo->setCurrentIndex(interfaceCombo->findData("wlan1"));
        Check(selectedName(interfaceCombo) == "wlan1" && pattern->text() == originalPattern,"Settings updates pairing adapter without changing symbols");
        preferences->click();
        settingsTabs->setCurrentIndex(0);
        QApplication::processEvents();
        const QPointF fieldPoint(12,interfaceCombo->height() / 2.0);
        QMouseEvent fieldClick(QEvent::MouseButtonPress,fieldPoint,
            interfaceCombo->mapToGlobal(fieldPoint.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(interfaceCombo,&fieldClick);
        Check(interfaceCombo->view()->isVisible(),"clicking the adapter label area opens the dropdown");
        interfaceCombo->hidePopup();
        back->click();
        for (auto* action : {start,pair}) {
            bool warned = false, safeDefault = false;
            const auto selectedInterface = selectedName(interfaceCombo);
            QTimer::singleShot(0,[&] {
                if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
#ifdef Q_OS_WIN
                    warned = dialog->text().contains(selectedInterface) &&
                        dialog->informativeText().contains("disconnected USB Wi-Fi adapter") &&
                        dialog->informativeText().contains("releases its temporary share") &&
                        dialog->informativeText().contains("US");
#else
                    warned = dialog->text().contains("Internet access") && dialog->text().contains(selectedInterface) &&
                        dialog->informativeText().contains("US") && dialog->informativeText().contains("system-wide");
#endif
                    safeDefault = dialog->defaultButton() == dialog->button(QMessageBox::Cancel);
                    dialog->reject();
                }
            });
            action->click();
            Check(warned && safeDefault,"Wi-Fi warning with Cancel as default");
            Check(operations == 0,"cancel must not call backend");
        }
        status.running = true; status.ownedByCaller = true; apply();
        Check(!start->isEnabled() && !pair->isEnabled() && stop->isEnabled(),"owned running session");
        auto* sessionStatus = window.findChild<QLabel*>("sessionStatus");
        Check(sessionStatus && sessionStatus->property("tone") == "warning" && sessionStatus->text() == "Waiting",
            "waiting GamePad uses the warning pill");
        Check(!start->isVisible() && stop->isVisible(),"running shows only disconnect action");
        Check(!screenMode->isEnabled() && !controllerMode->isEnabled() && !desktopMode->isEnabled() && !gameMirroringMode->isEnabled(),"running session locks mode controls");
        Check(window.findChild<QLabel*>("modeHint")->text().contains("Disconnect"),"locked modes explain how to change them");
        status.gamePadConnected = true; apply();
        Check(sessionStatus->text() == "Connected" && sessionStatus->property("tone") == "good","connected GamePad uses the good pill");
        Check(sessionStatus->isVisible(),"connection status remains visible in the header");
        status.application.connected = true;
        status.application.name = "Example app";
        status.application.pid = 123;
        apply();
        Check(window.findChild<QLabel*>("applicationName")->text() == "Example app","application card uses a friendly name without process details");
        Check(window.findChild<QLabel*>("applicationSummary")->text().contains("connected"),"application card explains the connection");
        if (argc == 2) {
            QApplication::processEvents();
            const QString screenshot = QString::fromLocal8Bit(argv[1]);
            auto capture = [&](const QString& path) {
                QApplication::processEvents();
                Check(!QFileInfo::exists(path) && window.grab().save(path),"save companion UI screenshot");
            };
            capture(screenshot);
            tabs->setCurrentIndex(1); capture(screenshot + ".gamepads.png");
            tabs->setCurrentIndex(2);
            settingsTabs->setCurrentIndex(0); capture(screenshot + ".settings.png");
            settingsTabs->setCurrentIndex(1); capture(screenshot + ".session.png");
            settingsTabs->setCurrentIndex(2); capture(screenshot + ".support.png");
            settingsTabs->setCurrentIndex(3); capture(screenshot + ".about.png");
            settingsTabs->setCurrentIndex(0);
            const auto connectedStatus = status;
            status.application = {};
            status.mode = barista::api::SessionMode::Desktop; desktopMode->click(); apply();
            back->click(); capture(screenshot + ".connected-desktop.png");
            status.running = false; status.gamePadConnected = false; status.phase = barista::api::SessionPhase::Idle;
            status.mode.reset(); apply();
            back->click(); capture(screenshot + ".idle-desktop.png");
            gameMirroringMode->click(); capture(screenshot + ".idle-game-mirroring.png");
            screenMode->click(); capture(screenshot + ".idle.png");
            status.error = barista::api::Error{.code=barista::api::ErrorCode::Failed,.message="The Wi-Fi adapter is busy.",
                .diagnosticCode="ADAPTER_BUSY",.action="Choose another adapter or disconnect it from your network."};
            apply(); capture(screenshot + ".adapter-error.png");
            window.findChild<QPushButton*>("pathNoticeFix")->click(); capture(screenshot + ".adapter-picker.png");
            status.error.reset(); apply();
            status.busy = true; status.phase = barista::api::SessionPhase::Starting;
            status.pairingStep = barista::api::PairingStep::CreatingNetwork; apply();
            capture(screenshot + ".connecting.png");
            window.OpenPairing(); capture(screenshot + ".pairing-preparing.png");
            status.busy = false; status.running = true; status.ownedByCaller = true;
            status.pairingStep = barista::api::PairingStep::None;
            status.phase = barista::api::SessionPhase::Pairing; apply();
            capture(screenshot + ".pairing-ready.png");
            status.phase = barista::api::SessionPhase::Runtime; apply();
            back->click(); capture(screenshot + ".waiting.png");
            status = connectedStatus; apply();
            capture(screenshot + ".connected-app.png");
            Check(sessionPanel->isVisible(),"live session shows after connecting");
            back->click();
        }
        status.application = {};
        status.gamePadConnected = false;
        auto* background = window.findChild<QCheckBox*>("backgroundCheck");
        Check(background && background->isChecked(),"background enabled by default");
        window.close();
        Check(window.isMinimized() && operations == 0,"no-tray close minimizes without stopping session");
        window.ShowWindow(); Check(!window.isMinimized() && window.isVisible(),"restore background window");
        Check(periodicKeyframes->isChecked() && periodicKeyframes->isEnabled(),
            "session updates preserve the next connection's video preference");
        periodicKeyframes->click();
        Check(!periodicKeyframes->isChecked() && operations == 0,
            "changing periodic keyframes leaves the active session alone");
        background->setChecked(false);
        bool quitPrompt = false;
        QTimer::singleShot(0,[&] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                quitPrompt = dialog->text().contains("stop your GamePad"); dialog->reject();
            }
        });
        window.close();
        Check(quitPrompt && window.isVisible() && operations == 0,"cancel quit keeps session");
        quitPrompt = false;
        QTimer::singleShot(0,[&] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                quitPrompt = dialog->text().contains("stop your GamePad"); dialog->reject();
            }
        });
        quitButton->click();
        Check(quitPrompt && window.isVisible() && operations == 0,"sidebar Quit preserves confirmation and cancellation");
        status.ownedByCaller = false; apply(); Check(!stop->isEnabled(),"cannot stop another session");
        status.ownedByCaller = true; status.phase = barista::api::SessionPhase::Stopping; apply(); Check(!stop->isEnabled(),"no repeated stops");
        status.running = false; status.busy = true; apply(); Check(!start->isEnabled() && !pair->isEnabled(),"pending authorization");
        status.busy = false; status.capabilities.systemPreparation = true; apply();
        auto* prepare = window.findChild<QPushButton*>("prepareButton");
        Check(prepare->isEnabled(),"idle system can prepare");
        bool setupPrompt = false;
        QTimer::singleShot(0,[&] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                setupPrompt = dialog->text().contains("NetworkManager") && dialog->defaultButton() == dialog->button(QMessageBox::Cancel);
                dialog->reject();
            }
        });
        prepare->click(); Check(setupPrompt && operations == 0,"cancel preparation makes no privileged call");
        // Observe the stop intent without contacting the installed radio service.
        QObject::disconnect(&window,&Window::PairingStopRequested,client,&ControlClient::Stop);
        int pairingStops = 0;
        QObject::connect(&window,&Window::PairingStopRequested,[&] { ++pairingStops; });
        auto* cancelPair = window.findChild<QPushButton*>("cancelPairButton");
        Check(cancelPair,"pairing has a cancel action");
        status.phase = barista::api::SessionPhase::Idle; status.running = false; apply();
        window.OpenPairing(); cancelPair->click();
        Check(cancelPair->isHidden() && pairingStops == 0,"idle pairing instructions offer no stop");
        status.running = true; status.phase = barista::api::SessionPhase::Starting;
        status.pairingStep = barista::api::PairingStep::CreatingNetwork; apply();
        window.OpenPairing();
        Check(cancelPair->isVisible(),"owned pairing startup offers Cancel");
        cancelPair->click();
        Check(pairingStops == 1,"Cancel stops owned pairing startup");
        status.phase = barista::api::SessionPhase::Pairing;
        status.pairingStep = barista::api::PairingStep::None; apply();
        window.OpenPairing();
        auto* escape = pairDialog->findChild<QShortcut*>();
        Check(escape && escape->key() == QKeySequence(Qt::Key_Escape),"Escape is bound on the pairing panel");
        emit escape->activated();
        Check(pairingStops == 2,"Escape stops active pairing");
        status.ownedByCaller = false; apply();
        window.OpenPairing(); cancelPair->click();
        Check(pairingStops == 2,"cancel cannot stop another client's pairing");
        status.ownedByCaller = true; status.phase = barista::api::SessionPhase::Runtime; apply();
        window.OpenPairing(); cancelPair->click();
        Check(pairingStops == 2,"pairing Cancel does not stop an established session");
        status.phase = barista::api::SessionPhase::Starting; apply();
        window.OpenPairing(); cancelPair->click();
        Check(pairingStops == 2,"pairing Cancel does not stop a saved GamePad connection startup");
        status.running = false; status.phase = barista::api::SessionPhase::Idle;
        status.error.reset(); apply();
        window.ApplyAdapters({});
        tabs->setCurrentIndex(2); settingsTabs->setCurrentIndex(0);
        screenshot("qol-adapters.png");
        Check(!start->isEnabled() && !pair->isEnabled(),"removing all adapters disables connection and pairing");
        Check(interfaceCombo->currentText().contains("unavailable"),"missing selected adapter remains visible");
        window.ApplyAdapters({"wlan2"});
        Check(!start->isEnabled(),"another adapter does not silently replace the selected adapter");
        interfaceCombo->setCurrentIndex(interfaceCombo->findData("wlan2"));
        Check(start->isEnabled(),"selecting a newly attached adapter enables connection");
        window.ApplyAdapters({"wlan2","wlan2","bad/name","wlan3"});
        Check(interfaceCombo->count() == 2 && selectedName(interfaceCombo) == "wlan2",
            "refresh preserves selection and rejects invalid or duplicate adapters");
        status.running = true; status.phase = barista::api::SessionPhase::Runtime; apply();
        window.ApplyAdapters({"wlan3"});
        Check(stop->isEnabled() && selectedName(interfaceCombo) == "wlan2",
            "adapter removal preserves session cleanup and the selected interface");
        status.running = false; status.phase = barista::api::SessionPhase::Idle;
        window.ApplyAdapters({"wlan0","wlan1"});
        interfaceCombo->setCurrentIndex(interfaceCombo->findData("wlan0"));
        status.error = barista::api::Error{.code=barista::api::ErrorCode::Failed,.message="Connection failed"}; apply();
        auto* errorDetails = window.findChild<QPushButton*>("errorDetailsButton");
        auto* errorRetry = window.findChild<QPushButton*>("errorRetryButton");
        Check(errorDetails && errorRetry && errorRetry->isEnabled() && !errorRetry->isHidden(),"idle connection failure offers retry");
        tabs->setCurrentIndex(0);
        screenshot("qol-error-actions.png");
        bool retryConfirmed = false;
        const int operationsBeforeRetry = operations;
        QTimer::singleShot(0,[&] {
            for (auto* widget : QApplication::topLevelWidgets())
                if (auto* warning = qobject_cast<QMessageBox*>(widget)) {
#ifdef Q_OS_WIN
                    retryConfirmed = warning->text().contains("wlan0") &&
                        warning->informativeText().contains("disconnected USB Wi-Fi adapter") &&
                        warning->defaultButton() == warning->button(QMessageBox::Cancel);
#else
                    retryConfirmed = warning->text().contains("take over");
#endif
                    warning->reject();
                }
        });
        errorRetry->click();
        Check(retryConfirmed && operations == operationsBeforeRetry,"retry retains Wi-Fi confirmation and cancellation launches no operation");
        errorDetails->click();
        Check(tabs->currentIndex() == 2 && settingsTabs->currentIndex() == 2,"error details open Support directly");
        status.error->code = barista::api::ErrorCode::Unsupported; apply();
        Check(!errorRetry->isEnabled(),"unsupported errors require corrective action before retry");
        status.error->code = barista::api::ErrorCode::Failed;
        status.running = true; status.phase = barista::api::SessionPhase::Runtime; apply();
        Check(!errorRetry->isEnabled(),"retry cannot start another session while one is running");
        status.running = false; status.phase = barista::api::SessionPhase::Idle;
        status.error.reset(); apply();
        Check(errorDetails->isHidden() && errorRetry->isHidden(),"recovery hides error actions");
        QTemporaryDir logs;
        Check(logs.isValid(),"temporary session log directory");
        QFile sessionLog(logs.filePath("session.log"));
        Check(sessionLog.open(QIODevice::WriteOnly),"create selected session log");
        sessionLog.write("phase=runtime\nSESSION_FAILED: sanitized details\n"); sessionLog.close();
        const QString report = "Barista support report\nphase=idle\nrun_log=session.log\n";
        emit client->Diagnostics(report,logs.path(),{"maintenance.log","session.log"},"session-id");
        tabs->setCurrentIndex(2); settingsTabs->setCurrentIndex(2);
        for (auto* scroll : window.findChildren<QScrollArea*>())
            if (scroll->widget() && scroll->widget()->objectName() == "supportPanel")
                scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        screenshot("qol-support-export.png");
        Check(window.findChild<QComboBox*>("supportLogFiles")->currentText() == "session.log",
            "diagnostics prefer the report's relevant session log over maintenance");
        copyDiagnostics->click();
        Check(QApplication::clipboard()->text().contains("phase=idle") &&
            QApplication::clipboard()->text().contains("SESSION_FAILED: sanitized details") &&
            QApplication::clipboard()->text().contains("selected session"),"copy includes report and clearly separated selected log");
        window.findChild<QCheckBox*>("includeSessionLog")->setChecked(false);
        copyDiagnostics->click();
        Check(QApplication::clipboard()->text() == report,"report-only export remains available");
        QString exportError;
        Check(barista::BuildSupportExport(report,logs.path(),"../private.log",exportError).isEmpty() &&
            !exportError.isEmpty(),"export rejects path traversal");
#ifdef __unix__
        Check(QFile::link(sessionLog.fileName(),logs.filePath("linked.log")),"create log symlink");
        Check(barista::BuildSupportExport(report,logs.path(),"linked.log",exportError).isEmpty() &&
            !exportError.isEmpty(),"export does not follow log symlinks");
#endif
        Check(sessionLog.open(QIODevice::WriteOnly | QIODevice::Append),"append oversized log");
        sessionLog.write(QByteArray(1024 * 1024,'x')); sessionLog.close();
        const QString boundedExport = barista::BuildSupportExport(report,logs.path(),"session.log",exportError);
        Check(exportError.isEmpty() && boundedExport.contains("Log truncated to 1 MiB"),"export bounds large logs and explicitly reports truncation");
        window.findChild<QCheckBox*>("includeSessionLog")->setChecked(true);
        QApplication::clipboard()->setText("previous clipboard");
        sessionLog.remove(); copyDiagnostics->click();
        Check(QApplication::clipboard()->text() == "previous clipboard","missing session log cannot silently replace clipboard with incomplete report");
        status.serviceVersion = "9.9.999"; apply();
#ifdef Q_OS_WIN
        Check(start->isEnabled() && pair->isEnabled(), "independent guest package version allows compatible Windows sessions");
        status.apiVersion = barista::api::ApiVersion + 1; apply();
#endif
        Check(!start->isEnabled() && !pair->isEnabled(),"software mismatch blocks new sessions");
        Check(window.findChild<QLabel*>("updateStatus")->text().contains("Restart Barista"),"software mismatch explains required restart");
        tabs->setCurrentIndex(0);
        window.OpenPairing();
        Check(tabs->currentIndex() == 0,"software mismatch blocks opening pairing");
        status.running = true; status.phase = barista::api::SessionPhase::Runtime; apply();
        Check(stop->isEnabled(),"software mismatch still allows owned session cleanup");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
