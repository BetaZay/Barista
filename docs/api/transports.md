# Service and media transports

Use [libbarista](README.md) for application integrations. This page
documents implementation details for service and engine maintainers.
The public compatibility boundary is the SDK's C ABI. Both ends still
understand the previous local media records.

## Local discovery

| Platform | Pairing and session control | Media and input |
| --- | --- | --- |
| Linux | [System D-Bus](dbus.md) with authorization for session changes | Per-user Unix `SOCK_SEQPACKET` socket |
| Windows | Installed Windows service and private guest control channel | Authenticated loopback connection to the guest's media relay |

On Linux the default endpoint is `/run/barista/media-<uid>.sock`.
The engine sets mode `0600` and verifies peer credentials against the
session owner or root. The client checks socket ownership and the
connected peer. One client owns the endpoint. The engine rejects a
second connection and supplies a reason that the SDK exposes through
`barista_get_connection_info`. The adjacent `.lock` and `.idle.i420`
files contain service metadata and idle art. Use `barista_get_app_info`
for live Linux client metadata.

On Windows the SDK verifies the service pipe server PID with the Service
Control Manager. `GetMediaSession` returns the media endpoint and a
session key to the owning Windows user. `GetAppHook` is the compatibility
discovery name for older installations. The SDK retries with that name
only when the service reports the new method as unknown. An access denial
or transport failure stops that attempt.

The client and guest exchange independent HMAC proofs using both parties'
random challenges. A dedicated loopback connection carries length-prefixed
records through a private virtio port. The guest relay restores record
boundaries on the Linux worker's socket and carries input and responses
back. Connection succeeds after the guest opens that socket. Applications
use `barista://local` without handling keys, ports or guest configuration.
The [Windows backend](../windows-experiment.md) still needs its Linux
guest for the radio.

## Private records

The SDK's `src/wire.hpp` and `engine/engine.cpp` own the private MUG1
codec and Linux server. No packed C++ object crosses this boundary.
A record contains four little-endian 32-bit words followed by zero to
16,384 bytes of payload.

| Byte offset | Meaning |
| --- | --- |
| 0 | `0x3147554d` (MUG1) |
| 4 | Type |
| 8 | Frame or request ID |
| 12 | Chunk offset in bytes |

| Type | Direction | Payload |
| --- | --- | --- |
| 1, 2 | App → engine | Video or idle artwork in chunks of a tight 864×480 I420 frame |
| 3 | App → engine | One-byte active heartbeat. The ID and offset also carry extension markers. |
| 4 | App → engine | 48 kHz signed 16-bit interleaved stereo PCM |
| 5 | Engine → app | 128-byte input report with optional 24-byte motion extension |
| 6 | Engine → app | Connection rejection reason |
| 7 | App → engine | Rumble state |
| 8 | App → engine | Keyboard limit, flags and title byte count as three 32-bit words, then UTF-8 title and initial text. Flag bit 0 masks text. |
| 9 | App → engine | Cancel keyboard prompt, empty payload |
| 10 | Engine → app | Keyboard outcome word, then UTF-8 text for a submission. Outcomes are submitted (0), cancelled (1), busy (2). |
| 11 | Engine → app | NFC capabilities word. Bit 0 enables reading and bit 1 enables writing. |
| 12 | App → engine | Discovery timeout in milliseconds as one word |
| 13 | App → engine | Last verified generation word, original 540 bytes and replacement 540 bytes |
| 14 | App → engine | Cancel NFC request, empty payload |
| 15 | Engine → app | NFC outcome and generation words. Found (0) and written (1) append 540 verified bytes. Other wire outcomes are no tag (2), busy (3), failed (4) and cancelled (5). |

The client sends a heartbeat every 100 ms. Activity expires after one
second without a heartbeat. Two seconds without incoming records closes
the session. A heartbeat ID of `0x31554d49` (IMU1) enables six optional
little-endian binary32 values, acceleration X/Y/Z followed by angular
velocity X/Y/Z. The independent offset `0x3143464e` (NFC1) asks for NFC
capabilities on that connection. Older clients can continue receiving
the original 128-byte reports.

Keyboard and NFC request, cancel and reply records carry the same nonzero
request ID and zero offset. NFC capabilities use zero for both. SDK-only
outcomes such as an unconfirmed save include local checks beyond the wire
reply. See [input and prompt handling](media.md) for application behavior.
