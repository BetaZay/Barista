# Windows experiment

The native Qt application lists physical USB and built-in Wi-Fi adapters in Settings. The Support page shows driver and virtualization diagnostics. **Check Linux backend** boots the bundled test guest on demand and reports its service version and phase. Pairing and streaming remain Linux hardware trials.

## Local packages

The small MSI contains the Windows frontend and CLI. The offline build directory also contains QEMU and a standalone Ubuntu disk. Keep its `bin`, `plugins` and `runtime` directories together and launch `bin/barista.exe`. The offline path requires x64 Windows, firmware virtualization, and the Windows Hypervisor Platform optional feature enabled. No Linux distribution registration, VM manager or WSL setup is involved. Setup of the optional Windows feature remains manual in this experiment.

From the package root:

```powershell
bin\barista-cli.exe --interfaces
bin\barista-cli.exe --diagnostics
bin\barista-cli.exe --status
```

The last command boots an ephemeral snapshot, exchanges a versioned, request-ID-matched status message over a private virtio serial port, then waits for guest shutdown. The guest queries the existing Linux D-Bus service. The Windows launcher supplies no network interface, USB device, shared folder or TCP listener. Developers can select their own trusted experiment image and QEMU executable with `--status --guest-image PATH --qemu ABSOLUTE_PATH`.

## Build the host

Use a Visual Studio 2022 x64 developer PowerShell, the Windows SDK, CMake, Ninja and the Qt 6 MSVC kit with Widgets, Network, SVG and Multimedia. The reference build used Qt 6.8.3. Point `Qt6_ROOT` at the kit directory.

```powershell
cmake -S . -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release "-DQt6_ROOT=$env:Qt6_ROOT"
cmake --build build-windows
$env:PATH = "$env:Qt6_ROOT\bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$env:Qt6_ROOT\plugins"
ctest --test-dir build-windows --output-on-failure
cpack --config build-windows/CPackConfig.cmake -C Release -G ZIP -B build-windows/dist
```

For the host-only MSI, use CMake 3.30+ and WiX 4 with its matching UI extension, then select `-G WIX` in the CPack command. The branch's Windows CI job builds and runs the native tests. Hardware and hypervisor tests run locally.

## Rebuild the offline fixture

1. Obtain a Canonical Ubuntu 24.04 amd64 cloud image and its signed SHA256SUMS. Verify the manifest with Canonical's cloud image keyring and supply the verified image digest to the script. The reference base digest was `04e8f2461a16a44e78a370284471f29616cdd9baf1893df25807b71f985b6c94`. [Ubuntu cloud images](https://cloud-images.ubuntu.com/noble/)
2. On the developer machine, use Python 3.11+, pycdlib, QEMU for Windows and WHPX. The first boot uses outbound networking to install the signed Barista Stable package, Ubuntu HWE kernel, firmware and USB/IP tools into a fresh overlay. The second boot disables networking, loads the USB/IP, RTL8821AU and MediaTek MT76x2U drivers, starts the real service and calls GetStatus. Both boots power off. Logs and the writable test disk stay under the newly created output directory.

```powershell
python scripts/windows-guest-smoke.py --base C:/images/noble.img --sha256 $digest --output build-guest-trial
& "$env:ProgramFiles/qemu/qemu-img.exe" convert -c -O qcow2 build-guest-trial/guest.qcow2 build-guest-trial/standalone.qcow2
cmake -S . -B build-windows "-DBARISTA_WINDOWS_GUEST=$PWD/build-guest-trial/standalone.qcow2" "-DBARISTA_WINDOWS_QEMU=$env:ProgramFiles/qemu"
cmake --build build-windows
cmake --install build-windows --prefix "$PWD/build-windows/offline"
build-windows/offline/bin/barista-cli.exe --status
```

The flattened disk can move independently of its downloaded base. The full distro, kernel and firmware make it roughly 3 GiB on the reference run. Use the install directory or ZIP for the full experiment. The host-only MSI is substantially smaller. The guest build uses the signed packages available at provisioning time. The disk, QEMU and source/license manifest still need production pinning and size reduction before distribution.

## Observed on the development PC

Windows identified the TP-Link Nano USB (`2357:011e`, driver `1030.38.712.2019`) and built-in Realtek RTL8852BE PCIe (`10ec:b852`, driver `6001.15.162.1`). QEMU 10.1.0 with WHPX booted kernel `7.0.0-44-generic`. The Windows CLI received API version 3, service version 0.1.74, phase `idle`, and false for both running and connected. QEMU emitted an interrupt-injection warning during boot. A provisioning shutdown also logged an MSR warning. Measure timing on a real GamePad before making latency or reliability claims. [Next hardware and release tests](windows-release-plan.md)
