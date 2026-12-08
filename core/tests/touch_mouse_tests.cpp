#include "api/touch_mouse.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

int main()
{
    auto check = [](bool condition) { if (!condition) throw std::runtime_error("touch mouse regression"); };
    std::array<uint8_t, 128> report{};
    auto raw = [&](int x, int y, bool pressed) {
        report.fill(0);
        for (size_t sample = 0; sample < 10; ++sample)
        {
            const auto offset = 36 + sample * 4;
            report[offset] = x;
            report[offset + 1] = (x >> 8) & 15;
            report[offset + 2] = y;
            report[offset + 3] = (y >> 8) & 15;
        }
        if (pressed) report[49] |= 0x10; // Pressure can be carried by a later sample.
        return barista::DecodeTouch(report);
    };
    check(!barista::DecodeTouch({}).pressed);
    check(!raw(2048, 2048, false).pressed);
    const auto middle = raw(2048, 2048, true);
    check(middle.pressed && middle.x == 429 && middle.y == 246);
    auto corner = raw(0, 4095, true);
    check(corner.x == 0 && corner.y == 0);
    corner = raw(4095, 0, true);
    check(corner.x == 853 && corner.y == 479);
    barista::TouchMouseMapper mapper;
    auto mapped = mapper.Map(corner, 0, 0, 854, 480);
    check(mapped.pressed && mapped.x == 1 && mapped.y == 1); // A tap starting on the last visible column.
    mapper.Reset();
    mapped = mapper.Map({true, 427, 240}, 187, 0, 480, 480); // Square source, side bars.
    check(mapped.pressed && std::abs(mapped.x - .501) < .002 && std::abs(mapped.y - .501) < .002);
    mapped = mapper.Map({true, 853, 479}, 187, 0, 480, 480); // Drag clamps at source boundary.
    check(mapped.pressed && mapped.x == 1 && mapped.y == 1);
    check(!mapper.Map({}, 187, 0, 480, 480).pressed); // Lift/stale input releases the drag.
    check(!mapper.Map({true, 0, 240}, 187, 0, 480, 480).pressed);
    check(!mapper.Map({true, 427, 240}, 187, 0, 480, 480).pressed); // Black-bar gesture cannot click on entering image.
    mapper.Map({}, 187, 0, 480, 480);
    check(mapper.Map({true, 187, 0}, 187, 0, 480, 480).pressed);
    mapper.Reset(); // Source switch/disconnect.
    check(!mapper.Map({true, 427, 0}, 0, 100, 854, 280).pressed); // Top letterbox.
    mapper.Map({}, 0, 100, 854, 280);
    mapped = mapper.Map({true, 853, 379}, 0, 100, 854, 280);
    check(mapped.pressed && mapped.x == 1 && mapped.y == 1);
    check(!mapper.Map({true, 5, 5}, 0, 0, 0, 0).pressed);
    std::cout << "touch mouse: wire samples, pressure, calibration, letterboxing, drag and release passed\n";
}
