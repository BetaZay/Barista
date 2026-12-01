# Windows experiment

The native Qt application lists physical USB and built-in Wi-Fi adapters in Settings. The Support page shows driver and virtualization diagnostics. **Check Linux backend** boots the bundled test guest on demand and reports its service version and phase. Pairing and streaming remain Linux hardware trials.

## Local packages

The **offline MSI** contains the Windows frontend, CLI, service worker, QEMU and a standalone Ubuntu disk. It registers the worker as an on-demand LocalService service. A smaller host-only MSI supports radio discovery and diagnostics. For a portable run, keep the offline build's `bin`, `plugins` and `runtime` directories together and open `bin/Barista.exe`.

Guest startup requires x64 Windows, firmware virtualization and Windows Hypervisor Platform. **Settings → Support → Set up Windows hypervisor** or `barista-cli.exe --prepare` checks the feature and requests elevation to enable it if needed. The command leaves restart timing to the user. WSL and separate VM setup are unnecessary.

From the package root:

```powershell
bin\barista-cli.exe --interfaces
bin\barista-cli.exe --diagnostics
bin\barista-cli.exe --status
```

With the offline MSI installed, the last command starts the Windows service. The client verifies the named-pipe server's PID against the Service Control Manager. The service accepts one read-only check, uses the installed runtime and disk, then stops. Its Windows job object supervises QEMU. In a portable directory the CLI can launch the same guest under the current user.

The launcher boots an ephemeral snapshot, exchanges a versioned, request-ID-matched status message over a private virtio serial port, then waits for guest shutdown. The guest queries the existing Linux D-Bus service. This check uses no guest network interface, USB device, shared folder or TCP listener. Developers can select their own trusted experiment image and QEMU executable with `--status --guest-image PATH --qemu ABSOLUTE_PATH`. Explicit paths run under the caller's account and never reach the service.

The offline package can include the signed x64 usbipd-win 5.3.0 installer. **Settings → Support → Set up USB support** reuses a compatible installation or installs the upstream USB server and driver with Windows elevation. Barista applies no custom firewall rules. The upstream installer creates an inbound rule for local subnets. Setup leaves all devices unshared on a fresh installation. [Upstream release and sources](https://github.com/dorssel/usbipd-win/releases/tag/v5.3.0)

## Build the host

Use a Visual Studio 2022 x64 developer PowerShell, the Windows SDK, CMake, Ninja and the Qt 6 MSVC kit with Widgets, Network, SVG and Multimedia. The reference build used Qt 6.8.3. Point `Qt6_ROOT` at the kit directory.

```powershell
cmake -S . -B build-win-offline -G Ninja -DCMAKE_BUILD_TYPE=Release "-DQt6_ROOT=$env:Qt6_ROOT"
cmake --build build-win-offline
$env:PATH = "$env:Qt6_ROOT\bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$env:Qt6_ROOT\plugins"
ctest --test-dir build-win-offline --output-on-failure
cpack --config build-win-offline/CPackConfig.cmake -C Release -G ZIP -B build-win-offline/release
```

Pass `-DBARISTA_USBIPD_MSI=<path to usbipd-win_5.3.0_x64.msi>` to include the optional dependency. CMake checks the upstream SHA-256. For an MSI, use CMake 3.30+ and WiX 4 with its matching UI extension, then select `-G WIX` in the CPack command. The branch's Windows CI job builds and runs the native tests. Hardware and hypervisor tests run locally.

## Rebuild the offline fixture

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

The flattened disk can move independently of its downloaded base. The fixture includes Ubuntu's virtual HWE kernel and the Realtek and MediaTek firmware packages. The offline check resolves USB ID `2357:011e` to the driver and verifies firmware files for both driver families. The guest build uses the signed packages available at provisioning time. Production release work includes pinning the complete dependency set, publishing third-party notices and source materials, and exercising install, update and rollback on clean Windows Home and Pro PCs.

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
