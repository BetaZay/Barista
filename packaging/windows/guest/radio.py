"""Probe a real USB/IP radio, then optionally run a bounded GamePad pairing trial."""

import json
import os
from pathlib import Path
import re
import socket
import subprocess
import threading
import time


def run(*args):
    return subprocess.check_output(args, text=True, timeout=30).strip()


def attach(busid):
    # The USB/IP client requires a TCP socket to pass to the vhci kernel driver.
    # Relay that single local connection over a dedicated virtio port to usbipd.
    port = os.open("/dev/virtio-ports/org.barista.usb.1", os.O_RDWR)
    listener = socket.create_server(("127.0.0.1", 3240))

    def relay():
        conn, _ = listener.accept()
        listener.close()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

        def outbound():
            while data := conn.recv(65536):
                pending = memoryview(data)
                while pending:
                    pending = pending[os.write(port, pending):]

        threading.Thread(target=outbound, daemon=True).start()
        with conn:
            while data := os.read(port, 65536):
                conn.sendall(data)

    threading.Thread(target=relay, daemon=True).start()
    run("usbip", "attach", "-r", "127.0.0.1", "-b", busid)


def probe(busid):
    run("modprobe", "vhci_hcd")
    attach(busid)
    for _ in range(100):
        for net in Path("/sys/class/net").iterdir():
            if not (net / "phy80211").exists():
                continue
            device = (net / "device").resolve()
            if not any(p.name.startswith("vhci_hcd") for p in device.parents):
                continue
            usb = device.parent
            identity = ":".join((usb / field).read_text().strip() for field in ("idVendor", "idProduct"))
            phy = (net / "phy80211").resolve().name
            info = run("iw", "phy", phy, "info")
            channels = re.findall(r"^\s*\* (5\d{3}) MHz \[\d+\](.*)$", info, re.MULTILINE)
            return {"interface": net.name, "usbId": identity, "driver": (device / "driver").resolve().name,
                    "ap": bool(re.search(r"^\s*\* AP\s*$", info, re.MULTILINE)),
                    "apFrequenciesMHz": [int(f) for f, flags in channels
                                         if all(s not in flags for s in ("disabled", "no IR", "radar detection"))]}
        time.sleep(0.2)
    raise RuntimeError("USB/IP attached but Linux did not create a wireless interface")


def main():
    busid = Path("/sys/firmware/qemu_fw_cfg/by_name/opt/barista/busid/raw").read_bytes().rstrip(b"\0").decode()
    if not re.fullmatch(r"[1-9]\d*-\d+(?:\.\d+)*", busid):
        raise ValueError("Invalid USB bus ID")
    with open("/dev/virtio-ports/org.barista.radio.1", "r+b", buffering=0) as channel:
        def send(**fields):
            channel.write(json.dumps(fields).encode() + b"\n")

        try:
            radio = probe(busid)
            send(event="radio", **{k: v for k, v in radio.items() if k != "interface"})
            request = json.loads(channel.readline(1024))
            if request.get("method") == "Stop":
                return
            if (request.get("method") != "Pair" or request.get("usbId") != radio["usbId"]
                    or not re.fullmatch("[0-3]{4}", request.get("code", ""))
                    or not re.fullmatch("(?:[A-Z]{2})?", request.get("country", ""))):
                raise ValueError("Invalid pairing request")
            import dbus
            run("systemctl", "start", "barista.service")
            bus = dbus.SystemBus()
            service = dbus.Interface(bus.get_object("org.barista.Service1", "/org/barista/Service1"),
                                     "org.barista.Service1")
            try:
                service.PairWithCountry(radio["interface"], request["code"], "real",
                                        request.get("country", ""), timeout=135)
                previous = None
                for _ in range(240):
                    status = service.GetStatus(timeout=5)
                    current = (str(status["phase"]), bool(status["connected"]), str(status.get("errorCode", "")),
                               str(status.get("pairingStep", "")))
                    if current != previous:
                        send(event="session", phase=current[0], connected=current[1], diagnostic=current[2], step=current[3])
                    previous = current
                    if current[0] == "pairing" and request.get("readyOnly") is True:
                        break
                    if current[1] or current[2] or current[0] == "failed":
                        break
                    time.sleep(1)
            finally:
                service.StopSession(timeout=30)
        except Exception as exc:
            send(event="error", message=str(exc))
            raise


if __name__ == "__main__":
    main()
