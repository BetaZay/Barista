# Using Barista

[Back to README](../README.md)

Install Barista using the [build and installation guide](../COMPILING.md), then
open it from the desktop launcher as your normal user. The system service starts
on demand and handles privileged radio work. Do not run the GUI or connected
applications with `sudo` or `pkexec`.

## Before connecting

In **Settings → General**, select your Wi-Fi adapter, confirm the country matches
your physical location, and choose a play mode:

- **Screen + controller**: a compatible application sends video/audio to the
  GamePad and receives its input. Barista displays its logo while no application
  is streaming.
- **Controller-only**: exposes standard buttons, sticks, triggers, and D-pad
  through Linux `uinput`.
- **Desktop**: mirrors a monitor or application window and uses the sticks and
  buttons as a mouse and keyboard.
- **Game mirroring**: mirrors a monitor or game window and provides standard
  controller input for Steam and other PC games without game integration.

The adapter list refreshes automatically while idle; use **Refresh** to check
immediately after plugging in a USB adapter. A missing saved adapter is marked
unavailable. Select an available adapter before connecting or pairing.

The selected adapter is dedicated to the GamePad during a session. Use Ethernet
or another adapter for Internet access. See [Wi-Fi compatibility](hardware.md).

## GamePad video

On Linux and Windows, all compatible adapters start with **Periodic
keyframes** off. Barista sends a full picture when streaming starts, when
the source changes and when the GamePad asks for recovery. This avoids
regular pauses in motion caused by extra refreshes.

If corruption lingers, open **Settings → General → GamePad video** and
enable **Periodic keyframes**. Barista will also send a full picture after
60 frames without one, which can make motion less smooth. The app saves
the setting for the next connection, including a new pairing. Reconnect
to apply a change to an existing session.

## Terminal commands

Use `barista` with an action to control the installed Linux service without
opening a window. `barista-cli` accepts the same options; `barista` without
options still opens the desktop app. Run these commands as your normal user.
Polkit handles authorization for pairing, starting, stopping, and system setup.

```sh
barista --list
barista --interfaces
barista --pair --interface wlan0 --country US
barista --start --interface wlan0
barista --start --interface wlan0 --periodic-keyframes
barista --start --interface wlan0 --mode controller
barista --status
barista --stop
barista --diagnostics
barista --help
```

Use `--periodic-keyframes` with `--start` or `--pair` for one session on
Linux or Windows. Omitting the flag leaves scheduled refreshes off. CLI
sessions are independent of the saved GUI preference.

`--list` shows wireless adapters and saved GamePads. `--interfaces` lists only
local adapters and works without the service. If you omit `--interface`, Barista
uses the GUI's saved adapter when available, or the sole wireless adapter.
With several adapters and no usable saved choice, specify one explicitly.
The service checks whether the selected adapter supports the session.

`--pair` generates a random four-symbol pattern. Wait for **Pair now** in the
terminal, press SYNC on the GamePad, and enter the displayed symbols from left
to right. To choose a pattern, add `--code 0123`: `0` is Spade, `1` Heart,
`2` Diamond, and `3` Club. Successful pairing continues into a running session.

`--start` reconnects using saved pairing data. The default `real` mode
connects compatible applications. Use `--mode controller` for a virtual controller.
On Linux, controller and game-mirroring modes also expose **Barista Wii U GamePad
Motion Sensors** through evdev. Applications that support a separate motion
device can select it to receive the gyroscope and accelerometer. On Windows,
compatible applications receive motion through the Barista connection.
Use the GUI for desktop and game mirroring, which require its capture controls.
`--country` is optional and must match your physical location; it is passed
explicitly and does not change the GUI's saved country setting.

Pairing and starting keep the CLI in the foreground so it remains the session
owner. Keep that terminal open while playing. Press Ctrl+C to stop, or run
`barista --stop` from another terminal in the same desktop login. `--stop`
requests shutdown through the owning CLI; use the GUI to disconnect a
GUI-owned session. Exiting the controlling process also releases its session.
Read-only status and listing commands do not take ownership.

`--prepare` prepares the host facilities without starting a session.
`--diagnostics` prints the service's shareable support report. Exit codes are
`0` for success, `1` for a service or session failure, and `2` for invalid
arguments. A successful `--stop` means the owner accepted the stop request;
the owning terminal reports any shutdown failure.

## Pair a new GamePad

1. Turn on the GamePad and keep it near the adapter.
2. Open **GamePads → Pair a GamePad**, then select **Pair** and authorize the
   Wi-Fi takeover when prompted.
3. Wait while Barista checks the adapter and creates the network.
4. When **Pair now** and the four symbols appear, press SYNC on the GamePad and
   enter the symbols from left to right.

Each Barista launch generates a new pattern for new pairings. Existing GamePads
retain their saved credentials; a new pattern does not replace those credentials.

**Cancel**, Escape, or closing the pairing popup stops an in-progress pairing
session and releases the adapter. Closing the instructions without starting a
pair does not stop an existing connection.

## Reconnect and disconnect

Use **Connect GamePad** on Home to reconnect a saved GamePad. Home shows the
session, battery level when available, and connected application.

**Disconnect GamePad** ends the session and releases the adapter. Closing the
main window keeps Barista in the tray by default; change this in Settings.
**Quit Barista**, at the bottom of the sidebar or in the tray menu, stops the
session and exits.

## Game mirroring mode

Select **Game mirroring** in **Settings → General** before connecting. When the
GamePad connects, share the monitor or window showing your Steam game or other
PC game. Games receive the sticks, D-pad, triggers and buttons through the
**Barista Wii U GamePad** virtual controller. Games need no special launch
options or Barista integration. Steam Input can map the controller for your game.

Keep Barista running while playing. Stopping sharing, disconnecting the pad,
or losing the input bridge releases held controls. Right stick click remains
a controller button rather than opening the desktop keyboard. This mode shares
video and optional system audio on Linux with PipeWire. Touch and rumble are currently unavailable in this mode.

## Desktop mode

During a radio interruption, an existing desktop capture remains open for the
same owned session. Input is released while the GamePad is disconnected; video
and input resume after it returns without another screen-sharing prompt.
Stopping the session still closes the capture and releases its permissions.

1. Select **Desktop** in **Settings → General** before connecting.
2. Use **Connect GamePad**, then turn on your paired GamePad.
3. On Wayland, the system sharing picker opens when the GamePad connects.
   Select one monitor or application window and approve sharing.
   On X11, select the source in Settings before connecting.
4. Use **Choose monitor or window…** on Wayland to change the source or retry
   a cancelled picker. On X11, select a source and use **Share selected source**.
   **Stop sharing** ends capture and releases desktop input while
   keeping the GamePad connected.

| GamePad control | Desktop action |
| --- | --- |
| Left stick | Move cursor; small movements are slower |
| Right stick | Vertical and horizontal scrolling |
| A or ZR | Left mouse button; hold to drag |
| B or ZL | Right mouse button |
| Left stick click | Middle mouse button |
| Right stick click | Open the GamePad touch keyboard |
| D-pad | Arrow keys |
| Plus / Minus | Enter / Escape |
| Y / X | Tab / Backspace |

Input controls the desktop cursor and focused application. When sharing a
single window, click it to give it keyboard focus. The source is scaled to fit
the GamePad display with black bars as needed. Static scenes continue streaming.
On X11, keep the selected window visible: overlapping windows can appear in
the capture, and minimizing or closing the source stops sharing.
Click **GamePad keyboard** in Barista or press the right stick to enter text on
its built-in keyboard. Tap keys, or use D-pad + A; B deletes, X toggles Shift,
Plus submits and HOME cancels. Submitted text is typed into the focused desktop
application. This first desktop typing implementation accepts printable ASCII
and assumes a US host keyboard layout on both X11 and Wayland. Characters are
paced at one per 8-ms input tick, with each key and Shift released after use;
stop/disconnect/stale input cancels pending typing. Applications can instead
use [libbarista text prompts](api/media.md#gamepad-software-keyboard) for direct
UTF-8 results, initial text, length limits and password masking.

![GamePad keyboard in the custom Home Menu style](screenshots/gamepad-keyboard.png)

On Wayland, enable **Touchscreen as mouse** before choosing a screen to request
pointer permission from the RemoteDesktop portal. Tap the GamePad to left-click,
or hold and move to drag. Choose the desired monitor in Barista and approve it
in the system picker; if the picker returns several monitors, Barista selects
the matching stream rather than showing the whole desktop. Re-select the source
after enabling this option. Turning it off releases the pointer immediately. Touch input follows the shared image, including
letterboxing and logical monitor coordinates on scaled desktops. Gestures that
start in a black bar are ignored until lifted.

This option requires a portal backend supporting RemoteDesktop pointer control
and logical stream dimensions. If either is unavailable, disable the option to
continue sharing without touch. Touch mouse control currently applies to Desktop
mode on Wayland, not native X11, Windows, macOS or Game mirroring mode. It uses
the existing Home Menu's nominal touch calibration; per-pad UIC calibration is
not applied here, so absolute accuracy may vary between GamePads.

![Optional Wayland touch mouse control](screenshots/desktop-touch-mouse.png)

On Linux with PipeWire, **Share system audio** sends the default PC output mix
to the GamePad speakers as 48 kHz stereo. It is enabled by default and can be
switched off or on while sharing. This includes other applications and system
sounds, even when only one window is shared; it does not capture the microphone
or mute the PC output. Start sharing to begin audio capture; stopping sharing
also stops audio. Video continues if system audio is unavailable. Toggle the
checkbox to retry after an audio-server failure. The capture queue is capped at
100 ms. The media client also buffers up to 100 ms of stereo sound. Other platforms do
not currently provide desktop audio capture.

![Optional system audio with desktop sharing](screenshots/desktop-system-audio.png)

Wayland requires PipeWire and a working ScreenCast portal backend supplied by
your desktop, including when Barista runs through XWayland. X11 offers monitor
and application-window selection directly, including on Qt 6.4 builds. Both the GUI and the system service must be built from a version
that supports desktop mode. Capture runs as your desktop user. The service
creates the mouse/keyboard device and accepts input only from the client that
owns the session; stale input and disconnects release held buttons and keys.

## Compatible applications

Start **Screen + controller** in Barista, then open the compatible app
under the same desktop account. Keep Barista running. Only one app can
use the connection at a time. If another app is listed on Home, disconnect
that app before switching.

For the local Cemu development build on `feature/libbarista`, open
**Options → General settings → Barista** and select **Connect to Barista**.
On Linux, leave the socket field blank to use the default. Windows finds
the session through the installed service. For controls, open **Input
settings**, emulate a Wii U GamePad and add **Wii U GamePad 1** from the
**WiiUGamePad** API.

The earlier [Cemu integration](https://github.com/BetaZay/Cemu) on
`barista-connector-prototype` and the [Azahar fork](https://github.com/BetaZay/Azahar)
use compatible connectors. Their settings may have different names. Azahar
supports 3DS screen layouts, touch, motion and the C-stick. These experimental
integrations are independent of the upstream projects.

App developers can use [libbarista](api/README.md) for media, input,
keyboard prompts and NFC. You only need the SDK when building an integration.

## Settings and support

Settings groups configuration in **General**, read-only connection details in
**Session info**, diagnostics in **Support**, and project information in **About**.
For failures or bug reports, see [troubleshooting and support logs](troubleshooting.md).

Connection errors offer **View details** to open Support directly and **Retry**
when another attempt is possible. Retrying a GamePad connection still asks for
Wi-Fi takeover confirmation. In Support, copied and saved reports include the
selected sanitized session log by default; select the failed session's log or
uncheck **Include selected session log** for a report of the current state only.
