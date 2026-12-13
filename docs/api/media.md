# Media and input with libbarista

[Link the SDK](README.md#link-the-client), connect the GamePad in
**Screen + controller** mode and run your app as the same desktop user.
One application can own the media connection at a time. The client API is
the same on Linux and Windows.

## Read the first report

This C++17 program starts a session and waits up to five seconds for input.
Use the app's normal update loop in an interactive program.

```cpp
#include <barista/barista.hpp>
#include <chrono>
#include <cstdio>
#include <thread>

int main()
{
    barista::GamePad pad;
    if (pad.Open() != BARISTA_OK) return 1;

    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < end)
    {
        barista_input sample{};
        if (pad.ReadInput(sample) == BARISTA_OK)
        {
            std::printf("Buttons 0x%06x\n", unsigned(sample.buttons));
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return 2;
}
```

The C equivalent starts with `barista_session* session = NULL;` and
`barista_open(BARISTA_ABI_VERSION, NULL, &session)`. Use
`barista_read_input(session, &sample)` and finish with `barista_close(session)`.
The C++ owner closes automatically. Stop all concurrent callers before
closing the session or moving its owner.

## Connection and recovery

- `Open()` starts the workers and returns before discovery finishes. An
  omitted endpoint, an empty string or `barista://local` selects the local
  session. Linux also accepts an absolute socket path. See [discovery](transports.md).
- Check `barista_connected` for the link and `barista_read_input` for fresh
  reports. Expect `BARISTA_DISCONNECTED` while waiting for the engine and
  `BARISTA_NO_DATA` until a report arrives or once it reaches 500 ms of age.
- Automatic reconnect and `barista_reconnect` preserve idle artwork and
  the requested active state. Clear held controls when reports expire.
  On a new connection revision, recheck capabilities and discard old
  input and NFC scan references.
- `barista_get_stats` reports connection state, capabilities, revision and
  cumulative counts of submitted frames sent, replacements, dropped audio
  frames and input reports. `barista_get_connection_info` adds the endpoint,
  input age and last rejection reason. `barista_get_app_info` reads local
  Linux owner metadata. On Windows that query returns `BARISTA_UNSUPPORTED`.

## Video, audio and rumble

Submit from your normal presentation and audio callbacks. The SDK copies
accepted buffers before returning and performs socket I/O on workers.
For example, this C99 helper submits a top-down RGBA surface with byte
stride. Pass the actual number of readable bytes, including row padding.

```c
#include <barista/barista.h>

barista_status present(barista_session* session, const uint8_t* pixels,
                       size_t bytes, uint32_t width, uint32_t height, size_t stride)
{
    const barista_video_frame frame = {
        BARISTA_RGBA32, width, height, pixels, bytes, stride
    };
    return barista_submit_video(session, &frame);
}
```

| Call or input | Contract |
| --- | --- |
| `BARISTA_RGB24`, `BARISTA_RGBA32` | 1–8192 pixels on each axis. Zero stride means tight packing. Alpha is ignored. Native 854×480 preserves the visible columns and pads the last ten. Other sizes scale to 864×480. |
| `BARISTA_I420` | 864×480 planar Y, U, V. Exactly `BARISTA_I420_BYTES` (622,080 bytes), stride 0 or 864. `barista_convert_i420` also works without a session. |
| `barista_submit_audio` | 48 kHz signed 16-bit interleaved stereo. Pass 1–4,800 **stereo frames**, two samples per frame. The queue holds the latest 100 ms. |
| `barista_set_rumble` | Pass 1 to start or 0 to stop rumble on an active connection. |
| `barista_set_active` | Sessions start active. Pass 0 to pause media and clear rumble, then 1 to resume. |
| `barista_set_idle_frame` | Set app artwork even before connecting. The SDK converts it on the calling thread and retains it across reconnects. The engine falls back to Barista's picture after disconnect. |

`BARISTA_OK` and `BARISTA_REPLACED` both mean the submission was accepted.
Only one video frame can wait behind the one in flight. A newer frame
may replace it. On `BARISTA_BUSY` skip the submission or retry later.
Queue acceptance cannot establish delivery to the GamePad screen.

## GamePad motion

`barista_input` contains the native button mask, four stick axes, normalized
touch coordinates with pressure, three-axis `acceleration_g` and `gyro_dps`,
and the original 128 bytes. Positive stick Y points down. Motion uses SDL
sensor axes. A stationary pad lying face up measures roughly +1 g on Y.
The engine uses UIC calibration where available. The SDK applies nominal
scales when an older server supplies only raw bytes.

Polling can return the same report twice. Compare `revision` and `sequence`
and account for sequence rollover. For every received report, register
`barista_set_input_callback`. Copy any needed values including the local
monotonic `received_ns` before the callback returns. Keep the receive
thread free of blocking work. Unregister with a null callback before
releasing user data and close the session on another thread.

[SDL mapping](https://github.com/vanilla-wiiu/vanilla/blob/master/gui/ui/ui_sdl.c)
· [DRC input encoding](https://github.com/vanilla-wiiu/vanilla/blob/master/lib/gamepad/input.c)
· [UIC sensor calibration](https://garyodernichts.github.io/libdrc/docs/re/uic-eeprom.html)

## GamePad software keyboard

Keep presenting video while Barista draws the keyboard and consumes
GamePad input. On a connected `barista::GamePad`, call
`pad.RequestKeyboard(1, "Player name", "Link", 16, false)` once. After
`BARISTA_OK`, poll `pad.PollKeyboard(result)` with a
`barista_keyboard_result` during updates. Route each reply by `result.id`
in completion order. Apply `result.text` only on `BARISTA_KEYBOARD_SUBMITTED`.
Preserve the original value on `BARISTA_KEYBOARD_CANCELLED` or
`BARISTA_KEYBOARD_BUSY`. Keep a local fallback for unavailable overlays
and older engines.

Only one prompt is visible. To replace it, call `pad.CancelKeyboard(1)`
and open another with a fresh nonzero ID. The new reply can arrive first.
Up to 16 requests including unread replies are allowed. Disconnect cancels
outstanding prompts. Reissue any still-needed prompt after reconnecting.

Titles allow 256 UTF-8 bytes. Initial and submitted text permit 4,096 bytes
of single-line UTF-8. The length argument counts 1–1,024 Unicode scalars.
Password mode masks the display. Tap a key or select with the D-pad and A.
B deletes, X toggles Shift, Plus submits and HOME cancels.

## GamePad NFC

The built-in reader uses the same session on Linux and Windows. The
`examples/nfc.cpp` program in the local SDK demonstrates scanning and
verified saves. Only one NFC operation, including an unread reply, can
be outstanding. Use a fresh nonzero ID for each request.

1. Wait for `BARISTA_CAP_NFC` in `barista_capabilities`. Call
   `barista_scan_nfc(session, id, 5000)` for a five-second discovery
   window. The valid range is 1,000–60,000 ms. Poll `barista_poll_nfc`
   with a `barista_nfc_result` and match the ID.
2. Preserve the whole `BARISTA_NFC_FOUND` result. Use `barista_check_nfc`
   for a new scan against the previous UID. On success use the **new**
   result. A different tag yields `BARISTA_NFC_CHANGED`.
3. A physical save requires `BARISTA_CAP_NFC_WRITE`. Pass the latest
   unchanged verified result and a separate valid 540-byte amiibo image
   to `barista_write_nfc`. Only bytes 17–18, 20–51 and 128–519 may change.
   The app supplies the encoded save. Keep the same figure in place.
4. `BARISTA_OK` means queued. **Only a polled `BARISTA_NFC_WRITTEN` confirms
   the save** after readback, generation and byte checks. The returned
   result may then be used for another save.

After `barista_cancel_nfc` continue polling. A dispatched write can still
succeed. On `BARISTA_NFC_UNCONFIRMED` rescan before deciding what to do.
Never retry a write automatically. A disconnect invalidates the previous
scan. See [private protocol notes](transports.md#private-records) for
engine compatibility details.
