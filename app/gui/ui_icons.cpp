#include "ui_icons.h"
#include <QIconEngine>
#include <QPainter>
#include <QSvgRenderer>
#include <array>

namespace
{
const char* SymbolPath(UiSymbol symbol)
{
    switch (symbol)
    {
    case UiSymbol::Computer: return R"(<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>)";
    case UiSymbol::Wifi: return R"(<path d="M5 12.5a10 10 0 0 1 14 0M8.5 16a5 5 0 0 1 7 0"/><circle cx="12" cy="19.5" r="1"/>)";
    case UiSymbol::GamePad: return R"(<rect x="2" y="6" width="20" height="12" rx="3"/><rect x="7" y="8.5" width="10" height="7" rx="1"/>)";
    case UiSymbol::Controller: return R"(<rect x="2" y="6" width="20" height="12" rx="3"/><path d="M6 12h4M8 10v4"/><circle cx="16" cy="11" r="1"/><circle cx="18" cy="13" r="1"/>)";
    case UiSymbol::Desktop: return R"(<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4M7 8h5M7 11h3"/>)";
    case UiSymbol::Game: return R"(<path d="M3 17l5-7 4 5 3-3 6 5"/><circle cx="16" cy="7" r="2"/>)";
    case UiSymbol::ChevronRight: return R"(<path d="m9 6 6 6-6 6"/>)";
    case UiSymbol::ChevronDown: return R"(<path d="m6 9 6 6 6-6"/>)";
    case UiSymbol::Power: return R"(<path d="M12 3v8"/><path d="M6.4 6.6a8 8 0 1 0 11.2 0"/>)";
    case UiSymbol::Plus: return R"(<path d="M12 5v14M5 12h14"/>)";
    case UiSymbol::Refresh: return R"(<path d="M20 11a8 8 0 0 0-14.3-4.9L4 8"/><path d="M4 4v4h4"/><path d="M4 13a8 8 0 0 0 14.3 4.9L20 16"/><path d="M20 20v-4h-4"/>)";
    case UiSymbol::Copy: return R"(<rect x="8" y="8" width="12" height="12" rx="2"/><path d="M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2"/>)";
    case UiSymbol::Keyboard: return R"(<rect x="2" y="6" width="20" height="12" rx="2"/><path d="M6 10h0M10 10h0M14 10h0M18 10h0M7 14h10"/>)";
    case UiSymbol::Home: return R"(<path d="M4 11 12 4l8 7v8a1 1 0 0 1-1 1h-4v-5h-6v5H5a1 1 0 0 1-1-1z"/>)";
    case UiSymbol::GamePads: return R"(<rect x="3" y="3" width="7" height="7" rx="1.5"/><rect x="14" y="3" width="7" height="7" rx="1.5"/><rect x="3" y="14" width="7" height="7" rx="1.5"/><path d="M17.5 14v7M14 17.5h7"/>)";
    case UiSymbol::Settings: return R"(<path d="M4 7h10M18 7h2M4 17h2M10 17h10"/><circle cx="16" cy="7" r="2"/><circle cx="8" cy="17" r="2"/>)";
    case UiSymbol::Check: return R"(<path d="m5 12.5 4.5 4.5L19 7.5"/>)";
    case UiSymbol::Alert: return R"(<path d="M12 4 2.8 19.5a1 1 0 0 0 .9 1.5h16.6a1 1 0 0 0 .9-1.5z"/><path d="M12 10v4.5M12 17.5v.5"/>)";
    }
    return "";
}

QByteArray SymbolSvg(UiSymbol symbol, const QColor& color)
{
    return QString(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="%1" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">%2</svg>)")
        .arg(color.name(), QString::fromLatin1(SymbolPath(symbol))).toUtf8();
}

QPixmap RenderSvg(const QByteArray& svg, int size, qreal ratio)
{
    QPixmap image(QSize(size, size) * ratio);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QSvgRenderer renderer(svg);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter, QRectF(0, 0, size, size));
    return image;
}

class UiIconEngine final : public QIconEngine
{
public:
    UiIconEngine(UiSymbol symbol, QColor color) : m_symbol(symbol), m_color(color) {}
    QIconEngine* clone() const override { return new UiIconEngine(m_symbol, m_color); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap image(size);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        paint(&painter, QRect(QPoint(), size), mode, state);
        return image;
    }
    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        if (rect.isEmpty()) return;
        QColor color = m_color;
        if (mode == QIcon::Disabled) color.setAlphaF(0.4);
        const int side = std::min(rect.width(), rect.height());
        const qreal ratio = painter->device()->devicePixelRatioF();
        const QPixmap image = RenderSvg(SymbolSvg(m_symbol, color), side, ratio);
        painter->drawPixmap(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2, image);
    }

private:
    UiSymbol m_symbol;
    QColor m_color;
};
}

QIcon UiIcon(UiSymbol symbol, const QColor& color)
{
    return QIcon(new UiIconEngine(symbol, color));
}

QPixmap UiPixmap(UiSymbol symbol, const QColor& color, int size, qreal devicePixelRatio)
{
    return RenderSvg(SymbolSvg(symbol, color), size, devicePixelRatio);
}

QPixmap PairSymbolPixmap(int symbol, const QColor& color, int size, qreal devicePixelRatio)
{
    static constexpr std::array shapes{
        R"(<path d="M12 2s-8 7-8 12a4 4 0 0 0 7 2.6L10 22h4l-1-5.4A4 4 0 0 0 20 14c0-5-8-12-8-12z"/>)",
        R"(<path d="M12 21s-7-4.5-9.5-9A5 5 0 0 1 12 6a5 5 0 0 1 9.5 6c-2.5 4.5-9.5 9-9.5 9z"/>)",
        R"(<path d="M12 2l8 10-8 10-8-10z"/>)",
        R"(<circle cx="12" cy="7" r="4"/><circle cx="7" cy="14" r="4"/><circle cx="17" cy="14" r="4"/><path d="M11 14h2l1 8h-4z"/>)",
    };
    const QByteArray svg = QString(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="%1">%2</svg>)")
        .arg(color.name(), QString::fromLatin1(shapes.at(static_cast<size_t>(std::clamp(symbol, 0, 3))))).toUtf8();
    return RenderSvg(svg, size, devicePixelRatio);
}
