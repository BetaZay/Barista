#include "idle_screen.h"
#include <barista/barista.h>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication app(argc,argv);
    const auto screen = barista::IdleScreen();
    if (screen.size() != QSize(864,480) || screen.pixelColor(0,0) != QColor(24,24,24)) return 1;
    int logoPixels = 0;
    for (int y=0; y<screen.height(); ++y)
        for (int x=0; x<screen.width(); ++x)
            if (screen.pixelColor(x,y) != QColor(24,24,24)) ++logoPixels;
    if (logoPixels < 1000 || logoPixels > 320*320) return 1;
    QTemporaryDir directory;
    if (!directory.isValid()) return 1;
    QString error;
    const auto path = directory.filePath("idle.i420");
    if (!barista::WriteIdleScreen(path,error)) { std::cerr << error.toStdString(); return 1; }
    QFile raw(path);
    if (!raw.open(QIODevice::ReadOnly) || raw.size() != BARISTA_I420_BYTES) return 1;
    const auto i420 = raw.readAll();
    if (i420.size() != BARISTA_I420_BYTES) return 1;
    // Compare the complete luma plane to the source and both chroma planes
    // at the neutral corner, independently of the converter under test.
    const int plane = screen.width() * screen.height();
    if (uint8_t(i420[plane]) != 128 || uint8_t(i420[plane + plane / 4]) != 128) return 1;
    for (int y = 0; y < screen.height(); ++y)
        for (int x = 0; x < screen.width(); ++x)
        {
            const auto pixel = screen.pixelColor(x, y);
            const int luma = (66 * pixel.red() + 129 * pixel.green() + 25 * pixel.blue() + 128) / 256 + 16;
            if (uint8_t(i420[y * screen.width() + x]) != luma) return 1;
        }
    if (barista::WriteIdleScreen(directory.filePath("missing/idle.i420"),error)) return 1;
    // Optional test artifact; never replace an existing image.
    if (argc == 2 && (QFileInfo::exists(argv[1]) || !screen.save(QString::fromLocal8Bit(argv[1])))) return 1;
    return 0;
}
