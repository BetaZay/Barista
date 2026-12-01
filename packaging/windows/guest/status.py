"""Answer one read-only status request on a private virtio serial port."""

import json
import re
import subprocess


def main():
    with open("/dev/virtio-ports/org.barista.status.1", "r+b", buffering=0) as channel:
        channel.write(b'{"version":1,"ready":true}\n')
        line = channel.readline(1025)
        if len(line) > 1024 or not line.endswith(b"\n"):
            raise ValueError("invalid request length")
        request = json.loads(line)
        if (request.get("version") != 1 or request.get("method") != "GetStatus"
                or not re.fullmatch("[0-9a-f]{32}", request.get("id", ""))):
            raise ValueError("invalid status request")
        bus = subprocess.run(
            ["busctl", "--system", "--json=short", "call", "org.barista.Service1",
             "/org/barista/Service1", "org.barista.Service1", "GetStatus"],
            capture_output=True, check=True, timeout=15,
        )
        fields = json.loads(bus.stdout)["data"][0]
        response = {name: fields[name]["data"] for name in
                    ("apiVersion", "serviceVersion", "phase", "running", "connected")}
        response.update(version=1, id=request["id"])
        channel.write(json.dumps(response).encode() + b"\n")


if __name__ == "__main__":
    main()
