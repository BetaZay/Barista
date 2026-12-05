"""Verify the Linux job's exported artifact before handing it to CPack."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys


def validate_msi_version(value):
    if not re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", value, re.ASCII):
        raise ValueError("MSI ProductVersion must be numeric major.minor.build")
    if any(int(part) > limit for part, limit in zip(value.split("."), (255, 255, 65535))):
        raise ValueError("Windows Installer ProductVersion exceeds 255.255.65535")


def verify(directory, qemu_img):
    guest = directory / "guest.qcow2"
    checksum = (directory / "guest.qcow2.sha256").read_text(encoding="ascii").strip()
    match = re.fullmatch(r"([0-9a-fA-F]{64})\s+\*?guest\.qcow2", checksum)
    with guest.open("rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    if not match or digest != match[1].lower():
        raise ValueError("Guest SHA-256 differs from the Linux artifact manifest")
    info = json.loads(subprocess.check_output([qemu_img, "info", "--output=json", guest]))
    data = info.get("format-specific", {}).get("data", {})
    if (info.get("format") != "qcow2" or info.get("backing-filename")
            or info.get("full-backing-filename") or data.get("data-file")):
        raise ValueError("A standalone qcow2 including its own data is required")
    subprocess.run([qemu_img, "check", "-q", "-f", "qcow2", guest], check=True)
    print(f"Verified standalone guest {digest}")


if __name__ == "__main__":
    validate_msi_version(sys.argv[3])
    verify(Path(sys.argv[1]), sys.argv[2])
