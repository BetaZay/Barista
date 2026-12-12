"""Probe a real USB/IP radio, then optionally run a bounded GamePad pairing trial."""

import json
from contextlib import contextmanager, nullcontext
import os
from pathlib import Path
import re
import signal
import socket
import subprocess
import threading
import time


def run(*args):
    return subprocess.check_output(args, text=True, timeout=30).strip()


def write_usb(port, data, stopped):
    pending = memoryview(data)
    delay = 0.001
    while pending:
        written = os.write(port, pending)
        if written:
            pending = pending[written:]
            delay = 0.001
            continue
        # virtio_console can report zero when it cannot queue a buffer.
        # Preserve the USB/IP byte stream and yield until the port progresses.
        if stopped.wait(delay):
            return False
        delay = min(0.050, delay * 2)
    return True


def attach(busid):
    # The USB/IP client requires a TCP socket to pass to the vhci kernel driver.
    # Relay that single local connection over a dedicated virtio port to usbipd.
    port = os.open("/dev/virtio-ports/org.barista.usb.1", os.O_RDWR)
    listener = socket.create_server(("127.0.0.1", 3240))

    def relay():
        conn, _ = listener.accept()
        listener.close()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        stopped = threading.Event()

        def disconnect():
            stopped.set()
            try:
                conn.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass  # The other direction may already have closed the socket.

        def outbound():
            try:
                while data := conn.recv(65536):
                    if not write_usb(port, data, stopped):
                        return
            finally:
                # A failed outbound relay must also wake the local USB/IP client.
                disconnect()

        threading.Thread(target=outbound, daemon=True).start()
        with conn:
            try:
                while data := os.read(port, 65536):
                    conn.sendall(data)
            finally:
                disconnect()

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


def trace_rtw88_functions(trace):
    wanted = {"rtw_tx_report_enqueue", "rtw_tx_report_handle", "rtw_tx_report_purge_timer",
              "rtw_fw_c2h_cmd_rx_irqsafe", "rtw_fw_c2h_cmd_handle", "rtw_ops_bss_info_changed",
              "rtw_fw_download_rsvd_page", "rtw_send_rsvd_page_h2c"}
    # Compiler-generated suffixes and the available tracers vary with the kernel.
    with (trace.parents[1] / "available_filter_functions").open() as available:
        names = [line.split()[0] for line in available if line.startswith("rtw_")
                 and line.split()[0].partition(".")[0] in wanted]
    if names:
        (trace / "set_ftrace_filter").write_text("\n".join(names))
        (trace / "current_tracer").write_text("function")
    return names


@contextmanager
def trace_management_tx(driver, send):
    # A private tracefs instance keeps this trial independent of other tracers.
    trace = Path("/sys/kernel/tracing/instances") / f"barista-pair-{os.getpid()}"
    functions = []
    trace.mkdir()
    try:
        events = trace / "events/cfg80211"
        for name in ("rdev_mgmt_tx", "cfg80211_mgmt_tx_status"):
            (events / name / "enable").write_text("1")
        if driver.startswith(("rtw88_", "rtw_")):
            try:
                functions = trace_rtw88_functions(trace)
            except OSError as exc:
                send(event="trace-warning", message=f"rtw88 function tracing unavailable: {exc.strerror}")
        send(event="trace-ready", functions=functions)
        yield
    finally:
        try:
            (trace / "tracing_on").write_text("0")
            for line in (trace / "trace").read_text().splitlines():
                if "cfg80211_mgmt_tx_status:" in line or "rdev_mgmt_tx:" in line:
                    send(event="management-tx", detail=line.strip())
                elif not line.startswith("#") and any(name in line for name in functions):
                    send(event="driver-trace", detail=line.strip())
        finally:
            trace.rmdir()


def native_cli(radio, request, send):
    import queue
    cli = "/usr/bin/barista-cli"
    code = request["code"]
    args = ["dbus-run-session", "--", cli, "--pair", "--mode", "real",
            "--interface", radio["interface"], "--country", request["country"], "--code", code]
    # The CLI owns the D-Bus session and prints its own ready prompt.
    child = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             start_new_session=True, text=True)
    lines = queue.Queue()

    def read_output():
        for line in child.stdout:
            lines.put(line.strip())
        lines.put(None)

    threading.Thread(target=read_output, daemon=True).start()
    try:
        deadline = time.monotonic() + 210
        while time.monotonic() < deadline:
            try:
                line = lines.get(timeout=1)
            except queue.Empty:
                continue
            if line is None:
                if child.wait() != 0:
                    raise RuntimeError("Native CLI exited unsuccessfully")
                break
            if line.startswith("Pair now:"):
                send(event="native-ready", prompt=line)
            elif line.startswith(("Phase:", "GamePad connected:", "Error:", "barista:")):
                send(event="cli", message=line.replace(radio["interface"], "<radio>"))
                if line == "GamePad connected: yes":
                    break
    finally:
        if child.poll() is None:
            os.killpg(child.pid, signal.SIGINT)
            try:
                child.wait(timeout=15)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                child.wait()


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
            if request.get("nativeCli") is True:
                with trace_management_tx(radio["driver"], send) if request.get("traceTx") is True else nullcontext():
                    native_cli(radio, request, send)
                return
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
