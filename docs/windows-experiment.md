# Windows experiment

The native Qt frontend controls the Linux radio backend through the installed Windows service. Select the dedicated USB Wi-Fi adapter in Settings, set the country where you operate it, and use the normal pairing screen. Built-in PCIe Wi-Fi appears in the inventory. This backend can forward USB adapters.

## USB Wi-Fi coverage

All compatible adapters now use the same [video setting](user-guide.md#gamepad-video)
as native Linux. The default skips scheduled keyframes and still honors
GamePad recovery requests immediately. The Windows service passes the
preference to the guest when starting or pairing. Update the frontend,
service and guest together to use the new option.

In the [physical comparison](gamepad-recovery-experiment.md), this reduced
missing picture intervals on the TP-Link Nano. Occasional tears remained
under higher load. Results for other adapters need physical verification.

The TP-Link Nano AC600 (`2357:011e`, RTL8821AU) has paired, reconnected and
streamed to a physical GamePad on Windows. The Ubuntu guest also includes
drivers and firmware for these families from [Vanilla’s compatibility list](https://github.com/vanilla-wiiu/vanilla/wiki/Wireless-Compatibility).
Match the chipset or USB ID when comparing adapters. Retail models can have
different hardware revisions.

| Family | Chipsets covered by the guest check | Example from Vanilla |
| --- | --- | --- |
| Realtek RTW88 USB | RTL8811AU/8821AU, RTL8812AU, RTL8814AU, RTL8821CU, RTL8812BU/8822BU | TP-Link T600UB Nano (RTL8821CU) |
| Realtek RTW89 USB | RTL8852BU, RTL8852CU | TP-Link TX1800U Nano and TXE70UH V1 |
| MediaTek USB | MT7610U, MT7612U | ASUS USB-AC50 and Netgear A6210. Vanilla reports disconnects and dropped frames on the A6210. |
| Ralink USB | RT5572 | TP-Link TL-WDN3200 |

CI checks the USB drivers and firmware files in the finished guest disk.
Each new hardware revision still needs physical pairing, reconnect and
streaming tests on Windows.

## Installing on Windows

Windows supports in-app updates under **Settings → About**. To uninstall,
reopen **BaristaSetup.exe** and choose **Uninstall**, or use Windows Installed
apps. [Windows update channels and removal](updates.md#windows-x64)

For **online setup**, run `BaristaSetup.exe`, open Barista, and choose **Download and create**. Allow about 1 GB of downloads on first setup. The window shows three steps.

1. **Downloading Linux environment** fetches the pinned Ubuntu image or reuses the cached download.
2. **Creating Linux environment** verifies the image and prepares a virtual disk on this PC.
3. **Setting up Barista in Linux** installs the service and wireless drivers, then starts the service to check that it responds.

The detail beneath the current step shows what is happening. A percentage appears when setup can measure that operation. You can cancel setup and reopen Barista to try again. The installer uses the .NET Framework supplied with Windows 11. [Windows runtime](https://learn.microsoft.com/en-us/dotnet/framework/install/on-windows-and-server#windows-11)

On **first launch**, Barista checks Windows Hypervisor Platform and offers USB support for a dedicated adapter. If Windows needs a restart, restart when convenient, then reopen Barista. The Windows service creates the private GamePad state on first use, boots the Linux backend, checks that its radio engine is ready, and shuts the guest down. Existing pairing data is reused. The radio is selected and shared when you start a GamePad session.

Windows-only updates reuse the existing guest. On the first launch after a
backend update, Barista automatically applies the installer’s bundled Debian
package and bridge scripts to a new writable layer over the existing Linux
environment. It boots and checks that layer offline before using it. The
separate pairing disk is attached only when starting a user session or checking
that user’s backend. An installation created before layered updates requires
one new environment. Later full setups are needed when the base is missing or
the Ubuntu, dependency, or bootstrap requirements change.

Setup uses the Windows account running the elevated Barista frontend. If you enter another account's administrator credentials at the Windows prompt, the service uses that administrator's GamePad profile.

Guest startup requires x64 Windows, firmware virtualization and Windows Hypervisor Platform. **Settings → Support → Set up Windows hypervisor** or `barista-cli.exe --prepare` checks the feature and requests elevation to enable it if needed. The command leaves restart timing to the user. WSL and separate VM setup are unnecessary.

From the package root:

```powershell
bin\barista-cli.exe --interfaces
bin\barista-cli.exe --diagnostics
bin\barista-cli.exe --status
```

Opening the installed Barista frontend requests administrator access for USB setup.
On a fresh installation, choose **Pair a GamePad**. Wait for the symbols before
pressing SYNC. The window shows USB preparation and guest startup while the
radio comes online. On the development PC, a cold start took 54 seconds from
the pairing request to the symbol prompt. Once enrolled, use **Connect GamePad**.
Barista takes over a disconnected USB radio selected by the user. A share created
for a frontend session is released on stop. An existing share stays owned by its
creator. The command-line client also supports explicit `--share` and `--unshare`
with an adapter GUID.

The Windows service runs as LocalService. It checks the calling account, validates the
selected adapter against usbipd and the physical Windows interface, and starts a
WHPX guest on demand. The guest owns the Linux D-Bus session and executes the
pair, start, status and stop requests over virtio serial. It writes pairing data to a
64 MiB state disk per Windows account. The packaged Ubuntu system disk is ephemeral.
`--status` reports host readiness when the guest is idle. `--check-guest` exercises the Linux status path. `--initialize-guest` runs the installed service's per-account first-launch check with the radio disconnected.

The online installer includes the signed x64 usbipd-win 5.3.0 installer. **Settings → Support → Set up USB support** reuses a compatible installation or installs the upstream USB server and driver with Windows elevation. Barista applies no custom firewall rules. The upstream installer creates an inbound rule for local subnets. Setup leaves all devices unshared on a fresh installation. [Upstream release and sources](https://github.com/dorssel/usbipd-win/releases/tag/v5.3.0)

## Cortado on Windows

Connect the saved GamePad in **Screen + controller** mode. In
[Cortado](https://github.com/ProjectBarista/Cortado), select **Options → General
settings → Barista → Connect to Barista**. For button and stick input, add
**Wii U GamePad 1** from the **WiiUGamePad** API to Cortado's emulated Wii U
GamePad in **Input settings**.

The native Windows client uses [libbarista](api/README.md) to discover the
owning user's service session at `barista://local`. The radio still runs in
the managed Linux guest. Prior connector builds remain compatible and may
label the option **Enable Barista GamePad bridge**.

In an earlier connector test on the development PC, the installed guest
reconnected the saved GamePad on the TP-Link Nano after an MSI upgrade.
Cemu 2.8 loaded HTButtonTester 2.2 and the
physical pad displayed the tester's live OSScreen output. Pressing A registered
in the tester and the HOME menu displayed its labels. A separate cold boot of
the release guest rendered both Jost weights. Closing the tester kept the pad
connected. Cemu then launched The Wind Waker HD using Vulkan, reported 30 FPS
on the PC, and reconnected. The GamePad showed the game and played its
stereo audio at the correct pitch after Cemu used two channels for
the 48 kHz stream when the local GamePad audio device was disabled.

During playback, `barista-cli.exe --diagnostics` and **Settings → Support**
include the latest guest encoder timing and UDP transport counters when the
Linux service has produced a sample. In nine five-second Wind Waker samples
the guest encoded 2,613 frames and none exceeded the 16.7 ms encode budget.
Cemu reported 30 FPS for the title while the guest encoded the GamePad stream
at about 58 frames per second.

### Investigating a guest freeze

The Windows guest boots with `nousershstk` to work around
[QEMU WHPX issue 5031](https://gitlab.com/qemu-project/qemu/-/work_items/5031).
On affected systems, activating a user shadow stack can cause a page fault
in `systemd` and a kernel panic. Cemu may continue playing while the GamePad
picture and controls freeze. The time to failure varies.

This disables one return-address protection inside the managed Ubuntu guest.
Windows and native Linux installations keep their existing security settings.
An offline backend update applies the same GRUB setting to existing compatible
environments. At startup Barista checks the kernel command line and verifies
that `user_shstk` is absent from `/proc/cpuinfo`.

An administrator can enable serial diagnostics for the next guest session by
creating an empty `capture-kernel` file next to that Windows account's
`pairings.raw`. From an elevated PowerShell running as the affected user:

```powershell
$sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$profileDir = Join-Path "$env:windir\ServiceProfiles\LocalService\AppData\Local\barista-host\users" $sid
New-Item -ItemType File -Path (Join-Path $profileDir 'capture-kernel') -Force
```

After starting the next session, read `kernel-diagnostics\kernel.log` under
that same directory. The previous 64 KiB is retained in `kernel.log.1`; the
two files occupy up to 128 KiB per Windows account. The host records recognized
kernel faults, stack symbols, and driver errors. An independent guest process
writes its monotonic uptime every five seconds. Each heartbeat includes its
Windows UTC receipt time. Continuing heartbeats while control calls time out
show that Linux userspace can still run. A gap establishes silence on this
diagnostic path. It cannot identify the cause by itself.

When Linux exposes virtio port statistics, each heartbeat is followed by
records for the available `control`, `usb` and `media` ports. Check for fresh
timestamps and increasing counters while playing before relying on a trace.
The `guest` and `host` flags indicate open endpoints. The `full` flag samples
the guest's outbound queue. Cumulative byte counts are from Linux's
perspective. `tx` goes to Windows, `rx` comes from Windows, and `discarded`
counts discarded input. These counters cannot establish radio delivery.

During a freeze, compare several samples while a status request is pending.
If `usb` stops advancing while `control` and `media` advance, investigate
the USB relay and radio. If `control` receives bytes but sends no reply,
check the guest command handler and Linux service. If all three stop
together, check whether the serial heartbeat continues and look for a
kernel stack. Idle ports can legitimately have unchanged counters.

Remove `capture-kernel` before the next session to turn capture off. The
retained logs can be read or removed by an administrator after the guest exits.

For SDK builds, compare [client statistics](api/media.md#connection-and-recovery)
with the guest's `Video encode timing` and `Media UDP` diagnostics. The
guest counts complete frames handed to its local socket separately from
encoder attempts and format-only recovery ticks. Neither the client nor
the guest can establish display latency. Measure that by observing a
button press and the screen together.

Wind Waker on the RTX 4060 supplied an 854×480 packed 10-bit GamePad surface.
The Windows client preserves its 854 visible columns and pads the ten hidden
columns of the encoded frame. On four consecutive title-screen pictures the
corrected input preserved every visible luma sample before encoding. The
release encoder's decoded output measured 36.74 dB pooled luma PSNR against
that input. Clouds and fine lettering lost detail in the offline decode of
these title-screen frames.

Encoding those same four Wind Waker frames at QP28 improved luma PSNR by
3.0–3.3 dB per frame against Cemu's original picture. The encoded pictures
totaled 72,282 bytes at QP28 and 47,609 bytes at QP32. These measurements
come from decoding the encoded frames locally, before transmission to the pad.
The QP28 trial MSI reconnected the saved GamePad on the Nano and resumed the
same running Wind Waker process. Across eight live timing samples, all 2,319
frames encoded within 16.7 ms, with a maximum of 8.54 ms. The guest reported
zero UDP send errors and 165 resync requests by the end of the observation.

## Build the host

The Windows build uses the pinned libbarista 0.3.0 source if no SDK package
is installed. For local development pass `-DLIBBARISTA_SOURCE_DIR=<path>`
when configuring CMake. Use the same SDK sources for the Linux guest package.
Building the Windows host alone leaves the installed guest engine unchanged.

Use a Visual Studio 2022 x64 developer PowerShell, the Windows SDK, CMake, Ninja and the Qt 6 MSVC kit with Widgets, Network, SVG and Multimedia. The reference build used Qt 6.8.3. Point `Qt6_ROOT` at the kit directory.

```powershell
cmake -S . -B build-win-offline -G Ninja -DCMAKE_BUILD_TYPE=Release "-DQt6_ROOT=$env:Qt6_ROOT"
cmake --build build-win-offline
$env:PATH = "$env:Qt6_ROOT\bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$env:Qt6_ROOT\plugins"
ctest --test-dir build-win-offline --output-on-failure
cpack --config build-win-offline/CPackConfig.cmake -C Release -G ZIP -B build-win-offline/release
```

Pass `-DBARISTA_USBIPD_MSI=<path to usbipd-win_5.3.0_x64.msi>` to include the optional dependency. CMake checks the upstream SHA-256. For an MSI, use CMake 3.30+ and WiX 4 with its matching UI extension, then select `-G WIX` in the CPack command. Continuous builds the guest from the same run's Linux package, cold-boots it, runs the Windows native tests, checks the MSI contents, and exercises installation and removal. Pairing, WHPX playback and driver qualification use physical Windows hardware. [Windows CI and releases](releasing.md#windows-ci-and-releases)

## Build an offline fixture for local testing

To test a guest disk locally, use the Debian package built and tested from the
same commit as the Windows binaries. Set `$deb` to the package path and
`$debVersion` to its full Debian version (including `-1`). Take the base image
digest and Ubuntu APT snapshot from the pinned provisioning configuration.
[Guest image and APT snapshot](../packaging/windows/guest/base.json)

```powershell
python scripts/windows-guest-smoke.py --base C:/images/noble.img --sha256 $digest --package $deb --package-version $debVersion --apt-snapshot $snapshot --gamepad-qp 28 --output build-win-offline/guest/provision --standalone build-win-offline/guest/guest.qcow2
```

This checks the flattened disk through the same private control channel the
Windows service uses, with a fresh state volume and networking disabled. The
following procedure exercises the older published Linux Stable fixture.

1. Obtain a Canonical Ubuntu 24.04 amd64 cloud image and its signed SHA256SUMS. Verify the manifest with Canonical's cloud image keyring and supply the verified image digest to the script. The reference base digest was `04e8f2461a16a44e78a370284471f29616cdd9baf1893df25807b71f985b6c94`. [Ubuntu cloud images](https://cloud-images.ubuntu.com/noble/)
2. On the developer machine, use Python 3.11+, pycdlib, QEMU for Windows and WHPX. The first boot uses outbound networking to install the signed Barista Stable package, Ubuntu HWE kernel, firmware and USB/IP tools into a fresh overlay. The second boot disables networking, loads the USB/IP, RTL8821AU and MediaTek MT76x2U drivers, starts the real service and calls GetStatus. Both boots power off. Logs and the writable test disk stay under the newly created output directory.

```powershell
python scripts/windows-guest-smoke.py --base C:/images/noble.img --sha256 $digest --output build-win-offline/guest/radio
& "$env:ProgramFiles/qemu/qemu-img.exe" convert -c -O qcow2 build-win-offline/guest/radio/guest.qcow2 build-win-offline/guest/radio/standalone.qcow2
cmake -S . -B build-win-offline "-DBARISTA_WINDOWS_GUEST=$PWD/build-win-offline/guest/radio/standalone.qcow2" "-DBARISTA_WINDOWS_QEMU=$env:ProgramFiles/qemu"
cmake --build build-win-offline
cmake --install build-win-offline --prefix "$PWD/build-win-offline/standalone"
build-win-offline/standalone/bin/barista-cli.exe --status
cpack --config build-win-offline/CPackConfig.cmake -C Release -G WIX -B build-win-offline/release
```

The flattened disk can move independently of its downloaded base. The fixture includes Ubuntu's virtual HWE kernel and the Realtek and MediaTek firmware packages. The offline check resolves USB ID `2357:011e` to the driver and verifies firmware files for both driver families. The legacy fixture uses the signed packages available at provisioning time. Remaining release work includes publishing third-party notices and source materials, and exercising install, update and rollback on clean Windows Home and Pro PCs.

## Observed on the development PC

Windows identified the TP-Link Nano USB (`2357:011e`, driver `1030.38.712.2019`) and built-in Realtek RTL8852BE PCIe (`10ec:b852`, driver `6001.15.162.1`). QEMU 10.1.0 with WHPX booted kernel `7.0.0-44-generic`. The Windows CLI received API version 3, service version 0.1.74, phase `idle`, and false for both running and connected. QEMU emitted an interrupt-injection warning during boot. A provisioning shutdown also logged an MSR warning. Measure timing on a real GamePad before making latency or reliability claims. [Next hardware and release tests](windows-release-plan.md)


## Physical pairing trial on Windows

The Windows trial runner reached the Linux service's `pairing` phase on a TP-Link Nano
(`2357:011e`, rtw88_8821au) in the US and displayed the four symbols. The engine enters
this phase after hostapd acknowledges its WPS PIN request. A forwarded USB radio keeps
the same control socket open for up to 60 seconds per request. On this PC, the old
one-second wait repeatedly discarded the socket before a reply arrived.

On the development PC, from the Barista checkout with Python available and the
Nano disconnected from Windows Wi-Fi, run:

```powershell
python scripts/windows-radio-trial.py --disk build-win-offline/guest/nano.qcow2 --busid 1-9 --share --pair --country US
```

Check the bus ID in `usbipd list` after moving the adapter. At the symbol prompt,
press SYNC on the GamePad and enter the pattern shown by that run. The trial stops
after a connection or a bounded wait. It preserves pairing data in the writable
trial disk and releases any USB sharing it created. Add `--ready-only` for an
unattended trial that stops when the four symbols appear. This hardware trial runs
separately from the MSI's read-only Support check. For a new trial image, pass
`--engine <path to a Release Linux x64 drcd built from this branch>` to
`scripts/windows-guest-smoke.py` during provisioning.
Configure the replacement Linux engine with `-DCMAKE_INSTALL_PREFIX=/usr`
to match the guest package's fonts, Home Menu logo and sound. Provisioning
also links those assets into CMake's default `/usr/local` prefix for existing
engine builds.

For a local picture-quality trial, pass `--engine` and `--gamepad-qp 28`
or `--gamepad-qp 30` when creating the guest. The normal encoder setting is
32. A lower value retains more detail and sends larger video frames. Compare
the same moving scene and the guest's encode timing on the physical pad.

The physical GamePad completed WPS enrollment and connected to the runtime AP
on US channel 149. Two earlier captures showed the pad acknowledging the
association response over the air. In the traced failure the guest kernel
never reported that ACK to hostapd. The driver journal recorded a firmware TX
report timeout and beacon upload errors. Extending the pairing window to 180
seconds alone did not resolve it.

For a USB/IP-forwarded TP-Link Nano (`2357:011e`, `rtw88_8821au`), the engine
uses 5 GHz legacy rates during pairing. With that setting the guest reported
the association ACK, hostapd reported WPS success, and the native CLI reported
a connected GamePad. The runtime AP used 802.11n. The trial ended at the first
runtime connection. The later installed Cemu test above exercised saved reconnect.

For a direct client comparison, add `--native-cli` to the full trial command.
The guest runs its installed `/usr/bin/barista-cli --pair` in a private D-Bus
login session. That CLI owns the service request and supplies the symbol prompt.
Add `--trace-tx` to a native CLI trial to record management-frame submissions
and transmit-status callbacks in the guest kernel. The trial prints the trace
when the CLI exits. Match the status cookie against the hostapd log from the
same run. Authentication and association responses have separate cookies.
On rtw88 radios, the same trace includes available driver function entry times
for firmware messages, TX report enqueue, handling and purge, and beacon updates.
`trace-ready` lists the selected functions. Firmware message entries include
other notifications, so use the TX report handler to identify report processing.
The Windows runner forwards its output and releases the USB binding on exit.
