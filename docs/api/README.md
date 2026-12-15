# Barista developer guide

Use **libbarista** to add Wii U GamePad video, audio, input, motion, rumble,
keyboard prompts and NFC to a desktop app on Linux or Windows. Barista owns
pairing, the adapter and the radio session. Start **Screen + controller** in
Barista before testing your app.

## Link the client

Barista uses [libbarista 0.3.0](https://github.com/ProjectBarista/libbarista/tree/14084f95f202e1a6c737f15be3f8a0c26e8318e6).
Existing ABI 1 clients remain compatible.

From the Barista project root, build a local SDK prefix with CMake 3.20+
and a C++20 compiler. Use a Visual Studio developer shell on Windows.

```sh
git clone https://github.com/ProjectBarista/libbarista.git ../libbarista
git -C ../libbarista checkout --detach 14084f95f202e1a6c737f15be3f8a0c26e8318e6
cmake -S ../libbarista -B build-sdk -DCMAKE_BUILD_TYPE=Release
cmake --build build-sdk --config Release --parallel
cmake --install build-sdk --config Release --prefix ./build-sdk/prefix
```

Set `CMAKE_PREFIX_PATH` to the absolute path of `build-sdk/prefix` when
configuring your app. Add these lines after defining its target.

```cmake
find_package(Barista 0.3 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE Barista::barista)
```

Include `<barista/barista.h>` in C99 or `<barista/barista.hpp>` in C++17.
Both use the same C ABI. With the default shared build, put `barista.dll`
beside the executable on Windows or make `libbarista.so.1` available to the
Linux loader. For a static client configure the SDK with `-DBUILD_SHARED_LIBS=OFF`.

See [Media and input](media.md) for a complete input reader, data formats,
reconnect handling, [keyboard prompts](media.md#gamepad-software-keyboard)
and [verified NFC saves](media.md#gamepad-nfc). The local SDK checkout
contains standalone programs in `examples/`.

## Working on Barista itself

| Area | Reference |
| --- | --- |
| Pair, connect and stop a session | [Control model](control.md) and [Linux system D-Bus](dbus.md) |
| Interpret service status and ownership | [Status fields](status.md) |
| Understand discovery, the Windows guest and private records | [Transports](transports.md) |
| Build the service, GUI and radio engine | [Compiling Barista](../../COMPILING.md) |

The service's [C++ control model](../../core/api/types.h) uses
`barista::api::ApiVersion` 3. Its version is independent of the SDK's
`BARISTA_ABI_VERSION` 1. Linux engine builds also use `Barista::engine`,
the SDK's C++20 server component declared in `<barista/engine.hpp>`.
Only the service and engine need access to the radio. Client applications
link just `Barista::barista`.
