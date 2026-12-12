# Media and Input API

The portable media contracts are
[`MediaProducer` and `InputConsumer`](../../core/api/media.h). The installed
Linux implementation currently exposes equivalent behavior through AppHook,
a local Unix socket connector declared in
[`app_hook.h`](../../core/api/app_hook.h).

## Portable frame contracts

### Video

`VideoFrame` contains a sequence number, a monotonic capture timestamp, width,
height, planar I420 bytes, and an `idle` flag. An implementation must retain at
most one frame waiting for encoding: a newer frame replaces an older pending
frame. This latest-frame-wins rule prevents congestion from turning into
ever-growing display latency.

For an I420 frame, `i420.size()` is expected to be `width * height * 3 / 2`,
with an 8-bit full-resolution Y plane followed by quarter-resolution U and V
planes. Dimensions used for chroma subsampling should be even.

### Audio

`AudioFrame::stereoPcm` is interleaved signed 16-bit stereo PCM. The default
sample rate is 48 kHz. Sequence and monotonic capture time allow an adapter to
detect discontinuities without relying on wall-clock time.

### Input

`InputReport` contains one 128-byte raw GamePad report plus its sequence and
monotonic receive time. Decoding into desktop controller events belongs above
the transport boundary.

## AppHook quick start

An application connector uses the client role (`false`) and connects to the
endpoint returned in `SessionStatus::mediaEndpoint`. In an installed real-mode
session this is normally `/run/barista/media-<uid>.sock`.

```cpp
#include "api/app_hook.h"

#include <array>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>

std::string endpoint = "/run/barista/media-" + std::to_string(getuid()) + ".sock";
if (const char* overridePath = std::getenv("BARISTA_MUG_SOCKET"))
    endpoint = overridePath;

barista::api::AppHook hook(false);
std::string error;
if (!hook.start(endpoint, error))
    throw std::runtime_error(error);

hook.set_active(true);

// rgb24 contains width * height * 3 bytes. Ownership moves to AppHook.
hook.submit_rgb(std::move(rgb24), width, height);

// Interleaved signed 16-bit stereo at 48 kHz.
hook.submit_pcm(stereoSamples);

std::array<uint8_t, 128> report{};
barista::GamePadMotion motion;
if (hook.read_input(report, motion))
{
    // motion.angularVelocityDegreesPerSecond and motion.accelerationG
    // describe the same GamePad sample as the buttons in report.
}
```

The example requires the usual headers for `getuid`, exceptions, and the
application's own `rgb24`, dimensions, and audio storage. Production clients
should obtain the endpoint through the control API; `BARISTA_MUG_SOCKET` is a
development override.

A successful `start()` means the connector worker started; use `connected()`
when the application needs to know whether a peer is currently linked. The
client reconnects in the background when the service endpoint is temporarily
unavailable.

## AppHook formats and limits

| Item | Contract |
| --- | --- |
| Transport | Linux-local Unix `SOCK_SEQPACKET` |
| Video input | Packed RGB24, exact `width * height * 3` bytes |
| Accepted source size | Non-zero width/height, each at most 8192 |
| Engine video frame | Fixed 864x480 I420 (`622080` bytes) |
| Conversion | RGB24 is scaled and converted to limited-range BT.601 I420 |
| Audio | Interleaved signed 16-bit stereo, 48 kHz |
| Audio bound | At most 9,600 samples, or 100 ms of stereo audio |
| Input | 128 raw bytes, with an optional 24-byte motion extension on the wire. Reads expire after 500 ms. |
| Video backpressure | Non-blocking submission; a busy converter may drop the new call |
| Connection count | One connector client per endpoint |

Call `set_active(true)` while the application is actively presenting content.
The client emits a heartbeat every 100 ms. The server treats activity as stale
after one second without a heartbeat and closes an unresponsive connection
after two seconds without packets.

`submit_rgb(..., idle = true)` supplies connector-owned idle art. It takes
precedence over the server fallback while that connector is present. Passing an
empty span to `set_idle_frame()` clears server fallback art; a non-empty fallback
must be exactly one 864x480 I420 frame.

## Local protocol notes

Applications should prefer the `AppHook` class instead of constructing packets.
For maintainers of an external connector, the current MUG1 packet is a
little-endian 16-byte header followed by at most 16,384 payload bytes:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | `uint32` | Magic `0x3147554d` (`MUG1`) |
| 4 | `uint32` | Video `1`, idle `2`, active `3`, PCM `4`, input `5`, reject `6`, rumble `7`, keyboard `8`–`10`, Linux NFC `11`–`15` |
| 8 | `uint32` | Frame/message ID |
| 12 | `uint32` | Byte offset within a chunked frame |

On Linux, MUG1 uses a local Unix socket. The server accepts the session owner's
UID or root, sets the socket mode to `0600`, and rejects duplicate clients.
The Windows host uses its authenticated loopback relay. Companion `.lock` and
`.idle.i420` files hold implementation metadata.

### Linux GamePad NFC

An external connector offers NFC by setting the byte offset of its ordinary
one-byte Active heartbeat to `0x3143464e` (`NFC1`). The motion ID remains
independent. Wait for the capability reply on each connection before sending
an NFC request. Older servers ignore this offset.

| MUG1 type | Direction | Payload, in wire order |
| --- | --- | --- |
| 11, capabilities | Server to client | One little-endian uint32. Bit 0 enables scan and bit 1 enables write. Header ID and offset are zero. |
| 12, scan | Client to server | Discovery timeout in milliseconds as a little-endian uint32 from 1000 to 60000. |
| 13, write | Client to server | Little-endian uint32 generation of the last successful read or write on this connection, followed by the original 540-byte image and the desired 540-byte image. |
| 14, cancel | Client to server | Empty. Use the outstanding request's ID. |
| 15, reply | Server to client | Little-endian uint32 outcome and generation. Only Found and Written append exactly 540 bytes of verified tag pages. |

Requests use a nonzero message ID and zero offset. Each completed operation
gets one reply with the request ID. Outcomes are Found (0), Written (1),
NoTag (2), Busy (3), Failed (4), and Cancelled (5). Reconnecting requires a
new scan before writing. Disconnecting cancels the connection's pending
operation. Keep the figure on the GamePad until Written arrives. The
GamePad rereads the data before the engine reports success.

### GamePad motion

Linux and Windows AppHook clients can read three-axis acceleration in g and
angular velocity in degrees per second. Both vectors use SDL gamepad sensor
coordinates. A stationary GamePad lying face up measures approximately +1 g
on Y. The sequence identifies the original GamePad sample. Use
`IsNewerMotionSequence` to compare nearby samples across counter rollover.
Polling twice can return the same sample. Clients that integrate orientation
can pass a motion callback to the AppHook constructor to process each received
report on the input worker, with its monotonic receipt time and connection revision.

Clients request calibrated motion by setting the Active record's message ID
to `0x31554d49` (`IMU1`). The server can then append six little-endian
IEEE 754 binary32 values to the original Input payload, in order of acceleration
X/Y/Z followed by angular velocity X/Y/Z. The engine uses the pad's UIC
calibration when available. Legacy clients continue to receive 128-byte reports.
When a server supplies only the raw report, the client uses nominal sensor scales.
The raw button, stick, touch and sensor bytes are available in either case.
The nominal conversion follows the SDL axis mapping and input encoder in
Vanilla. The calibration records and their units are documented by libdrc.
[SDL input mapping](https://github.com/vanilla-wiiu/vanilla/blob/master/gui/ui/ui_sdl.c)
· [DRC input encoding](https://github.com/vanilla-wiiu/vanilla/blob/master/lib/gamepad/input.c)
· [UIC sensor calibration](https://garyodernichts.github.io/libdrc/docs/re/uic-eeprom.html)

## GamePad software keyboard

The streaming engine provides a touch keyboard in the custom Home Menu style.
A connector can use it for a game or application text prompt instead of drawing
its own keyboard. Continue submitting video and heartbeats while the prompt is
open; Barista draws the keyboard over that stream and consumes GamePad buttons,
sticks and touch until the prompt closes. Desktop mode uses the same interface.

```cpp
barista::api::KeyboardRequest request{
    .id = 1, // Unique among this connection's outstanding prompts.
    .title = "Player name",
    .initialText = "Link",
    .maxCharacters = 16,
    .password = false,
};
if (!hook.request_keyboard(request))
{
    // Disconnected, invalid request, or outgoing queue full: use your fallback.
}

barista::api::KeyboardResult result;
while (hook.read_keyboard_result(result))
{
    if (result.id != request.id)
        continue;
    if (result.outcome == barista::api::KeyboardOutcome::Submitted)
    {
        // Apply result.text (UTF-8) on the application's UI/emulation thread.
    }
    else if (result.outcome == barista::api::KeyboardOutcome::Cancelled)
    {
        // Close the prompt without changing the application's original text.
    }
    else
    {
        // Busy: another prompt is open. Keep the application's fallback available.
    }
}
// If the application dismisses its prompt:
hook.cancel_keyboard(request.id);
```

There is one visible prompt at a time. A busy response also covers an engine
started with its GamePad overlays disabled. Titles are limited to 256 UTF-8 bytes;
initial and submitted text are limited to 4,096 UTF-8 bytes. `maxCharacters`
accepts 1–1,024 Unicode scalars, not UTF-16 units or grapheme clusters. Invalid
UTF-8, embedded controls and initial text over the requested limit are rejected.
The first key layout enters printable English ASCII, with sticky Shift,
numbers, punctuation and a symbol page; valid Unicode initial text is preserved
and Backspace removes one complete scalar. Password prompts display masking
characters. Cancellation and busy responses contain no text. AppHook queues
are bounded to 16 messages in each direction.

Tap a key, or use the D-pad to select and A to type. B deletes, X toggles Shift,
Plus submits and HOME cancels. Cancel and Done are also touch buttons. Held
buttons and a closing touch remain consumed until released. Disconnecting
closes the prompt; requests and results are discarded across reconnects, so a
connector must reissue a still-needed prompt on the new connection. The server
ties each result to the requesting connection's internal revision.

The keyboard extension is opt-in. Existing connectors send and receive the
same media/input packets. New keyboard calls require an engine implementing
these messages; MUG1 has no capability negotiation, so requesting a keyboard
from an older engine can disconnect the connector. Keep the normal keyboard
as a fallback when supporting older Barista installations.

### External connector wire format

The existing 16-byte MUG1 header remains unchanged. All keyboard messages use
header message ID = prompt ID (nonzero), byte offset = 0, and one packet:

| Type | Direction | Payload |
| --- | --- | --- |
| `8` | Client → engine | LE `uint32 maxCharacters`, LE `uint32 flags` (bit 0: password), LE `uint32 titleByteLength`, title UTF-8 bytes, initial-text UTF-8 bytes |
| `9` | Client → engine | Empty payload; cancel the header's prompt ID |
| `10` | Engine → client | LE `uint32 outcome` (`0` submitted, `1` cancelled, `2` busy), followed by UTF-8 text; empty text for cancelled/busy |

Unknown flags, malformed lengths, invalid text or overflowing incoming queues
close the connection. This endpoint remains local and restricted to the session
owner; keyboard messages grant no radio or arbitrary system-event access.

### Cemu integration

The updated Cemu connector uses the same MUG1 keyboard messages on Linux
and Windows. Enable the Barista bridge and connect a session with GamePad
video before opening a game input form. Cemu builds its own connector, so
updating Barista alone cannot add this feature to an older Cemu binary.

Both `SwkbdAppearInputForm` and `SwkbdAppearKeyboard` can open the prompt.
For a keyboard-only request, Cemu uses the receiver buffer and its fixed
limit, including receivers attached later by `SwkbdSetReceiver`. Cemu waits
for an initial AppHook connection while the prompt remains unedited. It
sends the initial text and caps requests at 1,024 characters. Barista draws
its keyboard in place of Cemu's overlay. **Done** or **+**
submits the text. Cemu matches both the prompt ID and connection, checks
that the result fits the game's UTF-16 buffer and confirms it on the
emulation thread. Submitting an empty string is a valid edit.

**Cancel** or **HOME**, a busy reply, disconnection or a result too large
for the form leaves Cemu's local keyboard available without confirming the
text. Local typing, form dismissal and title shutdown cancel any pending
request. A keyboard-only submission updates the receiver and queues one
change callback. Local typing still delivers individual edits.
