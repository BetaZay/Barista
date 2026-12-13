#include <barista/barista.hpp>
#include <vector>

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>



namespace
{
constexpr unsigned Width = 864, Height = 480, FrameBytes = BARISTA_I420_BYTES;
std::vector<uint8_t> convert(const std::vector<uint8_t>& rgb, unsigned width, unsigned height)
{
    std::vector<uint8_t> out(FrameBytes);
    if (barista::GamePad::ConvertI420({BARISTA_RGB24, width, height, rgb.data(), rgb.size(), 0},
                                     out.data(), out.size()) != BARISTA_OK)
        throw std::runtime_error("RGB conversion");
    return out;
}
using Rgb = std::array<uint8_t, 3>;
constexpr std::array<Rgb, 4> colors{{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}}};
constexpr std::array<uint8_t, 4> luma{82, 144, 41, 235};

std::vector<uint8_t> stripedFrame(size_t width, size_t height)
{
    std::vector<uint8_t> rgb(width * height * 3);
    for (size_t y = 0; y < height; ++y)
        for (size_t x = 0; x < width; ++x)
        {
            const auto& color = colors[(x + y / 2) % colors.size()];
            std::copy(color.begin(), color.end(), rgb.begin() + (y * width + x) * 3);
        }
    return rgb;
}
}

int main()
try
{
    constexpr size_t visibleWidth = 854;
    constexpr size_t yBytes = Width * Height;
    auto native = convert(stripedFrame(visibleWidth, Height), visibleWidth, Height);
    if (native.size() != FrameBytes) throw std::runtime_error("native frame size");
    for (size_t y = 0; y < Height; ++y)
        for (size_t x = 0; x < Width; ++x)
        {
            const size_t sourceX = std::min(x, visibleWidth - 1);
            if (native[y * Width + x] != luma[(sourceX + y / 2) % colors.size()])
                throw std::runtime_error("native luma column or right padding changed");
        }
    // The final visible pair is red/green. The hidden pairs extend the green edge.
    constexpr size_t lastVisiblePair = visibleWidth / 2 - 1;
    if (native[yBytes + lastVisiblePair] != 72 || native[yBytes * 5 / 4 + lastVisiblePair] != 137)
        throw std::runtime_error("last visible chroma pair");
    for (size_t x = visibleWidth / 2; x < Width / 2; ++x)
        if (native[yBytes + x] != 54 || native[yBytes * 5 / 4 + x] != 34)
            throw std::runtime_error("right chroma padding");

    // A caller supplying the full coded surface owns its padding.
    const auto coded = convert(stripedFrame(Width, Height), Width, Height);
    if (coded.size() != FrameBytes) throw std::runtime_error("coded frame size");
    for (size_t x = visibleWidth; x < Width; ++x)
        if (coded[x] != luma[x % colors.size()]) throw std::runtime_error("caller's coded columns changed");
    if (coded[yBytes + visibleWidth / 2] != 184 || coded[yBytes * 5 / 4 + visibleWidth / 2] != 119)
        throw std::runtime_error("caller's coded chroma changed");
    // Other input sizes retain nearest-neighbor scaling to the full coded width.
    const auto scaled = convert(stripedFrame(visibleWidth, 1), visibleWidth, 1);
    if (scaled.size() != FrameBytes) throw std::runtime_error("scaled frame size");
    for (size_t x = 0; x < Width; ++x)
        if (scaled[x] != luma[(x * visibleWidth / Width) % colors.size()])
            throw std::runtime_error("non-native scaling changed");
}
catch (const std::exception& error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
