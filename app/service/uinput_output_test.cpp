#include "uinput_output.h"
#include <linux/uinput.h>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
constexpr int DeviceFd = 12345;
constexpr int SensorFd = 12346;
std::vector<input_event> events;
std::vector<input_event> sensorEvents;
struct MockDevice {
    bool opened = false;
    bool created = false;
    std::string phys;
    uinput_setup setup{};
    std::array<input_absinfo, ABS_CNT> axes{};
    bool accelerometer = false;
    bool timestamps = false;
};
MockDevice gamepad, sensor;
bool failSensorCreate = false;
bool failSensorWrite = false;

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

bool HasEvent(int type, int code, int value, const std::vector<input_event>& stream = events)
{
    for (const auto& event : stream)
        if (event.type == type && event.code == code && event.value == value)
            return true;
    return false;
}

MockDevice& Device(int fd)
{
    Check(fd == DeviceFd || fd == SensorFd, "unexpected device");
    return fd == DeviceFd ? gamepad : sensor;
}
}

// Intercept only this executable's uinput calls. Tests never open real devices
// or inject keyboard/mouse input into the desktop running the test suite.
extern "C" int __wrap_open(const char* path, int, ...)
{
    Check(std::strcmp(path, "/dev/uinput") == 0, "unexpected device open");
    const auto fd = gamepad.opened ? SensorFd : DeviceFd;
    auto& device = Device(fd);
    Check(!device.opened, "device already opened");
    device = {};
    device.opened = true;
    return fd;
}
extern "C" int __wrap_ioctl(int fd, unsigned long request, ...)
{
    auto& device = Device(fd);
    Check(device.opened, "ioctl before open");
    Check(request != EVIOCGRAB, "input output must never grab existing input");
    va_list args;
    va_start(args, request);
    if (request == UI_SET_PHYS) device.phys = va_arg(args, const char*);
    if (request == UI_SET_PROPBIT) device.accelerometer = va_arg(args, int) == INPUT_PROP_ACCELEROMETER;
    if (request == UI_SET_MSCBIT) device.timestamps = va_arg(args, int) == MSC_TIMESTAMP;
    if (request == UI_ABS_SETUP) {
        const auto* axis = va_arg(args, uinput_abs_setup*);
        device.axes.at(axis->code) = axis->absinfo;
    }
    if (request == UI_DEV_SETUP) device.setup = *va_arg(args, uinput_setup*);
    va_end(args);
    if (request == UI_DEV_CREATE) {
        if (fd == SensorFd && failSensorCreate) { errno = EIO; return -1; }
        device.created = true;
    }
    if (request == UI_DEV_DESTROY)
        device.created = false;
    return 0;
}
extern "C" ssize_t __wrap_write(int fd, const void* data, size_t bytes)
{
    Check(Device(fd).created, "write outside device lifetime");
    if (fd == SensorFd && failSensorWrite) { errno = EIO; return -1; }
    Check(bytes % sizeof(input_event) == 0, "partial event");
    const auto* first = static_cast<const input_event*>(data);
    auto& stream = fd == DeviceFd ? events : sensorEvents;
    stream.insert(stream.end(), first, first + bytes / sizeof(input_event));
    return bytes;
}
extern "C" int __wrap_close(int fd)
{
    auto& device = Device(fd);
    Check(device.opened && !device.created, "device must be destroyed before close");
    device.opened = false;
    return 0;
}

int main()
{
    barista::UinputOutput output;
    std::string error;
    Check(output.StartDesktop(error), "desktop device creation");
    Check(!sensor.opened, "desktop mode must not create a motion device");
    Check(events.empty(), "neutral desktop must not emit input");
    barista::ControllerState state;
    state.buttons = 0x8000; // A.
    Check(output.Submit(state), "left press");
    Check(HasEvent(EV_KEY, BTN_LEFT, 1), "A must press left mouse");
    events.clear();
    Check(output.Submit(state) && events.empty(), "held button must not be pressed repeatedly");
    state.buttons = 0x40; // ZR holds the same mouse button after A releases.
    Check(output.Submit(state) && events.empty(), "shared button remains held");
    Check(output.Submit({}), "button release");
    Check(HasEvent(EV_KEY, BTN_LEFT, 0), "neutral state must release mouse");
    events.clear();
    Check(output.Submit({}) && events.empty(), "idle must leave desktop input alone");
    for (const auto buttons : {0x800u, 0x400u})
    {
        state.buttons = buttons;
        Check(output.Submit(state), "desktop D-pad press");
        const int key = buttons == 0x800u ? KEY_LEFT : KEY_RIGHT;
        Check(HasEvent(EV_KEY, key, 1), "desktop D-pad direction");
        events.clear();
        Check(output.Submit({}), "desktop D-pad release");
        Check(HasEvent(EV_KEY, key, 0), "neutral state must release arrow key");
        events.clear();
    }
    Check(!output.TypeDesktopText("\xc3\xa9"), "desktop typing accepted unsupported characters");
    Check(output.TypeDesktopText("aA! "), "queue desktop text");
    Check(!output.TypeDesktopText("b"), "pending typing overwritten");
    for (const auto [key, shifted] : {std::pair{KEY_A, false}, {KEY_A, true}, {KEY_1, true}, {KEY_SPACE, false}})
    {
        events.clear();
        Check(output.Submit({}), "type character");
        Check(HasEvent(EV_KEY, key, 1) && HasEvent(EV_KEY, key, 0), "typing must press and release");
        Check(HasEvent(EV_KEY, KEY_LEFTSHIFT, 1) == shifted, "typing shift mapping");
        if (shifted) Check(HasEvent(EV_KEY, KEY_LEFTSHIFT, 0), "typing left shift held");
    }
    events.clear();
    Check(output.Submit({}) && events.empty(), "typing must leave input neutral");
    Check(output.TypeDesktopText("cancel me"), "queue cancelled typing");
    output.CancelDesktopText();
    Check(output.Submit({}) && events.empty(), "cancelled typing emitted input");
    failSensorCreate = true;
    Check(!output.Start(error) && !gamepad.opened && !sensor.opened, "partial setup closes both descriptors");
    failSensorCreate = false;
    Check(output.Start(error), "controller device creation");
    Check(sensor.created && sensor.accelerometer && sensor.timestamps, "companion sensor capabilities");
    Check(!sensor.phys.empty() && sensor.phys == gamepad.phys &&
          std::memcmp(&sensor.setup.id, &gamepad.setup.id, sizeof(input_id)) == 0, "companion device identity");
    for (int axis : {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ}) {
        const auto& info = sensor.axes[axis];
        Check(info.resolution == (axis < ABS_RX ? 8192 : 256) && info.minimum < 0 && info.maximum > 0,
              "calibrated signed sensor axes");
    }
    Check(sensorEvents.empty(), "no sample during startup");
    Check(!output.TypeDesktopText("a"), "typing enabled in controller mode");
    for (const auto buttons : {0x800u, 0x400u, 0xc00u, 0u})
    {
        events.clear();
        state.buttons = buttons;
        Check(output.Submit(state), "controller D-pad");
        const int expected = buttons == 0x800u ? -1 : buttons == 0x400u ? 1 : 0;
        Check(HasEvent(EV_ABS, ABS_HAT0X, expected), "controller D-pad direction");
    }
    events.clear();
    state.buttons = 0x8000 | 0x80 | 0x40 | 0x400000;
    state.sticks = {12345, -12345, 23456, -23456};
    Check(output.Submit(state), "mirrored game controller input");
    Check(HasEvent(EV_KEY, BTN_SOUTH, 1) && HasEvent(EV_KEY, BTN_THUMBR, 1), "game buttons remain controller buttons");
    Check(HasEvent(EV_ABS, ABS_X, 12345) && HasEvent(EV_ABS, ABS_Y, -12345) &&
          HasEvent(EV_ABS, ABS_RX, 23456) && HasEvent(EV_ABS, ABS_RY, -23456), "both game sticks");
    Check(HasEvent(EV_ABS, ABS_Z, 255) && HasEvent(EV_ABS, ABS_RZ, 255), "game triggers");
    auto& motion = state.motion.emplace();
    motion.sequence = 65535;
    motion.accelerationG = {1.0f, -0.5f, 0.25f};
    motion.angularVelocityDegreesPerSecond = {12.5f, -20.0f, 90.0f};
    Check(output.Submit(state) && sensorEvents.size() == 8, "one synchronized sensor sample");
    Check(HasEvent(EV_ABS, ABS_X, -2048, sensorEvents) && HasEvent(EV_ABS, ABS_Y, -8192, sensorEvents) &&
          HasEvent(EV_ABS, ABS_Z, -4096, sensorEvents), "acceleration axes, signs and g scaling");
    Check(HasEvent(EV_ABS, ABS_RX, -23040, sensorEvents) && HasEvent(EV_ABS, ABS_RY, -3200, sensorEvents) &&
          HasEvent(EV_ABS, ABS_RZ, -5120, sensorEvents), "gyroscope axes, signs and degree/s scaling");
    Check(sensorEvents[6].type == EV_MSC && sensorEvents[6].code == MSC_TIMESTAMP &&
          sensorEvents[7].type == EV_SYN && sensorEvents[7].code == SYN_REPORT, "timestamp and sample boundary");
    sensorEvents.clear();
    Check(output.Submit(state) && sensorEvents.empty(), "polling does not replay samples");
    motion.sequence = 0;
    Check(output.Submit(state) && sensorEvents.size() == 8, "sequence wrap and steady motion");
    sensorEvents.clear();
    motion.sequence = 65535;
    Check(output.Submit(state) && sensorEvents.empty(), "ignore reordered sample");
    events.clear();
    const std::array<uint8_t, 127> shortReport{};
    Check(output.Submit(barista::DecodeInput(shortReport)), "short report releases game input");
    Check(sensorEvents.size() == 8 && HasEvent(EV_ABS, ABS_RX, 0, sensorEvents), "stale rotation cleared");
    sensorEvents.clear();
    Check(output.Submit({}) && sensorEvents.empty(), "no stale repeat");
    Check(output.Submit(state) && sensorEvents.size() == 8, "reconnection accepts a restarted sequence");
    Check(HasEvent(EV_KEY, BTN_SOUTH, 0) && HasEvent(EV_KEY, BTN_THUMBR, 0) &&
          HasEvent(EV_ABS, ABS_X, 0) && HasEvent(EV_ABS, ABS_RZ, 0), "disconnect releases game controls");
    sensorEvents.clear();
    motion.sequence = 0;
    motion.accelerationG = {std::numeric_limits<float>::quiet_NaN(), 100.0f, 0.0f};
    motion.angularVelocityDegreesPerSecond = {std::numeric_limits<float>::max(), 0.0f, 0.0f};
    Check(output.Submit(state) && HasEvent(EV_ABS, ABS_Y, 0, sensorEvents) &&
          HasEvent(EV_ABS, ABS_Z, sensor.axes[ABS_Z].maximum, sensorEvents) &&
          HasEvent(EV_ABS, ABS_RY, sensor.axes[ABS_RY].minimum, sensorEvents), "bounded sensor writes");
    ++motion.sequence;
    failSensorWrite = true;
    Check(!output.Submit(state) && !gamepad.opened && !sensor.opened, "write failure closes both devices");
    failSensorWrite = false;
    Check(output.Start(error) && output.Submit(state), "recovery after sensor failure");
    output.Stop();
    Check(!gamepad.opened && !sensor.opened, "device cleanup");
    std::cout << "uinput: desktop, controller and motion output passed\n";
}
