"""Check or pair a selected USB Wi-Fi adapter in the Barista guest."""

import argparse
import json
import os
from pathlib import Path
import queue
import re
import socket
import secrets
import subprocess
import threading
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True, help="writable trial qcow2 (retains pairings)")
    parser.add_argument("--busid", required=True, help="the disconnected USB radio selected in usbipd list")
    parser.add_argument("--share", action="store_true", help="temporarily bind the radio with Windows elevation")
    parser.add_argument("--ready-only", action="store_true", help="stop after confirming pairing readiness")
    parser.add_argument("--native-cli", action="store_true", help="use the installed Linux CLI in the guest")
    parser.add_argument("--trace-tx", action="store_true", help="trace kernel management-frame TX during native pairing")
    parser.add_argument("--pair", action="store_true")
    parser.add_argument("--country", default="", help="two-letter country of operation")
    args = parser.parse_args()
    if not re.fullmatch(r"[1-9]\d*-\d+(?:\.\d+)*", args.busid):
        parser.error("invalid USB bus ID")
    if not re.fullmatch("(?:[A-Z]{2})?", args.country):
        parser.error("invalid regulatory country")
    if args.ready_only and not args.pair:
        parser.error("--ready-only requires --pair")
    if args.trace_tx and not args.native_cli:
        parser.error("--trace-tx requires --native-cli")
    if args.native_cli and (not args.pair or args.ready_only):
        parser.error("--native-cli requires --pair and runs a full pairing attempt")
    disk = args.disk.resolve(strict=True)
    programs = Path(os.environ["ProgramFiles"])
    usbipd = programs / "usbipd-win/usbipd.exe"

    def selected():
        state = json.loads(subprocess.check_output([usbipd, "state"]))
        devices = [d for d in state["Devices"] if d["BusId"] == args.busid]
        if len(devices) != 1:
            raise RuntimeError("Selected USB radio disappeared")
        return devices[0]

    device = selected()
    match = re.match(r"USB\\VID_([0-9A-F]{4})&PID_([0-9A-F]{4})", device["InstanceId"], re.I)
    if not match or (not device["PersistedGuid"] and not args.share) or device["ClientIPAddress"]:
        parser.error("the selected USB device must be unattached; use --share for a temporary binding")
    env = {**os.environ, "BARISTA_NANO_INSTANCE": device["InstanceId"]}
    command = ("$n=@(Get-NetAdapter -Physical | Where-Object PnPDeviceID -eq $env:BARISTA_NANO_INSTANCE); "
               "if ($n.Count -ne 1 -or $n[0].Status -ne 'Disconnected' -or "
               "$n[0].NdisPhysicalMedium -notin 1,9,'Native 802.11','Wireless LAN') { exit 1 }")
    powershell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    subprocess.run([powershell, "-NoProfile", "-Command", command], env=env, check=True)
    usb_id = ":".join(match.groups()).lower()
    def elevate(action, option, value):
        setup_env = {**env, "BARISTA_USB_EXE": str(usbipd), "BARISTA_USB_VALUE": value}
        ps = (f"$ErrorActionPreference='Stop'; $p=Start-Process -FilePath $env:BARISTA_USB_EXE -Verb RunAs -WindowStyle Hidden "
              f"-PassThru -Wait -ArgumentList '{action}','{option}',$env:BARISTA_USB_VALUE; exit $p.ExitCode")
        subprocess.run([powershell, "-NoProfile", "-Command", ps], env=setup_env, check=True)

    binding = None
    try:
        if not device["PersistedGuid"]:
            elevate("bind", "--busid", args.busid)
            bound = selected()
            if bound["InstanceId"] != device["InstanceId"] or not bound["PersistedGuid"]:
                raise RuntimeError("The selected device changed during setup")
            binding = bound["PersistedGuid"]
        return trial(args, disk, programs, usb_id)
    finally:
        if binding:
            elevate("unbind", "--guid", binding)


def trial(args, disk, programs, usb_id):
    code = "".join(str(secrets.randbelow(4)) for _ in range(4))
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(15)
    port = listener.getsockname()[1]
    cmd = [programs / "qemu/qemu-system-x86_64.exe", "-accel", "whpx", "-m", "3072", "-smp", "2",
           "-display", "none", "-monitor", "none", "-no-reboot", "-serial", "null", "-serial", "file:" + str(disk.with_suffix(".guest.log")),
           "-drive", "file=" + str(disk).replace(",", ",,") + ",format=qcow2,if=virtio",
           "-nic", "none",
           "-fw_cfg", "name=opt/barista/busid,string=" + args.busid,
           "-chardev", f"socket,id=radio,host=127.0.0.1,port={port},server=off", "-device", "virtio-serial-pci",
           "-device", "virtserialport,chardev=radio,name=org.barista.radio.1",
           "-chardev", "socket,id=usb,host=127.0.0.1,port=3240,nodelay=on",
           "-device", "virtserialport,chardev=usb,name=org.barista.usb.1"]
    guest = subprocess.Popen(cmd, stdin=subprocess.DEVNULL)
    try:
        channel, _ = listener.accept()
    except BaseException:
        guest.kill()
        guest.wait()
        raise
    finally:
        listener.close()
    lines = queue.Queue()

    def read_lines():
        try:
            with channel.makefile("rb") as reader:
                for line in reader:
                    lines.put(line)
        except ConnectionResetError:
            pass
        finally:
            lines.put(None)

    threading.Thread(target=read_lines, daemon=True).start()
    checked = connected = symbols_shown = False
    try:
        deadline = time.monotonic() + 480
        while line := lines.get(timeout=max(0, deadline - time.monotonic())):
            if not line.startswith(b"{"):
                continue
            event = json.loads(line)
            print(json.dumps({k: v for k, v in event.items() if k != "interface"}), flush=True)
            if event["event"] == "error":
                return 1
            if event["event"] == "radio":
                if event["usbId"] != usb_id or not event["ap"]:
                    raise RuntimeError("guest radio identity or AP capability mismatch")
                checked = True
                request = ({"method": "Pair", "usbId": usb_id, "code": code, "country": args.country, "readyOnly": args.ready_only, "nativeCli": args.native_cli, "traceTx": args.trace_tx}
                           if args.pair else {"method": "Stop"})
                channel.sendall(json.dumps(request).encode() + b"\n")
            if event["event"] == "cli" and event["message"] == "GamePad connected: yes":
                connected = True
            if event["event"] == "session":
                connected |= event["connected"]
                if event["phase"] == "pairing" and not symbols_shown:
                    symbols = ["Spade", "Heart", "Diamond", "Club"]
                    print("Press SYNC and enter " + ", ".join(symbols[int(i)] for i in code), flush=True)
                    symbols_shown = True
        return 0 if guest.wait(timeout=30) == 0 and checked and (not args.pair or connected or (args.ready_only and symbols_shown)) else 1
    finally:
        channel.close()
        if guest.poll() is None:
            guest.kill()
            guest.wait()


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        raise SystemExit("Pairing trial interrupted.")
    except queue.Empty:
        raise SystemExit("Timed out waiting for the Linux guest to report its next pairing event.")
