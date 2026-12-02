"""Build and cold-boot a disposable Linux backend with Windows QEMU and no radio."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import uuid

import pycdlib


ROOT = Path(__file__).resolve().parents[1]
GUEST = ROOT / "packaging" / "windows" / "guest"


def make_seed(output, engine=None, gamepad_qp=None):
    files = []
    for source, destination in (
        (ROOT / "install.sh", "/opt/barista-test/install.sh"),
        (GUEST / "prepare.sh", "/opt/barista-test/prepare.sh"),
        (GUEST / "engine.sh", "/opt/barista-test/engine.sh"),
        (GUEST / "home-menu-assets.sh", "/opt/barista-test/home-menu-assets.sh"),
        (GUEST / "check.sh", "/opt/barista-test/check.sh"),
        (GUEST / "status.py", "/opt/barista-test/status.py"),
        (GUEST / "media.py", "/opt/barista-test/media.py"),
        (GUEST / "radio.py", "/opt/barista-test/radio.py"),
        (GUEST / "check.service", "/etc/systemd/system/barista-guest-check.service"),
    ):
        files.append({"path": destination, "permissions": "0644",
                      "content": source.read_text(encoding="utf-8")})
    if gamepad_qp is not None:
        files.append({"path": "/etc/barista/gamepad-video-qp", "permissions": "0644",
                      "content": f"{gamepad_qp}\n"})
    config = {"users": [], "ssh_pwauth": False, "disable_root": True,
              "write_files": files, "runcmd": [["sh", "/opt/barista-test/prepare.sh"]]}
    image = pycdlib.PyCdlib()
    image.new(interchange_level=3, vol_ident="cidata", rock_ridge="1.09")
    for name, content in (
        ("user-data", "#cloud-config\n" + json.dumps(config)),
        ("meta-data", json.dumps({"instance-id": str(uuid.uuid4()), "local-hostname": "barista-lab"})),
    ):
        data = content.encode()
        image.add_fp(io.BytesIO(data), len(data), "/" + name.upper().replace("-", "_") + ".;1",
                     rr_name=name)
    if engine:
        image.add_file(str(engine.resolve(strict=True)), "/ENGINE.;1", rr_name="barista-engine")
    image.write(str(output))
    image.close()


def boot(qemu, work, stage, network):
    report = work / (stage + "-result.txt")
    args = [str(qemu), "-accel", "whpx", "-m", "3072", "-smp", "2", "-display", "none",
            "-monitor", "none", "-no-reboot", "-drive", "file=guest.qcow2,if=virtio,format=qcow2,discard=unmap",
            "-drive", "file=seed.iso,media=cdrom,readonly=on",
            "-serial", "file:" + stage + "-console.log", "-serial", "file:" + report.name]
    args += ["-nic", "user,model=virtio-net-pci"] if network else ["-nic", "none"]
    print(f"Booting {stage}. Console: {work / (stage + '-console.log')}", flush=True)
    subprocess.run(args, cwd=work, check=True, timeout=1800 if network else 240)
    lines = report.read_text(errors="replace").splitlines()
    print("\n".join(lines), flush=True)
    if "BARISTA " + stage + " OK" not in lines:
        raise RuntimeError(f"{stage} failed. See the console log in {work}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path, help="Ubuntu 24.04 amd64 cloud image")
    parser.add_argument("--sha256", required=True, help="digest from an authenticated Ubuntu manifest")
    parser.add_argument("--output", required=True, type=Path, help="new directory for this trial")
    parser.add_argument("--qemu-dir", type=Path, default=Path("C:/Program Files/qemu"))
    parser.add_argument("--engine", type=Path, help="Linux x64 Barista engine built from this checkout")
    parser.add_argument("--gamepad-qp", type=int, choices=(28, 30, 32),
                        help="set the guest encoder quantizer for a hardware comparison")
    args = parser.parse_args()
    if args.gamepad_qp is not None and not args.engine:
        parser.error("--gamepad-qp requires an engine built with DRCD_GAMEPAD_QP support")
    base = args.base.resolve(strict=True)
    with base.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != args.sha256.lower():
        parser.error("base image SHA-256 mismatch")
    work = args.output.resolve()
    work.mkdir(parents=True, exist_ok=False)
    make_seed(work / "seed.iso", args.engine, args.gamepad_qp)
    qemu = args.qemu_dir.resolve()
    subprocess.run([str(qemu / "qemu-img.exe"), "create", "-q", "-f", "qcow2", "-F", "qcow2",
                    "-b", str(base), "guest.qcow2", "16G"], cwd=work, check=True)
    boot(qemu / "qemu-system-x86_64.exe", work, "prepare", network=True)
    boot(qemu / "qemu-system-x86_64.exe", work, "check", network=False)


if __name__ == "__main__":
    main()
