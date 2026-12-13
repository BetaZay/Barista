"""Relay authenticated loopback libbarista records to the Linux session's MUG1 socket."""
import hashlib
import hmac
import os
from pathlib import Path
import select
import socket
import struct
import time

PORT = "/dev/virtio-ports/org.barista.media.1"
TOKEN = Path("/sys/firmware/qemu_fw_cfg/by_name/opt/barista/media-token/raw")
MAX_PACKET = 16 + 16384
MEDIA_SOCKET = "/run/barista/media-0.sock"


def receive(port, size, timeout):
    data = bytearray()
    end = time.monotonic() + timeout
    while len(data) < size:
        left = end - time.monotonic()
        if left <= 0 or not select.select([port], [], [], left)[0]:
            raise TimeoutError("Incomplete libbarista record")
        part = os.read(port, size - len(data))
        if not part:
            raise EOFError
        data.extend(part)
    return bytes(data)


def write_all(port, data):
    pending = memoryview(data)
    end = time.monotonic() + 2
    while pending:
        left = end - time.monotonic()
        if left <= 0 or not select.select([], [port], [], left)[1]:
            raise TimeoutError("libbarista client stopped receiving")
        try:
            n = os.write(port, pending)
        except BlockingIOError:
            continue
        if not n:
            raise EOFError
        pending = pending[n:]


def session(port, key, destination=MEDIA_SOCKET):
    if receive(port, 4, 5) != b"BMH1":
        raise ValueError("Unsupported media version")
    client = receive(port, 32, 3)
    server = os.urandom(32)
    nonces = client + server
    write_all(port, server + hmac.digest(key, b"host" + nonces, hashlib.sha256))
    proof = receive(port, 32, 3)
    if not hmac.compare_digest(proof, hmac.digest(key, b"app" + nonces, hashlib.sha256)):
        raise ValueError("Media authentication failed")

    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as mug:
        mug.settimeout(2)
        try:
            mug.connect(destination)
        except OSError:
            write_all(port, b"\0")
            return
        write_all(port, b"\1")
        while True:
            readable = select.select([mug, port], [], [], 5)[0]
            if not readable:
                raise TimeoutError("libbarista heartbeat expired")
            if mug in readable:
                data = mug.recv(MAX_PACKET + 1)
                if len(data) < 16 or len(data) > MAX_PACKET or data[:4] != b"MUG1":
                    return
                write_all(port, struct.pack("<I", len(data)) + data)
            if port in readable:
                length, = struct.unpack("<I", receive(port, 4, 2))
                if not 16 <= length <= MAX_PACKET:
                    raise ValueError("Invalid media record size")
                data = receive(port, length, 2)
                if data[:4] != b"MUG1" or mug.send(data) != length:
                    raise ValueError("Invalid media record")


def main():
    key = bytes.fromhex(TOKEN.read_bytes().rstrip(b"\0").decode("ascii"))
    if len(key) != 32:
        raise ValueError("Invalid media key")
    while True:
        try:
            port = os.open(PORT, os.O_RDWR | os.O_NONBLOCK)
            try:
                session(port, key)
            finally:
                os.close(port)
        except (EOFError, OSError, ValueError):
            # The QEMU port is reusable when the connector or the worker exits.
            time.sleep(0.1)


if __name__ == "__main__":
    main()
