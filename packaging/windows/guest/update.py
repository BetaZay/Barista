"""Apply the Windows installer's verified seed to a private candidate disk, offline."""

import json
from pathlib import Path
import re
import subprocess
import sys


GUEST = Path("/opt/barista-test")


def update(seed):
    header, config = (seed / "user-data").read_bytes().split(b"\n", 1)
    if header != b"#cloud-config":
        raise ValueError("expected the packaged cloud config")
    files = {item["path"]: item for item in json.loads(config)["write_files"]}
    package = seed / "barista.deb"
    version = files[str(GUEST / "package-version")]["content"].strip()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+-[0-9]+", version):
        raise ValueError("invalid guest package version")
    fields = subprocess.check_output([
        "dpkg-deb", "--show", "--showformat=${Package}\n${Architecture}\n${Version}\n", package
    ], text=True).splitlines()
    if fields != ["barista", "amd64", version]:
        raise ValueError("update seed does not contain the requested Barista package")

    subprocess.run(["systemctl", "stop", "barista.service"], check=True)
    subprocess.run(["dpkg", "--force-confnew", "--force-confmiss", "--install", package], check=True)
    installed = subprocess.check_output(["dpkg-query", "-W", "-f=${Status}\n${Version}", "barista"], text=True)
    if installed.splitlines() != ["install ok installed", version]:
        raise RuntimeError("the guest package was not fully installed")

    # Use the base's allowlist. Bootstrap files and the update program itself
    # are immutable and any change to them selects a different environment.
    for name in (GUEST / "runtime-files").read_text().splitlines():
        path = Path(name)
        if name not in files and not path.exists():
            continue  # Optional QP setting on development seeds.
        item = files[name]
        path.write_bytes(item["content"].encode())
        path.chmod(int(item["permissions"], 8))
    subprocess.run(["sh", GUEST / "configure-engine.sh"], check=True)
    subprocess.run(["systemctl", "start", "barista.service"], check=True)
    subprocess.run([sys.executable, GUEST / "status.py", "--verify-runtime", version], check=True)
    subprocess.run(["systemctl", "stop", "barista.service"], check=True)


if __name__ == "__main__":
    update(Path(sys.argv[1]))
