#include "desktop_streamer.h"
#include "api/controller_input.h"
#include <barista/engine.hpp>
#include "x11_capture.h"
#include <QApplication>
#include <QWidget>
#include <QScreen>
#include <QTemporaryDir>
#include <QEventLoop>
#include <QTimer>
#include <QCursor>
#include <xcb/xcb.h>
#include <cstdlib>
#include <iostream>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (QGuiApplication::platformName() != "xcb")
        return 1;
    QWidget window;
    window.setWindowTitle("Barista X11 capture fixture");
    window.setStyleSheet("background-color: rgb(200, 40, 90)");
    window.setGeometry(50, 50, 640, 360);
    window.show();
    QEventLoop exposed;
    QTimer::singleShot(200, &exposed, &QEventLoop::quit);
    exposed.exec();
    QGuiApplication::sync();
    QCursor::setPos(5, 5);
    // Provide the EWMH application list normally owned by an X11 window manager.
    auto* connection = xcb_connect(nullptr, nullptr);
    const auto root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;
    auto* atom = xcb_intern_atom_reply(
        connection, xcb_intern_atom(connection, false, 16, "_NET_CLIENT_LIST"), nullptr);
    const quint32 id = window.winId();
    xcb_change_property(connection, XCB_PROP_MODE_REPLACE, root, atom->atom, XCB_ATOM_WINDOW, 32, 1,
                        &id);
    std::free(atom);
    // Complete the property update before another connection reads the list.
    std::free(xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr));
    xcb_disconnect(connection);
    X11Capture native;
    bool listed = false;
    for (const auto& source : native.Windows())
        listed |= source.id == window.winId() && source.title == window.windowTitle();
    if (!listed)
    {
        std::cerr << "X11 application was not listed\n";
        return 2;
    }
    window.setCursor(Qt::CrossCursor);
    QCursor::setPos(220, 140);
    QApplication::processEvents();
    QString cursorError;
    const auto cursorFrame =
        native.Grab(QGuiApplication::primaryScreen(), quint32(window.winId()), cursorError);
    bool cursorVisible = false;
    if (!cursorFrame.isNull())
        for (int y = 80; y < 105; ++y)
            for (int x = 160; x < 185; ++x)
                cursorVisible |= cursorFrame.pixelColor(x, y) != QColor(200, 40, 90);
    if (!cursorError.isEmpty() || !cursorVisible)
    {
        std::cerr << "X11 cursor missing\n";
        return 8;
    }
    QCursor::setPos(5, 5);

    QTemporaryDir temporary;
    barista::Engine server;
    std::string error;
    const auto endpoint = temporary.path() + "/media.sock";
    if (!server.start(endpoint.toStdString(), error))
    {
        std::cerr << error;
        return 3;
    }
    DesktopStreamer streamer;
    bool inputReceived = false, released = false, desktopControls = true;
    QObject::connect(&streamer, &DesktopStreamer::Input,
                     [&](const QByteArray& report)
                     {
                         const std::span bytes(reinterpret_cast<const uint8_t*>(report.constData()), size_t(report.size()));
                         barista::GamePadMotion motion;
                         if (desktopControls && bytes.size() == 128 && bytes[2] == 0x80)
                             inputReceived = true;
                         if (!desktopControls && bytes.size() == barista::api::MotionInputBytes &&
                             bytes[2] == 0x80 && barista::api::DecodeControllerInput(bytes, motion) &&
                             motion.accelerationG[0] == -0.25f && motion.angularVelocityDegreesPerSecond[1] == 42.0f)
                             inputReceived = true;
                         if (report.isEmpty() && inputReceived)
                             released = true;
                     });
    QObject::connect(&streamer, &DesktopStreamer::Status,
                     [](const QString& status) { std::cout << status.toStdString() << '\n'; });
    QVariant selected;
    selected = QVariant::fromValue(quint32(window.winId()));
    if (!selected.isValid())
        return 4;
    // Test RGB capture through libbarista to the engine for both sources.
    for (int trial = 0; trial < 4; ++trial)
    {
        const bool application = trial % 2;
        desktopControls = trial < 2;
        inputReceived = released = false;
        int gamingFrames = 0;
        bool passed = false, keyboardRequested = false, keyboardTextReceived = false;
        int lastCenter = -1, lastLeft = -1;
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&streamer, &DesktopStreamer::Text, &poll, [&](const QString& text) {
            keyboardTextReceived = text == "Hello!";
        });
        std::vector<uint8_t> frame(BARISTA_I420_BYTES);
        std::array<uint8_t, 128> input{};
        input[2] = 0x80;
        QObject::connect(&poll, &QTimer::timeout,
                         [&]
                         {
                             barista::GamePadMotion motion;
                             motion.accelerationG[0] = -0.25f;
                             motion.angularVelocityDegreesPerSecond[1] = 42.0f;
                             server.submit_input(input, motion);
                             bool active = false;
                             if (!server.read_video(frame, active) || !active)
                                 return;
                             // Rec.601 luma for the fixture color is approximately 96.
                             const int center = frame[240 * 864 + 427];
                             const int left = frame[240 * 864 + 20];
                             lastCenter = center;
                             lastLeft = left;
                             if (center < 93 || center > 99 || !inputReceived)
                                 return;
                             if (application ? (left < 93 || left > 99) : left > 20)
                                 return;
                             if (!desktopControls)
                             {
                                 streamer.ShowKeyboard();
                                 input[80] = 0x40; // R3 must remain a controller button.
                                 barista::api::KeyboardCommand unexpected;
                                 if (streamer.KeyboardAvailable() || server.read_keyboard_command(unexpected))
                                 {
                                     loop.quit();
                                     return;
                                 }
                                 if (++gamingFrames < 10) return;
                                 passed = true;
                                 loop.quit();
                                 return;
                             }
                             if (!keyboardRequested)
                             {
                                 keyboardRequested = true;
                                 if (application) input[80] = 0x40; // R3 shortcut.
                                 else streamer.ShowKeyboard();    // GUI button path.
                             }
                             barista::api::KeyboardCommand command;
                             if (server.read_keyboard_command(command))
                             {
                                 if (command.cancel || command.request.title != "Type into desktop" ||
                                     command.request.maxCharacters != 1024)
                                     return;
                                 server.submit_keyboard_result({command.request.id,
                                     barista::api::KeyboardOutcome::Submitted, "Hello!"}, command.connectionRevision);
                             }
                             if (!keyboardTextReceived) return;
                             passed = true;
                             loop.quit();
                         });
        QTimer::singleShot(8000, &loop, &QEventLoop::quit);
        streamer.Start(endpoint, QGuiApplication::primaryScreen(),
                       application ? selected : QVariant{}, desktopControls);
        poll.start(10);
        loop.exec();
        streamer.Stop();
        if (!passed)
        {
            std::cerr << (application ? "Window" : "Monitor")
                      << " stream failed: center=" << lastCenter << " left=" << lastLeft
                      << " input=" << inputReceived << '\n';
            return 5;
        }
    }
    if (!released)
    {
        std::cerr << "Desktop input was not released on stop\n";
        return 6;
    }
    // Radio loss must release desktop input without closing capture or the SDK session.
    // Returning input resumes through the same capture object and connection.
    desktopControls = true;
    inputReceived = released = false;
    int reconnectStage = 0;
    bool reconnectPassed = false;
    QEventLoop reconnect;
    QTimer reconnectPoll;
    std::array<uint8_t, 128> held{}; held[2] = 0x80;
    std::vector<uint8_t> reconnectFrame(BARISTA_I420_BYTES);
    QObject::connect(&reconnectPoll, &QTimer::timeout, [&] {
        server.submit_input(held);
        bool active = false;
        if (!server.read_video(reconnectFrame, active) || !active) return;
        if (reconnectStage == 0 && inputReceived)
        {
            streamer.SetGamePadConnected(false);
            reconnectStage = 1;
        }
        else if (reconnectStage == 1 && released)
        {
            if (!streamer.Requested() || !server.connected()) { reconnect.quit(); return; }
            inputReceived = false;
            streamer.SetGamePadConnected(true);
            reconnectStage = 2;
        }
        else if (reconnectStage == 2 && inputReceived)
        {
            reconnectPassed = streamer.Requested() && server.connected();
            reconnect.quit();
        }
    });
    streamer.Start(endpoint, QGuiApplication::primaryScreen(), {}, true);
    reconnectPoll.start(10);
    QTimer::singleShot(5000, &reconnect, &QEventLoop::quit);
    reconnect.exec();
    streamer.Stop();
    if (!reconnectPassed) { std::cerr << "Capture/input did not survive radio interruption\n"; return 9; }
    QString captureError;
    window.hide();
    QApplication::processEvents();
    // The capture connection is independent of Qt's connection. Wait until
    // the X server has processed Qt's unmap before checking window state.
    QGuiApplication::sync();
    if (!native.Grab(QGuiApplication::primaryScreen(), quint32(window.winId()), captureError)
             .isNull() ||
        captureError.isEmpty())
    {
        std::cerr << "Hidden X11 window was captured or returned no error\n";
        return 7;
    }
    std::cout << "X11 monitor/window streams, input bridge, release and unavailable-window checks "
                 "passed\n";
    return 0;
}
