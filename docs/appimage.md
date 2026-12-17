# Barista AppImage for Linux x86_64

Download `Barista-<version>-x86_64.AppImage` and its matching `.AppImage.asc`
from the same [GitHub release](https://github.com/ProjectBarista/Barista/releases).
Preview and Stable use the same tested file for a given build. Releases before
AppImage support do not have this download.

The AppImage contains the GUI, CLI, Qt plugins for X11 and Wayland, and an
optional system image for the privileged GamePad service. It targets modern
x86_64 Linux desktops with glibc 2.39 or newer (Ubuntu 24.04 baseline), normal
desktop graphics libraries and PipeWire. Start it as your **regular user**.
It never installs anything automatically.

## Verify and launch

In a folder containing just the downloaded AppImage and its signature, run
the following commands in Bash. Verify the public key against the
[published fingerprint](updates.md) before using it. Stop on any error.

```bash
(
    set -eu
    files=(Barista-*-x86_64.AppImage)
    test "${#files[@]}" = 1
    image=${files[0]}
    keyring=$(mktemp -d)
    trap 'rm -rf -- "$keyring"' EXIT
    curl -fsSL https://projectbarista.github.io/Barista/barista.asc -o "$keyring/barista.asc"
    fingerprint=$(gpg --homedir "$keyring" --show-keys --with-colons "$keyring/barista.asc" |
        awk -F: '$1=="fpr" {print $10; exit}')
    test "$fingerprint" = F8006F0E1A05DF681278EE055E51F16759FC98B9
    gpg --homedir "$keyring" --import "$keyring/barista.asc"
    gpg --homedir "$keyring" --verify "$image.asc" "$image"
    chmod +x "$image"
    "./$image" --version
)
```

After a successful check, set `image` to the filename in the same folder.

```bash
image=$(echo Barista-*-x86_64.AppImage)
"./$image"
```

Use `"./$image" --help` for the CLI or `"./$image" --appimage-extract-and-run`
if FUSE is unavailable. Close any other Barista window and tray instance first.

## Connect a GamePad

Wi-Fi and input device access require a system service of the **same version**
as the AppImage. Use one of the following options.

### Already using a native package

The [native package](updates.md) installs the service and its access policies.
Use the AppImage matching the version in `/usr/share/barista/build-info`.
D-Bus starts the service on demand. No extension or re-pairing is needed.

### Optional systemd extension

On a system **without a native Barista installation**, administrators can
use the included read-only `barista.raw` instead. This is an experimental
option for systemd hosts supporting [systemd-sysext](https://man7.org/linux/man-pages/man8/systemd-sysext.8.html)
with SquashFS and system extension activation at boot. The host still needs
system D-Bus, polkit with a desktop authentication agent, udev, NetworkManager,
kmod, iproute2, iw and a [compatible adapter](../README.md#linux).
Use a native package if the distribution does not support this configuration.

System extensions overlay files under `/usr` with system privileges. Only use
a verified AppImage in a fresh private folder. The overlay can make `/usr`
read-only, so prefer native packages on systems where a package manager writes
there. Check for conflicting installs
with `systemd-sysext status` and `systemctl cat barista.service`. Do not overlay
a native installation or replace a mounted image in place.

```bash
"./$image" --appimage-extract barista.raw
sudo install -D -o root -g root -m 0644 squashfs-root/barista.raw /var/lib/extensions/barista.raw
```

Reboot with your distribution's system extension support enabled. Check
`systemd-sysext status` for `barista` and `"./$image" --status` for service
availability. The extension supplies only the service, radio tools, private
libraries, assets and policies. It does not start a GamePad session on boot.

## Updates and removal

Download and verify the new AppImage manually. With a native installation,
update the service through your package manager. With the extension, end any
session and close Barista. Extract the new verified image in a fresh directory,
install it as `/var/lib/extensions/barista.raw.new`, rename it to
`barista.raw` in the same directory and reboot. Renaming leaves the old mounted
file intact until reboot. Keep a copy of the old AppImage for rollback.

To remove the extension, stop any session, quit Barista, remove only the
`/var/lib/extensions/barista.raw` file you installed and reboot. This leaves
saved pairings alone. Delete the AppImage like any other downloaded file.
