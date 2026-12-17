# Installing and updating Barista

[Back to README](../README.md)

Barista uses `major.minor.build` versions, for example `0.1.147`. The build
counter increases across minor and major releases. Stable and Preview are
separate update channels; Stable promotions contain exactly the same packages
as the selected tested Preview.

## Availability

### Windows x64

Open **Settings → About** and choose **Stable** or **Preview**. Barista checks
daily unless you turn off automatic checks. Use **Check for updates** to check
immediately. Choose the offered update to download it. Barista verifies the
channel notice, release manifest, and installer using the Barista signing key
and checks the installer checksum. When ready, end any GamePad session and
choose **Close Barista and install**. Windows Installer upgrades the app and
service. Barista reopens after a successful upgrade.

Windows releases provide `BaristaSetup.exe`. Windows-only updates reuse the
installed guest immediately. When the Linux backend changes, Barista opens the
existing environment, applies the package included in the installer to a new
writable layer, and starts the updated service offline to verify it.
Barista offers **Download and create** for first setup, for the one-time
transition from older single-disk installations, and when the required Linux
environment changes (for example, a new Ubuntu image or driver snapshot).
Settings and saved GamePad pairings survive the upgrade. If you used an older
offline MSI and its updater expects another MSI, run `BaristaSetup.exe` from
the new release once. Subsequent updates use the online installer.

To remove Barista, reopen **BaristaSetup.exe** and choose **Uninstall**,
or select **Barista → Uninstall** in Windows **Settings → Apps → Installed apps**.
Windows removes the application, service, and packaged or generated Linux
environment. GamePad profiles remain available for a future installation.

### Linux

For the [Linux AppImage](appimage.md), download the new file and its detached
signature from GitHub Releases. Keep the GamePad service and AppImage versions
in sync. APT, DNF and Pacman do not replace a downloaded AppImage.

The signed Preview repositories are live. Stable becomes available when a
tested Preview build is promoted. Do not import an unverified key or disable
signature checks to work around an unavailable repository.

Initial package repositories support **Ubuntu 24.04, Fedora 44, Arch Linux, and
compatible derivatives, x86_64 only**. The installer recognizes derivatives
through `/etc/os-release`; for example, CachyOS uses the Arch package. Ubuntu
packages are not a promise of Debian compatibility.

## Moving to ProjectBarista

**Windows** — Open **Settings → About → Check for updates**. If the old feed
is unavailable, download `BaristaSetup.exe` for your current channel from
[ProjectBarista releases](https://github.com/ProjectBarista/Barista/releases)
and run it once. The upgrade keeps your settings and saved GamePad pairings.
The updated app checks the ProjectBarista feed.

**Linux** — Upgrading the app leaves your package manager's repository URL
unchanged. In the existing Barista entry, replace `https://betazay.github.io/Barista`
with `https://projectbarista.github.io/Barista`. Keep the rest of the URL,
the signing key, signature checks and `/etc/barista/update-channel` unchanged.

| Distribution | Repository file | Refresh and upgrade |
| --- | --- | --- |
| Ubuntu | `/etc/apt/sources.list.d/barista.sources` | `sudo apt update && sudo apt install --only-upgrade barista` |
| Fedora | `/etc/yum.repos.d/barista.repo` | `sudo dnf upgrade --refresh barista` |
| Arch | `/etc/pacman.d/barista.conf` or the existing `[barista]` section in `/etc/pacman.conf` | `sudo pacman -Syu` |

## Subscribe once

The installer detects the supported distribution, verifies the repository key's
full fingerprint, configures the native package manager, installs Barista, and
records the selected update channel.

Preview currently contains the latest tested build:

```sh
curl -fsSL https://projectbarista.github.io/Barista/install.sh | sudo sh -s -- preview
```

After a build has been promoted, use Stable instead:

```sh
curl -fsSL https://projectbarista.github.io/Barista/install.sh | sudo sh -s -- stable
```

The script runs as root because package-manager and repository configuration
require administrator access. You can inspect [install.sh](../install.sh) before
running it, or follow the manual steps below instead.

## Manual setup

Download `barista.asc` from <https://projectbarista.github.io/Barista/barista.asc>.
Inspect it with `gpg --show-keys --with-fingerprint barista.asc` and compare the
full primary-key fingerprint with Barista's published fingerprint:

```text
F800 6F0E 1A05 DF68 1278  EE05 5E51 F167 59FC 98B9
```

Keep signature verification enabled. These setup steps require
administrator privileges; the Barista GUI never does.

Choose `preview` until the first Stable promotion. After that, choose `stable`
or replace **every** occurrence with `preview`. Subscribe to only one channel.
Both use the same `barista` package name.

### Ubuntu 24.04

Install the verified ASCII public key as `/etc/apt/keyrings/barista.asc`, readable
by all users. Create `/etc/apt/sources.list.d/barista.sources`:

```text
Types: deb
URIs: https://projectbarista.github.io/Barista/apt/ubuntu/noble
Suites: stable
Components: main
Architectures: amd64
Signed-By: /etc/apt/keyrings/barista.asc
```

Then run `sudo apt update` and `sudo apt install barista`.

### Fedora 44

Install the verified key as `/etc/pki/rpm-gpg/RPM-GPG-KEY-barista`, then create
`/etc/yum.repos.d/barista.repo`:

```ini
[barista]
name=Barista Stable
baseurl=https://projectbarista.github.io/Barista/rpm/fedora/44/stable/x86_64
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-barista
```

Run `sudo dnf install barista`. Check the fingerprint again if DNF prompts to
import the key.

### Arch Linux

Import and locally trust only the verified Barista key:

```sh
sudo pacman-key --add barista.asc
sudo pacman-key --lsign-key F8006F0E1A05DF681278EE055E51F16759FC98B9
```

Add this section to `/etc/pacman.conf`:

```ini
[barista]
SigLevel = Required DatabaseRequired
Server = https://projectbarista.github.io/Barista/arch/stable/x86_64
```

Run `sudo pacman -Syu barista`. Use full system upgrades on Arch.

### Record the channel for notices

Create `/etc/barista/update-channel` containing just `stable` (or `preview`),
owned by root and readable by users. This records your repository subscription;
it does **not** configure the package manager by itself. Keep it in sync when
changing repository channels. Restart Barista after initial setup.

## Everyday updates

Use your normal system updater, or `sudo apt upgrade`, `sudo dnf upgrade`, or
`sudo pacman -Syu`. No repeated download or source rebuild is needed.

Barista checks once daily and shows a notice when your subscribed channel has
a newer build for your distribution. Settings → About includes a manual check
and a daily-check opt-out. Checks fetch a small public HTTPS manifest from
GitHub Pages; no application identifiers or analytics are sent. GitHub still
receives normal connection information such as your IP address.

An upgrade gracefully disconnects the GamePad and releases the Wi-Fi adapter
before files are replaced. Restart the GUI afterward. Pairing credentials and
settings remain intact; a session is never automatically reconnected by package
installation. Update notices do not grant installation privileges.

Returning from Preview to Stable does not automatically downgrade a newer
installed version. You can wait for Stable to catch up. Explicit downgrades are
an advanced operation and may require matching configuration compatibility.

## Migrating existing installations

For an existing downloaded package, quit Barista, stop its service once, add the
repository, and perform a normal package upgrade. The first repository-enabled
upgrade from older packages needs this precaution because older GUIs and Arch
packages do not contain the new upgrade protections.

For a source installation, check `type -a barista` first. A binary in
`/usr/local/bin` can shadow `/usr/bin/barista`. Stop the old service and use the
original build's `install_manifest.txt` to identify its installed files. Remove
only reviewed source-installed files, then install the package. Do not remove
`/var/lib/barista` or your user settings. Barista will not delete source installs
automatically. On Arch-based systems, `install.sh` can safely adopt Barista's
known, unowned `/usr` files during the first package installation; it never
overwrites a path owned by another package.

If an Arch update reports `barista-capture`, `capture-analysis/*.py`, or
`org.barista.capture-session.policy` as existing files, these may be left over
from installing the capture workflow with CMake. Check every reported path with
`pacman -Qo /path/to/file` and back up the files first. If all are unowned, retry
your original pacman command with an exact `--overwrite` argument for each
reported path, omitting its leading slash (for example,
`--overwrite usr/bin/barista-capture`). This lets the package take ownership.
Do not use `--overwrite '*'` or overwrite files owned by another package.
The installer includes the capture workflow in its source migration list;
already subscribed systems can use this one-time repair without changing their
repository configuration.

## Interrupted upgrades

If a package transaction fails, first finish or repair it with your distribution's
package manager. A temporary runtime service mask may remain to prevent starting
half-installed binaries. If `/run/barista-package-upgrade` remains **and no package
transaction is running**, after repairing installation run:

```sh
sudo systemctl unmask --runtime barista.service
sudo rmdir /run/barista-package-upgrade
sudo systemctl daemon-reload
```

Do not remove an administrator's unrelated service mask. Open Barista normally
afterward. Use Settings → Support if service shutdown or adapter cleanup failed.
