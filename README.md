# Barista

<p align="center"><img src="barista-logo.png" width="220" alt="Barista logo"></p>

Use a Wii U GamePad as a wireless second screen, controller, and audio device
for your Linux desktop. Barista handles pairing and streaming, with a desktop
app for managing your GamePads and connections.

Barista is experimental software and is not affiliated with Nintendo.

## Features

- Pair a real Wii U GamePad and reconnect using saved credentials.
- Stream video and audio from compatible applications, with GamePad input.
- Use the GamePad as a controller through Linux `uinput`.
- Mirror a monitor or application window and navigate the desktop with the sticks and buttons.
- Use Game mirroring to play Steam and other PC games with standard controller input, without game-side AppHook integration.
- Type with a built-in GamePad touch keyboard, also available to applications through AppHook text prompts.
- Integrate other applications through [AppHook](docs/api/README.md).

## Requirements

On Linux, real GamePad connections require **a compatible 5 GHz Wi-Fi adapter**.
Barista temporarily takes over the selected adapter, so use Ethernet or a
second adapter if you also need Internet access.

Windows x64 builds offer online and offline installers. With online setup,
Barista downloads Ubuntu and builds the Linux environment on your PC before
the dashboard opens. The offline MSI includes a ready-built guest. Both support
a dedicated USB Wi-Fi adapter. The TP-Link Nano has been
tested with a real GamePad and Windows Cemu. macOS supports the portable UI
and core. [Windows setup](docs/windows-experiment.md) · [Wi-Fi compatibility](docs/hardware.md)

## Getting started

Signed repositories support Ubuntu 24.04, Fedora 44, Arch Linux, and compatible
derivatives such as CachyOS on x86_64. Choose one update channel:

Stable (recommended after the first Preview build is promoted):

```sh
curl -fsSL https://betazay.github.io/Barista/install.sh | sudo sh -s -- stable
```

Preview (available now):

```sh
curl -fsSL https://betazay.github.io/Barista/install.sh | sudo sh -s -- preview
```

The installer detects the supported distribution, verifies Barista's signing
key, and configures APT, DNF, or Pacman. Afterward, updates arrive through the
normal system updater. See [Package updates and release channels](docs/updates.md)
for manual setup and security details.

To build Barista yourself instead, follow the [compiling guide](COMPILING.md).

After installation:

1. Open Barista as your normal desktop user—never with `sudo` or `pkexec`.
2. Select your Wi-Fi adapter and confirm your country in **Settings → General**.
3. Open **GamePads → Pair a GamePad** and follow the instructions.
4. For a saved GamePad, use **Connect GamePad** on Home.

Prefer a terminal? Use `barista --list`, `barista --pair --interface wlan0`, or
`barista --start --interface wlan0`. Pairing and starting stay in the foreground;
Ctrl+C or `barista --stop` ends the CLI session. `barista-cli` provides the same
commands. See [terminal usage](docs/user-guide.md#terminal-commands).

If a host firewall is enabled, allow the [GamePad UDP ports](docs/troubleshooting.md#allow-gamepad-traffic-through-the-host-firewall)
on the selected Wi-Fi interface. Router port forwarding is not required.

See the [user guide](docs/user-guide.md) for pairing, play modes, and running
compatible applications. If something fails, open **Settings → Support** and
check the [troubleshooting guide](docs/troubleshooting.md).

## Community

Join the [Barista Discord server](https://discord.gg/HNhEUW2tWj) for help,
development discussion, and project updates.

## Compatible projects

Experimental integrations are available in these forks; they are not features
of or endorsements by the upstream projects:

- [Cemu](https://github.com/BetaZay/Cemu), branch `barista-connector-prototype`
- [Azahar](https://github.com/BetaZay/Azahar)

## Project status

Pairing, basic video/audio streaming, controller input, and AppHook have been
tested with real hardware. Video can still show artifacts or fall behind;
audio can stutter, and recovery needs improvement. Touch and motion need
broader testing. The engine's transport can turn the camera and microphone on
and decode what they send, but they are not yet exposed to applications. NFC
support is not implemented.

## Documentation

- [Install and update with APT, DNF, or Pacman](docs/updates.md)
- [Compile from source](COMPILING.md)
- [User guide](docs/user-guide.md)
- [Wi-Fi compatibility](docs/hardware.md)
- [Troubleshooting and support logs](docs/troubleshooting.md)
- [Developer API and application integration](docs/api/README.md)
