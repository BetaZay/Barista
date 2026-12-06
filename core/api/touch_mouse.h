#pragma once
#include <algorithm>
#include <cstdint>
#include <span>

namespace barista
{
struct TouchContact
{
    bool pressed = false;
    int x = 0, y = 0; // Encoded 864 x 480 GamePad image coordinates.
};

inline TouchContact DecodeTouch(std::span<const uint8_t> report)
{
    if (report.size() != 128) return {};
    int x = 0, y = 0, pressure = 0;
    for (size_t sample = 0; sample < 10; ++sample)
    {
        const size_t offset = 36 + sample * 4;
        x += report[offset] | ((report[offset + 1] & 15) << 8);
        y += report[offset + 2] | ((report[offset + 3] & 15) << 8);
        if (sample < 4) pressure |= ((report[offset + 1] >> 4) & 7) << (sample * 3);
    }
    if (!pressure) return {};
    // Same pre-UIC calibration used by the existing GamePad home menu.
    x = 20 + (x / 10 - 195) * 814 / 3682;
    y = 20 + (y / 10 - 3818) * 440 / -3445;
    return {true, std::clamp(x, 0, 853) * 863 / 853, std::clamp(y, 0, 479)};
}

struct TouchMouseState
{
    bool pressed = false;
    double x = 0, y = 0; // Normalized coordinates within the shared source.
};

class TouchMouseMapper
{
public:
    TouchMouseState Map(TouchContact touch, int left, int top, int width, int height)
    {
        if (!touch.pressed || width < 2 || height < 2)
        {
            Reset();
            return {};
        }
        if (!m_contact)
            m_accepted = touch.x >= left && touch.x < left + width &&
                         touch.y >= top && touch.y < top + height;
        m_contact = true;
        if (!m_accepted) return {}; // A gesture starting in a black bar stays ignored.
        return {true, std::clamp((touch.x - left) / double(width - 1), 0.0, 1.0),
                      std::clamp((touch.y - top) / double(height - 1), 0.0, 1.0)};
    }
    void Reset() { m_contact = m_accepted = false; }
private:
    bool m_contact = false, m_accepted = false;
};
}
