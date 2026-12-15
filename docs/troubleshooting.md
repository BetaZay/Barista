# Troubleshooting and support logs

[Back to README](../README.md) · [Wi-Fi compatibility](hardware.md)

## Collect a support report

Open **Settings → Support** when a session does not start, pair, connect, or stream
correctly. Barista shows a diagnostic code with a suggested next step. Use
**View log** to inspect an individual run, pairing-cycle, or maintenance log, **Open log
folder** to browse retained logs, or **Copy support report** to collect the
current system and session summary for a bug report.

Support logs are designed to be safe to share. Each pairing or connection run
contains coded state changes plus sanitized detailed engine and hostapd output,
including adapter checks, channel selection, AP setup, association, and cleanup.
MAC and IP addresses, SSIDs, pairing codes, credentials, usernames, key material,
and packet dumps are replaced with redaction markers. Detailed unsanitized engine
logs remain available to administrators for local investigation and should be
reviewed before being shared.

## Pairing search

If the pairing AP becomes ready but the GamePad returns to its pairing screen
without authenticating, check that the installed bundled hostapd includes the
Nintendo WPS discovery patch (`0015`). The original Vanilla-fork integration
retained Nintendo encryption but dropped the Nintendo WPS advertisements.
A local 2026-10-23 pairing log on `rtw89_8852be` showed standard WPS Version2
advertisements and no received authentication, while an earlier connection
with saved credentials succeeded. The restored format has deterministic
encoding/parsing coverage. The local user confirmed successful pairing after
installing the fix, and subsequent 0.1.68 logs on `rtw88_8822bu` show successful
WPS enrollment on channel 36.
Updating only the engine leaves an old hostapd in place.

Wait for **Pair now** before pressing SYNC and entering the displayed symbols.
Barista searches each channel in its pairing plan once, normally waiting about
20 seconds per channel. A full nine-channel search can take more than three
minutes, including network setup. Authentication activity locks the search to
that channel and leaves time for pairing to complete. Cancel stops the search.
Probe requests alone do not identify the GamePad: Barista logs them without
replacing the pairing PIN or narrowing authorization to their source address.
Switching back to the saved GamePad's runtime network after a timeout does not
mean pairing succeeded; the GUI waits for a GamePad connection before displaying
its success message.

## Wi-Fi adapters managed by iwd on Linux

Leave Wi-Fi enabled and select the adapter you want to use for the GamePad.
If iwd controls that adapter, Barista pauses its normal Wi-Fi connection and
creates a temporary access point interface on the same radio. Pairing and
gameplay use that interface. Other adapters can keep using iwd. When the
session ends, Barista removes the temporary interface and restores the
original power and NetworkManager settings. Reconnecting to a saved network
depends on your usual Wi-Fi settings.

- `IWD_HANDOFF_FAILED` means Barista could not reserve the selected adapter.
  Stop any hotspot on it and retry. If the driver cannot create a temporary
  interface, try another adapter.
- `AP_STOPPED_EXTERNALLY` means the access point started and Linux then
  reported that it stopped. Check whether another program is changing the
  adapter's mode or turning Wi-Fi off.
- `IWD_RESTORE_FAILED` means cleanup was incomplete. Check that the adapter
  is still present and reconnect it to your usual network.

## Regulatory restrictions

If Barista reports `AP_REGULATORY_BLOCKED`, check the active country with
`iw reg get`. A `country 00` world domain commonly marks 5 GHz channels
`no IR`, so the kernel prevents hostapd from transmitting AP beacons; firewall
changes do not affect this failure. The GUI suggests a two-letter country from
the desktop locale and asks the user to confirm that it matches the machine's
physical location. When confirmed, Barista can temporarily replace `00` for
the session. It restores the previous domain at shutdown unless another
component changed the setting in the meantime.

If `iw reg get` marks the phy itself `(self-managed)` — Intel `iwlwifi` does —
then the country override above cannot apply, because such a driver ignores the
kernel regulatory core. Barista attempts recovery with a scan, but a usable
channel before AP startup does not guarantee that the firmware will permit it
after switching to AP mode. An AX201 report shows all nine pairing channels
remaining blocked at that stage. There is
no module option to disable this behavior; `iwlwifi.lar_disable` was removed
from the kernel years ago and is silently ignored.

## GamePad subnet overlaps another network

Barista uses `192.168.1.0/24` for the GamePad connection. The access point
uses `192.168.1.10`, and its DHCP server offers the GamePad `192.168.1.11`.
On native Linux, Barista warns before pairing or connecting if another active
network overlaps that range. You can continue with the session.

If the GamePad cannot connect or devices on your LAN become unreachable, check
the other interfaces and main routing table with `ip -4 addr` and `ip -4 route`.
If your VPN uses policy routing, also inspect `ip -4 rule` and
`ip -4 route show table all`. The automatic check only reads the main table
and active interface addresses.
Temporarily disconnecting the overlapping network lets you test the GamePad
connection on its own. If you need both networks, use a LAN or VPN range
outside `192.168.1.0/24`. The support log identifies the warning as
`NETWORK_SUBNET_CONFLICT`.

On Windows, Barista runs the GamePad radio inside its Linux guest. The guest
has its own routing table, so a Windows LAN using `192.168.1.0/24` can normally
coexist with the GamePad connection.

## Radio blocks and firewalls

Two host settings produce failures that look like Barista faults:

- A radio soft-block reports `AP_START_FAILED` even though the adapter passes
  every capability check. Check `rfkill list` and clear it with
  `rfkill unblock wifi`.
- A host firewall can allow pairing and Wi-Fi authentication while blocking
  DHCP or individual runtime streams. Stateful rules may allow replies to
  Barista's command queries while dropping unsolicited controller input. In
  that case, DHCP and UVC/UAC synchronization succeed, but Barista never records
  valid input or declares the session ready.

### Allow GamePad traffic through the host firewall

These are local firewall permissions on the PC's selected GamePad Wi-Fi
interface. **Router port forwarding is not required.** Restrict the rules to
that interface (for example, `wlan1`); do not expose these ports on unrelated
network interfaces. Barista uses UDP for all traffic listed below.

| Direction relative to the PC | Destination port(s) | Purpose |
| --- | --- | --- |
| Inbound | 67 | GamePad DHCP requests |
| Inbound | 50010 | GamePad messages, including video recovery requests |
| Inbound | 50020, 50021 | Video/audio service return traffic |
| Inbound | 50022 | Buttons, sticks, touch and other controller input |
| Inbound | 50023 | Command acknowledgments and replies |
| Inbound | 50025 | Auxiliary protocol traffic |
| Outbound | 68 | DHCP replies, including broadcasts |
| Outbound to GamePad | 50120 | Video, from PC source port 50020 |
| Outbound to GamePad | 50121 | Audio, from PC source port 50021 |
| Outbound to GamePad | 50123 | Commands, from PC source port 50023 |
| Outbound to GamePad | 50125 | Auxiliary protocol traffic, from PC source port 50025 |

DHCP also needs to work before the GamePad has an address. If outbound traffic
is already allowed, additional outbound rules are unnecessary. Configure the
firewall manager actually active on the machine; disabling UFW alone does not
establish that all packet filtering is disabled.

Working audio and controls do not prove that video and its recovery messages
are passing. If video remains partial or blank, reproduce it once and collect
the latest **run** log through Settings → Support. Include whether the firewall
was fully disabled or which rules were added, and whether the problem affects
Barista's idle screen, a running application, or both. The log can reveal media
startup failures, send errors and recovery requests; a capture may still be
needed to distinguish delivery, timing and decoder problems.

Shareable logs are stored in `/var/log/barista/support`. Detailed private logs
are stored in `/var/log/barista/private` and remain root-only.
