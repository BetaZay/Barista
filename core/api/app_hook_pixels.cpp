#include "api/app_hook.h"
#include <algorithm>
#include <array>

namespace barista::api
{
std::vector<uint8_t> AppHook::rgb_to_i420(std::span<const uint8_t> rgb, unsigned width, unsigned height)
{
    if (!width || !height || width > 8192 || height > 8192 || rgb.size() != size_t(width) * height * 3) return {};
    std::array<unsigned, Width> sourceX;
    if (width == 854 && height == Height)
    {
        // The GamePad displays 854 columns. Extend the right edge into its coded padding.
        for (unsigned x = 0; x < Width; ++x) sourceX[x] = std::min(x, width - 1) * 3;
    }
    else
    {
        for (unsigned x = 0; x < Width; ++x) sourceX[x] = (x * width / Width) * 3;
    }
    std::vector<uint8_t> out(FrameBytes);
    // For RGB8 these BT.601 coefficients yield Y in [16,235] and U/V in [16,240].
    const auto luma = [](const uint8_t* p) { return ((66*p[0] + 129*p[1] + 25*p[2] + 128) >> 8) + 16; };
    for (size_t y = 0; y < Height; y += 2)
    {
        const std::array rows{rgb.data() + (y * height / Height) * width * 3,
                              rgb.data() + ((y + 1) * height / Height) * width * 3};
        for (size_t x = 0; x < Width; x += 2)
        {
            int rsum = 0, gsum = 0, bsum = 0;
            for (size_t dy = 0; dy < 2; ++dy)
            {
                const auto* left = rows[dy] + sourceX[x];
                const auto* right = rows[dy] + sourceX[x + 1];
                auto* dst = out.data() + (y + dy) * Width + x;
                dst[0] = static_cast<uint8_t>(luma(left));
                dst[1] = static_cast<uint8_t>(luma(right));
                rsum += left[0] + right[0];
                gsum += left[1] + right[1];
                bsum += left[2] + right[2];
            }
            const int r = rsum / 4, g = gsum / 4, b = bsum / 4;
            size_t chroma = (y / 2) * (Width / 2) + x / 2;
            out[Width * Height + chroma] = static_cast<uint8_t>(((-38*r - 74*g + 112*b + 128) >> 8) + 128);
            out[Width * Height * 5 / 4 + chroma] = static_cast<uint8_t>(((112*r - 94*g - 18*b + 128) >> 8) + 128);
        }
    }
    return out;
}
}
