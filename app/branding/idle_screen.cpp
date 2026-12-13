#include "idle_screen.h"
#include <barista/barista.h>
#include <QPainter>
#include <QSaveFile>
#include <vector>

namespace barista {
QImage IdleScreen()
{
    const QImage logo(":/barista/barista-logo.png");
    if (logo.isNull()) return {};
    QImage screen(864, 480, QImage::Format_RGB888);
    screen.fill(QColor(24,24,24));
    const auto scaled = logo.scaled(320,320,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    QPainter painter(&screen);
    painter.drawImage((screen.width()-scaled.width())/2,(screen.height()-scaled.height())/2,scaled);
    return screen;
}
bool WriteIdleScreen(const QString& path, QString& error)
{
    const auto screen = IdleScreen();
    if (screen.isNull()) { error = "The embedded Barista logo could not be loaded"; return false; }
    const barista_video_frame frame{BARISTA_RGB24, uint32_t(screen.width()), uint32_t(screen.height()),
        screen.constBits(), size_t(screen.sizeInBytes()), size_t(screen.bytesPerLine())};
    std::vector<uint8_t> i420(BARISTA_I420_BYTES);
    if (barista_convert_i420(&frame, i420.data(), i420.size()) != BARISTA_OK)
    {
        error = "Could not prepare the Barista idle screen";
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(i420.data()), i420.size()) != qint64(i420.size()) || !file.commit())
    { error = "Could not save the Barista idle screen: " + file.errorString(); return false; }
    return true;
}
}
