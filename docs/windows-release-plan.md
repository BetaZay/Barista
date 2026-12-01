# Proposed Windows release plan

Target a single Barista installer on fresh Windows 11 Home and Pro x64 systems. Users should be able to install Barista, select a compatible radio and pair a GamePad without setting up WSL, a Linux distribution or a VM themselves. Keep the Qt app native. Use the TP-Link USB adapter and a disposable Hyper-V guest for the first engineering trial. Investigate built-in Wi-Fi alongside that trial and qualify additional driver families before general release.

## What already exists

The repository defines portable session, media and input contracts and a migration path for a bundled VM. The Linux implementation uses system D-Bus for control and local AppHook for media and input. Windows selects the AppHook stub, and the engine-off desktop CI job runs on Ubuntu. A Windows build job, working host-to-guest transport and installer are release work. The checkout examined was `47ed208`, also the Linux Stable release `0.1.74`. [VM design](api/transports.md) · [IPC selection](../core/CMakeLists.txt) · [CI workflow](../.github/workflows/continuous.yml) · [Stable release](https://github.com/BetaZay/Barista/releases/tag/v0.1.74)

## First hardware trial

The experiment branch now builds native Windows binaries, discovers physical radios, and packages an on-demand Windows service with a private QEMU/WHPX guest. The Windows CLI can read the Linux service's idle status with guest networking disabled. The [Windows experiment guide](windows-experiment.md) covers the local packages, build and tests. Clean-machine SCM installation, device handoff and physical playback are still open.

Windows reported a started TP-Link Wireless Nano USB Adapter, `2357:011e`, plus separate PCIe Wi-Fi and Ethernet controllers on the development machine. Linux's RTL8821AU driver lists this exact USB ID. Barista has a bare-metal GamePad streaming reference for the same driver family. The installed WSL 2.5.7 / Linux 6.6.87.1 configuration has USB/IP client support but disables `CONFIG_RTW88`. The usbipd-win service was absent. Physical pairing and timing over USB/IP remain unverified. [Linux driver table](https://github.com/torvalds/linux/blob/v6.14/drivers/net/wireless/realtek/rtw88/rtw8821au.c) · [Hardware notes](hardware.md) · [Linux playback reference](gamepad-recovery-experiment.md)

1. Provision a disposable Hyper-V Linux guest with a maintained kernel that includes `CONFIG_RTW88_8821AU`, matching modules, firmware, regulatory data, USB/IP client, and Barista's packaged service and patched hostapd. Use the guest CLI before building a Windows service. A WSL developer trial is also possible with a compatible kernel/module set. WSL kernel overrides affect the user's WSL 2 environment, which makes them a poor installer default. [Hyper-V requirements](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/get-started/install-hyper-v) · [WSL configuration scope](https://learn.microsoft.com/en-us/windows/wsl/wsl-config)
2. Verify the host's current connection uses another adapter. Select the Nano by hardware ID and device instance, resolve its current USB bus ID, and share only that device. Use an internal virtual switch and restrict USB/IP access to the guest. From the guest, attach using the Linux USB/IP client. Record the driver bound in sysfs, the firmware load result, and the usable 5 GHz AP channels from `iw phy`. [usbipd-win sharing and guest attachment](https://github.com/dorssel/usbipd-win#how-to-use)
3. Using the configured country and the same Release build and encoder settings as the Linux comparison, pair after the AP reports ready. Reconnect with saved credentials. Play the same moving scene with sound and button input on the physical GamePad. Record the media clock source, frame pacing, audio gaps and visible corruption alongside the Linux run. USB enumeration or an advertised AP alone leaves the streaming question open.
4. Stop, detach and verify the Windows driver owns the Nano again. Repeat after unplug/replug and guest failure. Record what sharing state existed before the trial and undo only changes made for Barista. If native Linux succeeds and the guest repeatedly fails the same scene, resolve the USB forwarding or guest scheduling difference before investing in the installer.

## Installation on a clean Windows PC

Evaluate a bundled QEMU runtime using Windows Hypervisor Platform (WHPX) and a pinned Linux guest with USB/IP support. This gives setup control of the guest kernel across editions. WHPX requires a Windows optional feature and functioning hardware virtualization. Prove acceleration, USB forwarding, networking and physical playback on stock Home and Pro before selecting this runtime. [QEMU's Windows accelerator](https://www.qemu.org/docs/master/system/whpx.html)

The installer should inventory hardware and Windows features first. For the guest path, it should obtain and verify the runtime, image and USB helper, request elevation for machine changes, enable the required feature with the user's consent, and resume after a required reboot. If firmware virtualization is disabled or policy blocks the feature, identify the specific prerequisite. Test cancellation, interrupted downloads and uninstall. Track ownership of installed components so cleanup preserves an existing USB helper, virtualization setup or WSL environment.

## Built-in Wi-Fi and driver qualification

Discover radios by device instance, bus, hardware ID and driver version. An internally mounted USB Wi-Fi device can use the USB path if the whole device can be handed over safely. The RTL8852BE in the development PC is PCIe (`10ec:b852`, Windows driver `6001.15.162.1`). USB/IP cannot forward it, and a virtual network switch exposes an Ethernet interface to the guest. Investigate a native Windows radio backend for this device. Microsoft's documented PCIe assignment path targets server-class hardware. [PCIe assignment requirements](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/plan/plan-for-deploying-devices-using-discrete-device-assignment)

Start the native experiment with Microsoft's Wi-Fi Direct legacy access-point APIs. They expose AP settings and custom advertisement elements. Check whether Windows lets Barista select the requested physical radio and a legal 5 GHz channel. Compare the transmitted pairing advertisement with Barista's Linux reference, exercise the GamePad WPS PIN exchange and custom runtime credentials, then test association to the hidden WPA2 runtime network. Record the first missing API or driver capability if a step fails. If pairing fails, test reconnect separately with a pad previously paired to matching credentials. Report the two results independently. Route guest media traffic through the Windows radio backend if it passes, and measure timing on the pad. [Microsoft Wi-Fi Direct API](https://learn.microsoft.com/en-us/uwp/api/windows.devices.wifidirect) · [Barista pairing and runtime configuration](../core/drh/server/backend_linux.cpp)

For a laptop with a single radio, test simultaneous Internet and GamePad operation, including when the home access point uses a different channel. If the driver needs exclusive use, tell the user before taking over the active connection and verify that stop, sleep and failure restore it.

The patched hostapd also implements Nintendo-specific WPS/WPA behavior. Before building a native pairing UI, establish whether the Windows stack or a supported driver interface can implement the authentication and key derivation that the Linux fork supplies. A configurable SSID and vendor advertisement elements only address the discovery portion of that test. [Patched hostapd build](../third_party/hostapd-drc/CMakeLists.txt)

| Initial test target | Question to answer |
| --- | --- |
| TP-Link Nano USB, `2357:011e` / Linux `rtw_8821au` | Can a managed guest reproduce the established Linux baseline through USB forwarding? |
| A USB radio using a different Linux driver family | Can the same image discover, pair, stream and release a second family without a model-specific install? Select an exact hardware revision with a verified bare-metal 5 GHz AP baseline. |
| Built-in Realtek RTL8852BE PCIe | Can the installed Windows driver perform fresh pairing, saved reconnect and sustained playback? Can the host stay online? |
| Built-in Intel adapter on a second PC | Which native capabilities carry across vendors? Record the exact model, OEM driver and regulatory region. |

Publish results per hardware revision, driver version, operating system or guest kernel, region and backend. Track fresh pairing, saved reconnect, physical playback, Internet coexistence and recovery separately. Present qualified configurations first and allow an explicit hardware trial for an unknown adapter that passes preflight. Rerun affected rows when Windows drivers, guest kernels or firmware change.

## Host and guest responsibilities

| Component | Responsibility |
| --- | --- |
| Windows desktop app | Run Qt under the signed-in user. Select the adapter, pair, display status, and launch the application connector in the user session. Handle desktop capture and audio in this session when those features ship. |
| Windows service | Select the qualified backend for the chosen radio, start the managed guest on demand, authorize the requesting user through a local named pipe with an explicit access list, and lease the adapter to one active session. Recover ownership after crashes, sleep, logoff and unplugging. |
| Linux guest | For USB forwarding, own the physical radio, patched hostapd, GamePad credentials, encoding, packet timing and GamePad sockets. Keep pairing data on a protected writable volume across guest image updates. |
| Host-to-guest adapter | Implement the existing session, media and input contracts. Authenticate both ends, negotiate the protocol version and reject incompatible peers before taking the radio. Keep control responsive with independent bounded queues and at most one pending video frame. |

Start by sharing session behavior between the Linux D-Bus and guest adapters. Exercise both with the same lifecycle and ownership tests. For media, send I420 video and stereo PCM to the guest and return input reports to the Windows connector. Measure frame age across the boundary under load. A Windows emulator integration needs an actual connector implementation. Full desktop mirroring and system-wide virtual controller support can qualify in a later release. [Control and transport migration](api/transports.md) · [Media contracts](api/media.md)

## Release milestones

| Stage | Deliverable | Proposed acceptance threshold |
| --- | --- | --- |
| Hardware proof | Reproducible guest image and paired Nano | Five consecutive reconnects, a 30-minute physical A/V/input run, and Windows reclaiming the dongle after normal stop and forced guest exit. Compare the run with bare-metal Linux before choosing the production runtime. |
| Internal alpha | Native Qt app, service and one real Windows application connector | A standard user can pair, stream, receive input and stop after one-time admin setup. Windows x64 CI builds with the engine off and runs portable tests and a GUI smoke test. Guest CI runs the Linux suite. Test incompatible protocol versions, media congestion and a second user requesting a busy adapter. |
| Public Preview | Signed x64 installer, signed manifest and pinned guest image | Start from clean Home and Pro installations with WSL absent and virtualization features initially off. Complete install through physical playback, including reboot/resume. Test active-session upgrade, interruption, rollback with saved pairings, and uninstall. Publish the driver matrix including built-in trial outcomes. |
| Stable | Manually promote the tested Windows Preview artifacts | Pass the hardware suite on at least two independent PCs and two distinct radio driver families. Verify suspend/resume, replug where applicable, service crash recovery, host networking and a downgrade to the last known-good host/guest pair. Enable built-in support for each driver that passes its advertised operations. Publish the tested builds, adapters, feature scope and known playback issues. |

Use the existing Continuous build number. Sign and timestamp the Windows binaries and installer with Authenticode. Record the signed installer hash, guest image digest, kernel/firmware versions, protocol compatibility and source revision in the signed manifest. Ship the applicable third-party notices, licenses and source materials with the distribution. Validate the manifest and guest digest before activating an update. Stage host and guest as a compatible pair, retaining the previous pair and a restorable copy of pairing data through the health check. Give Windows an explicit Preview/Stable promotion decision so Linux promotion cannot implicitly mark Windows hardware as qualified. [Existing release and promotion rules](releasing.md)
