#include "desktop_streamer.h"
#include "desktop_backend.h"
#ifdef BARISTA_DESKTOP_CLIENT
#include "api/controller_input.h"
#endif
#include <QGuiApplication>
#include <QPainter>
#ifdef BARISTA_QT_CAPTURE
#include <QVideoFrame>
#endif
#ifdef BARISTA_PORTAL_CAPTURE
#include "portal_capture.h"
#endif
#ifdef BARISTA_X11_CAPTURE
#include "x11_capture.h"
#endif
DesktopStreamer::DesktopStreamer(QObject* parent) : QObject(parent)
{
#ifdef BARISTA_QT_CAPTURE
    m_session.setScreenCapture(&m_screen);
    m_session.setWindowCapture(&m_window);
    m_session.setVideoSink(&m_sink);
    connect(&m_sink, &QVideoSink::videoFrameChanged, this,
            [this](const QVideoFrame& frame) { Receive(frame.toImage()); });
    auto failed = [this](const QString& text)
    {
        Stop();
        emit Status("Sharing stopped: " + text);
    };
    connect(&m_screen, &QScreenCapture::errorOccurred, this,
            [failed](auto, const QString& text) { failed(text); });
    connect(&m_window, &QWindowCapture::errorOccurred, this,
            [failed](auto, const QString& text) { failed(text); });
#else
    auto failed = [this](const QString& text)
    {
        Stop();
        emit Status("Sharing stopped: " + text);
    };
#endif
#ifdef BARISTA_PORTAL_CAPTURE
    m_portal = new PortalCapture(this);
    connect(m_portal, &PortalCapture::Frame, this, &DesktopStreamer::Receive);
    connect(m_portal, &PortalCapture::Error, this, failed);
#endif
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(16);
    connect(&m_timer, &QTimer::timeout, this, &DesktopStreamer::Tick);
}
DesktopStreamer::~DesktopStreamer()
{
    Stop();
}
QImage DesktopStreamer::Letterbox(const QImage& image)
{
    if (image.isNull())
        return {};
    QImage output(864, 480, QImage::Format_RGB888);
    output.fill(Qt::black);
    const auto scaled = image.scaled(854, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&output);
    painter.drawImage((854 - scaled.width()) / 2, (480 - scaled.height()) / 2, scaled);
    return output;
}
void DesktopStreamer::Start(const QString& endpoint, QScreen* screen, const QVariant& window, bool desktopControls)
{
    Stop();
    if (endpoint.isEmpty())
    {
        emit Status("Start a desktop session before sharing.");
        return;
    }
#ifdef BARISTA_DESKTOP_CLIENT
    const auto status = m_pad.Open(endpoint.toUtf8().constData());
    if (status != BARISTA_OK)
    {
        emit Status(QString::fromUtf8(barista_status_string(status)));
        return;
    }
    m_pad.SetActive(false);
#else
    emit Status("Desktop sharing requires libbarista on Linux or Windows.");
    return;
#endif
    m_desktopControls = desktopControls;
    m_requested = true;
    m_captureClock.start();
    m_timer.start();
    emit Status("Choose a monitor or application to share.");
#ifdef BARISTA_PORTAL_CAPTURE
    if (DesktopUsesPortal(QGuiApplication::platformName(),
                          qEnvironmentVariable("XDG_SESSION_TYPE")))
    {
        m_portal->Start(m_desktopControls && m_touchMouse, screen ? screen->name() : QString(),
                       screen ? screen->geometry() : QRect());
        return;
    }
#endif
#ifdef BARISTA_X11_CAPTURE
    if (QGuiApplication::platformName() == "xcb")
    {
        m_x11Screen = screen ? screen : QGuiApplication::primaryScreen();
        m_windowId = window.toUInt();
        m_x11 = std::make_unique<X11Capture>();
        return;
    }
#endif
#ifdef BARISTA_QT_CAPTURE
    const auto captureWindow = window.value<QCapturableWindow>();
    if (captureWindow.isValid())
    {
        m_window.setWindow(captureWindow);
        m_window.start();
    }
    else
    {
        m_screen.setScreen(screen);
        m_screen.start();
    }
#else
    Q_UNUSED(window);
    m_screen = screen ? screen : QGuiApplication::primaryScreen();
#endif
}
void DesktopStreamer::Receive(const QImage& image)
{
    if (!m_requested || image.isNull())
        return;
    // Bound expensive scaling/conversion even on high-refresh-rate displays.
    if (m_lastFrame >= 0 && m_captureClock.elapsed() - m_lastFrame < 15)
        return;
    m_frame = Letterbox(image);
    if (m_frame.isNull()) return;
    const auto contentSize = image.size().scaled(854, 480, Qt::KeepAspectRatio);
    const QRect content((854 - contentSize.width()) / 2, (480 - contentSize.height()) / 2,
                        contentSize.width(), contentSize.height());
    if (content != m_content)
    {
        ReleaseTouchPointer();
        m_content = content;
    }
    if (m_lastFrame < 0)
    {
        emit Status("Desktop sharing active.");
        StartAudio();
    }
    m_lastFrame = m_captureClock.elapsed();
}
bool DesktopStreamer::KeyboardAvailable() const
{
#ifdef BARISTA_DESKTOP_CLIENT
    return m_requested && m_desktopControls && m_gamePadConnected && m_pad.Connected() &&
           !m_frame.isNull() && !m_keyboardId;
#else
    return false;
#endif
}
void DesktopStreamer::ShowKeyboard()
{
#ifdef BARISTA_DESKTOP_CLIENT
    if (!KeyboardAvailable()) return;
    const auto id = m_nextKeyboardId++;
    if (m_nextKeyboardId == 0) m_nextKeyboardId = 1;
    if (m_pad.RequestKeyboard(id, "Type into desktop", "", 1024) == BARISTA_OK)
    {
        m_keyboardId = id;
        ReleaseTouchPointer();
    }
#endif
}
void DesktopStreamer::SetTouchMouse(bool enabled)
{
    m_touchMouse = enabled;
    if (!enabled) ReleaseTouchPointer();
}
void DesktopStreamer::ReleaseTouchPointer()
{
    m_touchMapper.Reset();
#ifdef BARISTA_PORTAL_CAPTURE
    if (m_portal) m_portal->TouchPointer(false);
#endif
}
void DesktopStreamer::SetSystemAudio(bool enabled)
{
    m_systemAudio = enabled;
    m_audio.Stop();
    m_audioAttempted = false;
    m_audioHasFrames = false;
    if (m_requested && !m_frame.isNull())
    {
        emit Status("Desktop sharing active.");
        StartAudio();
    }
}
void DesktopStreamer::SetGamePadConnected(bool connected)
{
    if (m_gamePadConnected == connected) return;
    // Drop samples captured between the previous tick and the connection change.
    m_audio.Take(false);
    m_audioHasFrames = false;
    m_gamePadConnected = connected;
#ifdef BARISTA_DESKTOP_CLIENT
    if (!connected && m_keyboardId)
    {
        m_pad.CancelKeyboard(m_keyboardId);
        m_keyboardId = 0;
    }
#endif
}
void DesktopStreamer::StartAudio()
{
    if (!m_systemAudio || m_audioAttempted) return;
    m_audioAttempted = true;
    std::string error;
    if (m_audio.Start(error))
        emit Status("Desktop sharing active. Waiting for system audio.");
    else
        emit Status("System audio unavailable. " + QString::fromStdString(error));
}
void DesktopStreamer::Tick()
{
#ifdef BARISTA_DESKTOP_CLIENT
    if (!m_requested)
        return;
#ifdef BARISTA_X11_CAPTURE
    if (m_x11)
    {
        if (!m_x11Screen)
        {
            Stop();
            emit Status("The selected monitor is no longer available.");
            return;
        }
        QString error;
        auto frame = m_x11->Grab(m_x11Screen, m_windowId, error);
        if (!error.isEmpty())
        {
            Stop();
            emit Status(error);
            return;
        }
        Receive(frame);
    }
#endif
#if !defined(BARISTA_QT_CAPTURE) && !defined(BARISTA_X11_CAPTURE)
    if (m_screen)
        Receive(m_screen->grabWindow(0).toImage());
#endif
    const bool active = m_pad.Connected() && !m_frame.isNull();
    m_pad.SetActive(active);
    if (active)
        m_pad.SubmitVideo({BARISTA_RGB24, 864, 480, m_frame.constBits(),
                           size_t(m_frame.sizeInBytes()), size_t(m_frame.bytesPerLine())});
    const auto audio = m_audio.Take(active && m_gamePadConnected);
    if (!audio.empty() && m_pad.SubmitAudio(audio.data(), audio.size() / 2) >= BARISTA_OK)
    {
        if (!m_audioHasFrames)
        {
            m_audioHasFrames = true;
            emit Status("Desktop sharing active with system audio.");
        }
    }
    const auto audioError = m_audio.Error();
    if (!audioError.empty())
    {
        m_audio.Stop();
        emit Status("System audio unavailable. " + QString::fromStdString(audioError));
    }
    barista_input input{};
    if (active && m_gamePadConnected && m_pad.ReadInput(input) == BARISTA_OK)
    {
        const auto buttons = input.buttons;
        if (m_desktopControls && ((buttons & ~m_previousButtons) & 0x400000)) ShowKeyboard(); // Right stick click.
        m_previousButtons = buttons;
#ifdef BARISTA_PORTAL_CAPTURE
        if (m_portal && m_touchMouse && m_desktopControls)
        {
            const auto touch = m_touchMapper.Map(m_keyboardId ? barista::TouchContact{} : barista::DecodeTouch(input.raw),
                m_content.x(), m_content.y(), m_content.width(), m_content.height());
            m_portal->TouchPointer(touch.pressed, touch.x, touch.y);
        }
#endif
        if (m_desktopControls)
            emit Input(QByteArray(reinterpret_cast<const char*>(input.raw), sizeof(input.raw)));
        else
        {
            const auto bytes = barista::api::EncodeControllerInput(input);
            emit Input(QByteArray(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        }
    }
    else
    {
        m_previousButtons = 0;
        ReleaseTouchPointer();
        emit Input({}); // Release held mouse/keyboard state when pad/bridge disconnects.
    }
    if (!m_pad.Connected()) m_keyboardId = 0;
    barista_keyboard_result result{};
    while (m_pad.PollKeyboard(result) == BARISTA_OK)
        if (result.id == m_keyboardId)
        {
            m_keyboardId = 0;
            if (result.outcome == BARISTA_KEYBOARD_SUBMITTED)
                emit Text(QString::fromUtf8(result.text));
        }
#endif
}
void DesktopStreamer::Stop()
{
    m_requested = false;
    m_touchMapper.Reset();
    m_content = {};
    m_audio.Stop();
    m_audioAttempted = false;
    m_audioHasFrames = false;
    m_previousButtons = m_keyboardId = 0;
    m_timer.stop();
#ifdef BARISTA_QT_CAPTURE
    m_screen.stop();
    m_window.stop();
#else
    m_screen.clear();
#endif
#ifdef BARISTA_X11_CAPTURE
    m_x11.reset();
    m_x11Screen.clear();
    m_windowId = 0;
#endif
#ifdef BARISTA_PORTAL_CAPTURE
    if (m_portal)
        m_portal->Stop();
#endif
#ifdef BARISTA_DESKTOP_CLIENT
    m_pad.Close();
#endif
    m_frame = {};
    m_lastFrame = -1;
    emit Input({});
}
