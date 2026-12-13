"""Expose the Linux session owner on a private virtio serial control port."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time


def service_status():
    reply = subprocess.check_output([
        "busctl", "--system", "--json=short", "call", "org.barista.Service1",
        "/org/barista/Service1", "org.barista.Service1", "GetStatus"
    ], timeout=15)
    return {name: item["data"] for name, item in json.loads(reply)["data"][0].items()}


def verify_runtime(version):
    status = service_status()
    expected = {"engineInstalled": True, "hostapdInstalled": True}
    if version:
        expected["serviceVersion"] = version.split("-")[0]
    for name, wanted in expected.items():
        if status.get(name) != wanted:
            observed = {key: status.get(key) for key in expected}
            raise RuntimeError(f"Barista guest health check expected {expected!r}, got {observed!r}")


def status_probe():
    with open("/dev/virtio-ports/org.barista.status.1", "r+b", buffering=0) as channel:
        channel.write(b'{"version":1,"ready":true}\n')
        line = channel.readline(1025)
        if len(line) > 1024 or not line.endswith(b"\n"):
            raise ValueError("invalid request length")
        request = json.loads(line)
        if (request.get("version") != 1 or request.get("method") != "GetStatus"
                or not re.fullmatch("[0-9a-f]{32}", request.get("id", ""))):
            raise ValueError("invalid status request")
        fields = service_status()
        response = {name: fields[name] for name in
                    ("apiVersion", "serviceVersion", "phase", "running", "connected")}
        response.update(version=1, id=request["id"])
        channel.write(json.dumps(response).encode() + b"\n")


BUSID = Path("/sys/firmware/qemu_fw_cfg/by_name/opt/barista/busid/raw")
CONTROL = Path("/dev/virtio-ports/org.barista.control.1")
KERNEL_TRACE = Path("/sys/firmware/qemu_fw_cfg/by_name/opt/barista/kernel-trace/raw")
CREDENTIALS = Path("/var/lib/drcd/credentials.conf")
STATUS_FIELDS = set("""
    apiVersion serviceVersion platform running phase pairingStep connected mode interface
    batteryAvailable battery ownedByCaller busy error errorCode errorAction appConnected
    appName appPid appLastSeen appConnectedAt appIdleLogo controllerSupported pairingSupported
    setupSupported controllerSetupAvailable networkManagerRunning polkitRunning engineInstalled
    hostapdInstalled authorizationInstalled missingTools legacySessionPresent mediaEndpoint
    nfcSupported nfcWriteSupported nfcState nfcGeneration nfcResult nfcMessage nfcUid nfcVersion nfcSignature nfcPages
""".split())


class GuestControl:
    def __init__(self, service, busid):
        self.service = service
        self.busid = busid
        self.radio = None

    def adapter(self):
        if self.busid and self.radio is None:
            from radio import probe
            self.radio = probe(self.busid)
        if self.radio and not (Path("/sys/class/net") / self.radio["interface"] / "phy80211").exists():
            raise RuntimeError("The selected USB adapter is no longer connected")
        return self.radio

    def needs_pairing(self):
        # The native saved-pad list was added after AP credentials. Only
        # declare a fresh installation when both sources are empty.
        return not CREDENTIALS.exists() and not self.service.SavedGamePads(timeout=15)

    def invoke(self, method, request):
        if method == "GetStatus":
            import dbus
            status = self.service.GetStatus(timeout=15)
            result = {str(k): bool(v) if isinstance(v, dbus.Boolean) else v
                      for k, v in status.items() if k in STATUS_FIELDS}
            result["needsPairing"] = self.needs_pairing()
            return result
        if method == "GetMediaTiming":
            report = self.service.GetDiagnostics(timeout=15)["report"]
            return "\n".join(line for line in str(report).splitlines()
                             if line.startswith(("latest_media_timing=", "latest_transport_stats=")))
        if method == "ListAdapters":
            radio = self.adapter()
            return [radio] if radio else []
        if method == "SavedGamePads":
            return [{"mac": str(p["mac"]), "name": str(p["name"])}
                    for p in self.service.SavedGamePads(timeout=15)]
        if method in ("Pair", "Start"):
            country = request.get("country", "")
            if not isinstance(country, str) or not re.fullmatch(r"(?:[A-Z]{2})?", country):
                raise ValueError("Invalid two-letter regulatory country")
            code = request.get("code", "")
            if method == "Pair" and (not isinstance(code, str) or not re.fullmatch(r"[0-3]{4}", code)):
                raise ValueError("Enter four pairing symbols")
            periodic = request.get("periodicKeyframes")
            if "periodicKeyframes" in request and type(periodic) is not bool:
                raise ValueError("periodicKeyframes must be a boolean")
            if method == "Start" and self.needs_pairing():
                raise ValueError("Open GamePads → Add GamePad to pair this installation first.")
            radio = self.adapter()
            if not radio or not radio["ap"]:
                raise ValueError("Select a USB wireless adapter with access-point support")
            if request.get("usbId", radio["usbId"]) != radio["usbId"]:
                raise ValueError("USB adapter identity changed")
            iface = radio["interface"]
            if request.get("interface", iface) not in ("", iface):
                raise ValueError("The requested interface does not belong to the selected adapter")
            if method == "Pair":
                if periodic is None:
                    self.service.PairWithCountry(iface, code, "real", country, timeout=135)
                else:
                    self.service.PairWithOptions(iface, code, "real", country, periodic, timeout=135)
            elif periodic is not None:
                self.service.StartSessionWithOptions(iface, "real", country, periodic, timeout=135)
            else:
                self.service.StartSessionWithCountry(iface, "real", country, timeout=135)
        elif method == "ScanNfc":
            import dbus
            timeout = request.get("timeoutMs")
            if type(timeout) is not int or not 1000 <= timeout <= 60000:
                raise ValueError("Scan timeout must be 1000-60000 ms")
            self.service.ScanNfc(dbus.UInt32(timeout), timeout=15)
        elif method == "CancelNfc":
            self.service.CancelNfc(timeout=15)
        elif method == "WriteNfc":
            import dbus
            generation = request.get("expectedGeneration")
            expected = request.get("expectedPages")
            desired = request.get("desiredPages")
            if type(generation) is not int or not 0 <= generation <= 0xffffffff:
                raise ValueError("Invalid NFC generation")
            if not all(isinstance(s, str) and re.fullmatch(r"[a-fA-F0-9]{1080}", s)
                       for s in (expected, desired)):
                raise ValueError("Expected two 540-byte hexadecimal NTAG215 images")
            self.service.WriteNfc(dbus.UInt32(generation), expected, desired, timeout=15)
        elif method == "Stop":
            self.service.StopSession(timeout=30)
        elif method == "Shutdown":
            if self.service.GetStatus(timeout=15).get("ownedByCaller"):
                self.service.StopSession(timeout=30)
            os.sync()
        else:
            raise ValueError("Unknown guest method")
        return {}


def serve(channel, control):
    def send(message):
        data = memoryview(json.dumps(message, separators=(",", ":")).encode() + b"\n")
        while data:
            written = channel.write(data)
            if not written:
                raise OSError("Guest control port disconnected")
            data = data[written:]

    send({"version": 1, "ready": True})
    while line := channel.readline(4097):
        if len(line) > 4096 or not line.endswith(b"\n"):
            raise ValueError("Invalid guest request length")
        request_id = None
        try:
            request = json.loads(line)
            if not isinstance(request, dict) or not isinstance(request.get("id"), str) or not re.fullmatch(
                    r"[0-9a-f]{32}", request["id"]):
                raise ValueError("Invalid guest request ID")
            request_id = request["id"]
            if type(request.get("version")) is not int or request["version"] != 1:
                raise ValueError("Unsupported guest protocol version")
            result = control.invoke(request.get("method"), request)
        except Exception as exc:
            send({"version": 1, "id": request_id, "ok": False, "error": str(exc)[:512]})
            continue
        send({"version": 1, "id": request_id, "ok": True, "result": result})
        if request.get("method") == "Shutdown":
            return


def port_counters(root=Path("/sys/kernel/debug/virtio-ports")):
    """Sample only Barista's virtio counters, independently of the port workers."""
    for port in root.glob("vport*"):
        try:
            fields = dict(line.split(": ", 1) for line in port.read_text(encoding="ascii").splitlines()
                          if ": " in line)
            match = re.fullmatch(r"org\.barista\.(control|usb|media)\.1", fields["name"])
            if not match:
                continue
            flags = [fields[k] for k in ("guest_connected", "host_connected", "outvq_full")]
            counts = [fields[k] for k in ("bytes_sent", "bytes_received", "bytes_discarded")]
            if all(f in ("0", "1") for f in flags) and all(re.fullmatch("[0-9]{1,20}", n) for n in counts):
                yield " ".join(["BARISTA_PORT", match[1], *flags, *counts])
        except (OSError, UnicodeError, KeyError):
            continue  # debugfs can be unavailable or a port can disappear.


def kernel_heartbeat():
    while True:
        try:
            # serial-getty may revoke previously opened descriptors at login.
            fd = os.open("/dev/ttyS0", os.O_WRONLY | os.O_NONBLOCK | os.O_NOCTTY)
            try:
                uptime_ms = time.monotonic_ns() // 1_000_000
                os.write(fd, f"\nBARISTA_HEARTBEAT {uptime_ms}\n".encode("ascii"))
                for record in port_counters():
                    os.write(fd, f"\n{record}\n".encode("ascii"))
            finally:
                os.close(fd)
        except OSError:
            pass
        time.sleep(5)


def start_heartbeat():
    try:
        if KERNEL_TRACE.read_bytes().rstrip(b"\0") == b"1":
            return subprocess.Popen([sys.executable, __file__, "--kernel-heartbeat"],
                                    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass
    return None


def control_main():
    import dbus
    busid = BUSID.read_bytes().rstrip(b"\0").decode() if BUSID.exists() else None
    if busid and not re.fullmatch(r"[1-9]\d*-\d+(?:\.\d+)*", busid):
        raise ValueError("Invalid configured USB bus ID")
    # Keep one D-Bus connection for the lifetime of the control session. The
    # Linux service stops its worker when the D-Bus caller that owns it exits.
    bus = dbus.SystemBus(private=True)
    try:
        service = dbus.Interface(bus.get_object("org.barista.Service1", "/org/barista/Service1"),
                                 "org.barista.Service1")
        deadline = time.monotonic() + 15
        while not CONTROL.exists() and time.monotonic() < deadline:
            time.sleep(0.1)
        with CONTROL.open("r+b", buffering=0) as channel:
            serve(channel, GuestControl(service, busid))
    finally:
        bus.close()


if __name__ == "__main__":
    if sys.argv[1:] == ["--control"]:
        heartbeat = start_heartbeat()
        try:
            control_main()
        finally:
            if heartbeat is not None:
                heartbeat.terminate()
    elif len(sys.argv) == 3 and sys.argv[1] == "--verify-runtime":
        verify_runtime(sys.argv[2])
    elif sys.argv[1:] == ["--kernel-heartbeat"]:
        kernel_heartbeat()
    else:
        status_probe()
