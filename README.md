# Barista

<p align="center"><img src="barista-logo.png" width="200" alt="Barista logo"></p>

Barista turns a Wii U GamePad into a wireless screen, controller and speaker
for your PC. It pairs the GamePad, runs its Wi-Fi connection, and streams to
it from compatible apps or your desktop.

Barista is experimental and is not affiliated with Nintendo.

## Which version do I need?

| | Linux | Windows | macOS |
|---|---|---|---|
| **Status** | Main platform | Preview | Interface only |
| **Install** | Signed APT, DNF or Pacman repository | `BaristaSetup.exe` | Build from source |
| **GamePad Wi-Fi** | Built-in or USB adapters that can host a 5 GHz access point | Dedicated USB adapter ([supported chipsets](#supported-usb-adapters)) | Not available |
| **Modes** | Screen + controller, Controller only, Desktop, Game mirroring | Screen + controller | — |
| **Updates** | Your system updater | In the app, **Settings → About** | — |

Every version needs a **5 GHz Wi-Fi adapter that Barista can take over** while
a session runs. Use Ethernet or a second adapter if you also need Internet.

## Linux

**[AppImage for x86_64](docs/appimage.md)** · Download the portable GUI and CLI
from [GitHub Releases](https://github.com/ProjectBarista/Barista/releases).
For GamePad access, use the matching installed service or the included optional
systemd extension. Run the AppImage as your normal desktop user.

Supported: Ubuntu 24.04, Fedora 44, Arch Linux and compatible derivatives
(such as CachyOS), x86_64.

```sh
# Preview (latest build)
curl -fsSL https://projectbarista.github.io/Barista/install.sh | sudo sh -s -- preview

# Stable
curl -fsSL https://projectbarista.github.io/Barista/install.sh | sudo sh -s -- stable
```

The installer checks Barista's signing key and sets up your package manager,
so updates arrive with your normal system updates.
[More about channels and manual setup](docs/updates.md) ·
[Move an existing installation to ProjectBarista](docs/updates.md#moving-to-projectbarista)

**First connection**

1. Open Barista from your app launcher as your normal user (not with `sudo`).
2. On **Home**, choose your Wi-Fi adapter and a mode.
3. Open **GamePads**, choose **Pair**, press SYNC on the GamePad and enter
   the symbols Barista shows.
4. Next time, just press **Connect GamePad** on Home.

Prefer the terminal? `barista --pair --interface wlan0` and
`barista --start --interface wlan0`. [Terminal commands](docs/user-guide.md#terminal-commands)

Running a firewall? Allow the [GamePad UDP ports](docs/troubleshooting.md#allow-gamepad-traffic-through-the-host-firewall)
on the GamePad adapter. No router changes are needed.

Adapter notes for built-in Realtek and Intel cards are in
[Wi-Fi compatibility](docs/hardware.md).

## Windows

Requires 64-bit Windows 11 with virtualization turned on in your firmware.

1. Download `BaristaSetup.exe` from the [latest release](https://github.com/ProjectBarista/Barista/releases) and run it.
2. Open Barista and choose **Download and create**. Barista downloads Ubuntu
   (about 1 GB) and builds its Linux environment on your PC. Backend updates
   reuse this environment and install their bundled Barista package offline.
3. Plug in a supported USB Wi-Fi adapter, then choose **Pair a GamePad**.
   Barista asks for administrator access to set up USB sharing.

Barista runs its radio software in a small Linux virtual machine and hands it
your USB adapter. You don't need WSL or any other VM software. If Windows asks
to enable Windows Hypervisor Platform or restart, do that, then reopen Barista.

On Windows, use **Screen + controller** mode with [Cortado](#compatible-apps).
To uninstall, run `BaristaSetup.exe` again and choose **Uninstall**, or use
Windows **Installed apps**.
[Full Windows guide](docs/windows-experiment.md)

### Supported USB adapters

The Linux environment includes drivers and firmware for:

| USB family | Chipsets with driver and firmware coverage | Example adapters |
|---|---|---|
| Realtek RTW88 | RTL8811AU, RTL8821AU, RTL8812AU, RTL8814AU, RTL8821CU, RTL8812BU, RTL8822BU | TP-Link Nano AC600, TP-Link T600UB Nano |
| Realtek RTW89 | RTL8852BU, RTL8852CU | TP-Link TX1800U Nano, TP-Link TXE70UH V1 |
| MediaTek | MT7610U, MT7612U | ASUS USB-AC50, Netgear A6210 |
| Ralink | RT5572 | TP-Link TL-WDN3200 |

The TP-Link Nano AC600 has paired and streamed to a real GamePad on Windows.
The others have driver coverage but still need hands-on testing. Retail models
can change chipsets between revisions, so match the chipset or USB ID.

**Built-in PCIe Wi-Fi is not supported on Windows.** Use one of the USB
adapters above.

## macOS

The interface and core build on macOS, but GamePad connections are not
available. See the [compiling guide](COMPILING.md).

## Compatible apps

These integrations are experimental and independent of the upstream projects.

- [Cortado](https://github.com/ProjectBarista/Cortado) is a Cemu fork with
  native libbarista support.
- [Azahar](https://github.com/BetaZay/Azahar) — existing connector builds
  can continue using the same local session.

See [connecting an app](docs/user-guide.md#compatible-applications).
For your own Linux or Windows integration, see the
[libbarista developer guide](docs/api/README.md) and
[SDK source](https://github.com/ProjectBarista/libbarista).

## Project status

Pairing, video and audio streaming, and controller input have worked with
real hardware. Video can show artifacts or lag, audio can stutter, and
reconnecting after a dropout needs work. Touch and motion need
more testing. Camera and microphone are not exposed to apps yet.

The GamePad NFC reader can scan a physical amiibo. In Cortado,
open the game's amiibo screen to scan automatically. When the game
saves, keep the same figure over the NFC mark until the save completes.
Barista reads the data back to verify the write.

## Help and community

- Something not working? Open **Settings → Support** in Barista and see
  [Troubleshooting](docs/troubleshooting.md).
- Join the [Barista Discord](https://discord.gg/HNhEUW2tWj) for help and updates.

## Documentation

- [User guide](docs/user-guide.md)
- [Install and update](docs/updates.md)
- [Windows guide](docs/windows-experiment.md)
- [Wi-Fi compatibility](docs/hardware.md)
- [Troubleshooting and support logs](docs/troubleshooting.md)
- [Compile from source](COMPILING.md)
- [Developer API](docs/api/README.md)
