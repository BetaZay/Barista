# Compiling Barista

This guide is for contributors and people who deliberately want a source build.
For a normal installation that receives updates through APT, DNF, or Pacman,
use the [signed package repositories](docs/updates.md) instead.

For the native Windows build and hardware-free guest check, follow
the [Windows experiment guide](docs/windows-experiment.md).

Barista has two build layers:

- The portable Qt 6 UI/core can build without the GamePad radio engine.
- The full GamePad implementation is currently Linux-only. It builds the
  pinned Vanilla GamePad hostapd fork and bundled DRC x264 encoder as part of
  the normal build.

## Prerequisites

CMake looks for an installed **libbarista 0.3** package, then fetches the
[pinned SDK source](https://github.com/ProjectBarista/libbarista/tree/14084f95f202e1a6c737f15be3f8a0c26e8318e6)
with Git if the package is absent. Linux builds need the SDK engine component.
For offline development or to override an installed package, pass
`-DLIBBARISTA_SOURCE_DIR=/absolute/path/to/libbarista` at configure time.
Source builds link the SDK statically.

Install a C++20 compiler, CMake 3.20 or newer, Ninja, Git, Python 3, Qt 6 Core/
Widgets/Network/DBus/Svg/Multimedia development packages (Qt 6.4 or newer),
OpenSSL development headers, FreeType development headers for the GamePad UI,
PipeWire and XCB/XFixes development headers on Linux, and the `libnl` development packages
required by hostapd. On Linux, `pkcheck`,
`modprobe`, and (for the default systemd integration) `systemctl` must be
available for the full service build.

Package names vary. On Debian/Ubuntu-like distributions the relevant package
families are commonly `build-essential`, `cmake`, `ninja-build`, `git`,
`python3`, `qt6-base-dev`, `qt6-svg-dev`, `qt6-multimedia-dev`,
`libpipewire-0.3-dev`, `libxcb1-dev`, `libxcb-xfixes0-dev`, `libfreetype-dev`, `libssl-dev`,
`libnl-3-dev`, and
`libnl-genl-3-dev`. Install the matching Qt 6 DBus development package if your
distribution splits it out.

The first full build clones the pinned Vanilla hostapd source, so it needs
Internet access. Barista builds the fork with
`CONFIG_TENDONIN=y`, the ported `0007` HT-advertisement patch (HT
capabilities, A-MPDU, RIFS, and omission of Extended Capabilities and Supported
Operating Classes), `0014` for a bounded regulatory scan retry after an AP-mode
channel-selection failure, and `0015` for Nintendo WPS discovery. The latter restores
Nintendo vendor IEs, WPS 1.0 advertisements, registrar method bits and receive
parsing that the fork's encryption support alone does not provide. Other legacy
patches in `third_party/hostapd-drc/patches/` remain inactive. CTest exercises the
dependency's WPS encoding and parsing with and without `CONFIG_TENDONIN` using
no radio hardware. A mock-driver test also exercises the regulatory scan helper.
Physical pairing and adapter coverage still need hardware
testing. Rebuild and reinstall the bundled hostapd along with Barista when
updating these patches; replacing only the engine does not update hostapd.
The DRC x264 source is bundled.

Existing build directories retain their old CMake cache values. To switch one
to the replacement, explicitly set the repository and commit:

```sh
cmake -S . -B build \
  -DDRC_HOSTAPD_REPOSITORY=https://github.com/vanilla-wiiu/drc-hostap.git \
  -DDRC_HOSTAPD_TAG=a2f705daa143791180754100194c91714f7e8801
```

## Development build

From the repository root:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The build produces `build/app/barista`, `build/app/barista-cli`,
`build/app/barista-service`, the engine, and test tools. Both `barista --help`
and `barista-cli --help` work without a display. See the
[terminal commands](docs/user-guide.md#terminal-commands) for usage.
A development build deliberately refuses to let the GUI launch
writable binaries with root privileges; install the project before trying a
real radio session.

### Monitor clock compatibility trial

Package builds explicitly enable `BARISTA_EXPERIMENTAL_MONITOR_CLOCK=ON` for
the monitor receive-delay estimator trial. Ordinary source builds default to
OFF, preserving the latest-sample clock as a comparison. Set the option
explicitly when using an existing build directory, since CMake caches it.
The trial applies only to the monitor clock; direct AP-register and sysfs
clock paths are unchanged. Its support-log marker is
`Media clock experiment: least-delay monitor estimator`.

The working local USB comparison showed no reported visual regression. This
does not establish compatibility with adapters that previously produced no
video. See [the experiment report](docs/gamepad-recovery-experiment.md) for
measurements and limitations. Package users should receive the trial through
their Preview subscription once that build is published, without applying
source patches or replacing package-owned engine files manually.

## UI/core-only build

This is useful for UI work or non-Linux development:

```sh
cmake -S . -B build-desktop -G Ninja -DBARISTA_BUILD_ENGINE=OFF
cmake --build build-desktop --parallel
ctest --test-dir build-desktop --output-on-failure
```

It does not provide Wi-Fi pairing, radio streaming, or a virtual controller.

Desktop sharing on Wayland needs PipeWire and a ScreenCast portal backend for
your desktop environment. X11 supports monitors and application windows on
Qt 6.4 and newer. A full installed build supports desktop mode; see
the [desktop controls and source selection](docs/user-guide.md#desktop-mode).
For an optional capture-only check on your logged-in Wayland desktop, run
`build/app/barista_portal_test --live` and choose a source in the system picker.
It exits after receiving a frame or after 60 seconds. CTest uses a private mock
portal and never opens the picker.

Install Xvfb and xauth to include the isolated X11 monitor/window streaming
tests in CTest (`xvfb`/`xauth` on Debian or `xorg-server-xvfb`/`xorg-xauth` on
Arch). The suite exercises modern Qt capture and the Qt 6.4 fallback without
accessing the desktop display or a GamePad.

## Install on Linux

Installing directly with CMake does not subscribe the machine to Barista's
package repositories and will not provide automatic system-package upgrades.
Prefer the [packaged installation](docs/updates.md) unless you are testing local
source changes.

Choose a prefix and use the normal CMake install step:

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-release --parallel
sudo cmake --install build-release
```

Installation places the desktop file, D-Bus activation service, polkit policy,
root-owned engine, and the GamePad hostapd together. Open Barista as the
regular desktop user; do not start the GUI with `sudo` or `pkexec`.

The default CMake prefix is `/usr/local`. If you use that prefix, launch
`/usr/local/bin/barista`; `/usr/bin/barista` may still be an older packaged
version. Fully quit any running Barista before launching the new binary,
because a second launch forwards to the existing window. Always set
`-DCMAKE_BUILD_TYPE=Release` when installing for a physical GamePad session.

### Using runit instead of systemd

Configure the full Linux build with `-DBARISTA_INIT_SYSTEM=runit`. This does not
require `systemctl`; it installs a runit service in `/etc/sv/barista` and routes
D-Bus activation through `sv start`. The service's readiness check waits for
its system D-Bus name. Official repository packages still use systemd; use a
source build or a CPack package configured for runit on a runit distribution.

```sh
cmake -S . -B build-runit -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
  -DBARISTA_INIT_SYSTEM=runit
cmake --build build-runit --parallel
ctest --test-dir build-runit --output-on-failure
sudo cmake --install build-runit
```

Enable the distribution's system D-Bus, NetworkManager, and polkit services
first. Barista checks NetworkManager over D-Bus and reports an actionable error
if it is absent; it does not try to start it using systemctl. The `uinput`
module is still loaded through `modprobe` when needed.

Enable Barista by linking its service directory into your distribution's active
runit service directory. For example, on a system using `/var/service`:

```sh
sudo ln -s /etc/sv/barista /var/service/barista
sudo sv -w 10 start /etc/sv/barista
```

Use your distribution's actual active directory (some use `/run/runit/service`
or `/service`). `BARISTA_RUNIT_SERVICE_DIR` changes the installed definition
directory, and `BARISTA_RUNIT_SV` changes the installed `sv` executable path
(default `/usr/bin/sv`). Both are configure-time paths; `sv` need not be
installed on the build machine. The target needs `sv`, `dbus-send`, and the
standard shell utilities. Keep these helpers and service definitions root-owned.

The run script creates the runtime, state, and log directories with the required
permissions and executes the privileged service directly, so runit supervises
the daemon. Stop it with `sudo sv -w 30 stop /etc/sv/barista`. CPack's runit
upgrade hooks stop it, block D-Bus activation during replacement, and restore
the service only if it was running beforehand. A restarted service remains idle;
it does not reconnect the GamePad. For manual CMake reinstalls, stop the service
first and start it afterward. Disabling it permanently also requires removing
its link from the active directory; opening the GUI can otherwise start it again.

Automated tests simulate activation, readiness, directory permissions, and
upgrade success/failure without root or another operating system. A booted runit
system and real GamePad remain necessary to confirm distribution integration
and hardware behavior.

### Using OpenRC instead of systemd

Use `-DBARISTA_INIT_SYSTEM=openrc` for an OpenRC service in `/etc/init.d/barista`:

```sh
cmake -S . -B build-openrc -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
  -DBARISTA_INIT_SYSTEM=openrc
cmake --build build-openrc --parallel
ctest --test-dir build-openrc --output-on-failure
sudo cmake --install build-openrc
sudo rc-update add barista default
sudo rc-service barista start
```

The service uses OpenRC's `supervise-daemon` and the same directory launcher as
runit. It requires the `dbus` service and orders enabled NetworkManager and
polkit services before Barista. Enable those services using your distribution's
names first (`NetworkManager` or `networkmanager`, for example). Barista still
checks NetworkManager through D-Bus before starting a GamePad session.

D-Bus activation calls `rc-service --ifnotstarted barista start` and waits for
Barista's system bus name before returning success. CPack's OpenRC upgrade hooks
block activation and manual starts during replacement, stop a running service,
and restore only a previously running service. Crashed or transitional service
states abort the upgrade with a diagnostic. Restoring the service leaves it
idle. Stop it with `sudo rc-service barista stop`; for manual CMake reinstalls,
stop it first and start it afterward.

Configure `BARISTA_OPENRC_SERVICE_DIR`, `BARISTA_OPENRC_RUN`, and
`BARISTA_OPENRC_RC_SERVICE` if the target uses paths other than `/etc/init.d`,
`/sbin/openrc-run`, and `/sbin/rc-service`. OpenRC tools are required on the
target, not the build machine. The target also needs `dbus-send` and standard
shell utilities. Official repository and Arch PKGBUILD builds remain systemd
builds; use source installation or CPack for this option.

Tests simulate OpenRC status codes, service dependencies, activation readiness
and timeouts, and upgrade recovery. A booted OpenRC distribution, privileged
service lifecycle, and physical GamePad have not been tested by these simulations.

Installed builds keep shareable per-run, per-pairing-cycle, and maintenance logs in
`/var/log/barista/support`. Settings → Support can view these files and create a
support report without elevated privileges. Raw engine logs are kept separately
under `/var/log/barista/private`, remain root-only, and may contain network or
pairing details.
Before testing a GamePad, close tools that own the selected Wi-Fi adapter and
prefer Ethernet or a second adapter for Internet access. Barista will warn
before it takes the adapter over.

## Native packages

Configure a release build with `/usr` as its prefix before invoking CPack:

```sh
cmake -S . -B build-package -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-package --parallel
```

On Debian-family distributions, generate a `.deb` with:

```sh
cpack --config build-package/CPackConfig.cmake -G DEB -B dist
```

To build the [x86_64 AppImage](docs/appimage.md) from that tested DEB on
Ubuntu 24.04, also install `qt6-wayland desktop-file-utils patchelf squashfs-tools curl`.
Use the same numeric version as the CMake build (the default local build is
`$(cat VERSION).0`). Run as a regular user, with Xvfb and D-Bus available.

```sh
version=$(sed -n 's/^version=//p' build-package/build-info)
bash packaging/appimage/build.sh dist/barista-x86_64.deb dist
bash packaging/appimage/test.sh "dist/Barista-$version-x86_64.AppImage" "$version" build-package/app/barista_cli_test
```

The builder checks SHA-256 pins for linuxdeploy, the Type 2 runtime and its
license. For offline builds set `BARISTA_APPIMAGE_TOOLS` to a directory with
the three files named in [build.sh](packaging/appimage/build.sh). The checks
cover the actual AppImage, an extracted directory with spaces, the CLI on a mock
bus, X11, the offscreen GUI and the bundled service image. They require no Wi-Fi
adapter, FUSE mount or host installation.

On RPM-family distributions, install `rpm-build` and generate an RPM with:

```sh
cpack --config build-package/CPackConfig.cmake -G RPM -B dist
```

On Arch Linux, install the `makedepends` listed in
`packaging/arch/PKGBUILD`, then run as a regular user from the repository root:

```sh
BARISTA_SOURCE_DIR="$PWD" makepkg --force -p packaging/arch/PKGBUILD
```

Official builds use `major.minor.build` versions. The globally increasing build
number is assigned by CI; local source builds default to build `0` unless a
version is supplied at configure time.

The GitHub **Continuous** workflow runs the required checks and publishes
successful `main` builds to the Preview repositories. A Stable release promotes
those exact tested packages without rebuilding them. Preview and Stable are
update channels, not additional parts of the version number. See the [CI
guide](docs/ci.md) for PR checks and release behavior.
