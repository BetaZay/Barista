#include "api/app_hook.h"
#include <algorithm>

namespace barista::api
{
std::vector<uint8_t> AppHook::rgb_to_i420(std::span<const uint8_t> rgb, unsigned width, unsigned height)
{
    if (!width || !height || width > 8192 || height > 8192 || rgb.size() != size_t(width) * height * 3) return {};
    std::vector<uint8_t> out(FrameBytes, 128);
    // RGB full range -> BT.601 limited-range I420, scale to the fixed DRC surface.
    for (size_t y = 0; y < Height; y += 2)
        for (size_t x = 0; x < Width; x += 2)
        {
            int rsum = 0, gsum = 0, bsum = 0;
            for (size_t dy = 0; dy < 2; ++dy)
                for (size_t dx = 0; dx < 2; ++dx)
                {
                    size_t offset = (((y + dy) * height / Height) * width + (x + dx) * width / Width) * 3;
                    int r = rgb[offset], g = rgb[offset + 1], b = rgb[offset + 2];
                    out[(y + dy) * Width + x + dx] = std::clamp(((66*r + 129*g + 25*b + 128) >> 8) + 16, 16, 235);
                    rsum += r; gsum += g; bsum += b;
                }
            const int r = rsum / 4, g = gsum / 4, b = bsum / 4;
            size_t chroma = (y / 2) * (Width / 2) + x / 2;
            out[Width * Height + chroma] = std::clamp(((-38*r - 74*g + 112*b + 128) >> 8) + 128, 16, 240);
            out[Width * Height * 5 / 4 + chroma] = std::clamp(((112*r - 94*g - 18*b + 128) >> 8) + 128, 16, 240);
        }
    return out;
}
}
