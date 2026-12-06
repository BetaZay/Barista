"""Build and cold-boot the offline Linux backend using QEMU on Windows or Linux."""

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import uuid

import pycdlib

from windows_guest_identity import UnprovenPackage, file_digest, guest_ids


ROOT = Path(__file__).resolve().parents[1]
GUEST = ROOT / "packaging" / "windows" / "guest"


def make_seed(output, engine=None, gamepad_qp=None, package=None, version=None, snapshot=None):
    files = []
    for source, destination in (
        (GUEST / "prepare.sh", "/opt/barista-test/prepare.sh"),
        (GUEST / "dispatch.sh", "/opt/barista-test/dispatch.sh"),
        (GUEST / "update.py", "/opt/barista-test/update.py"),
        (GUEST / "runtime-files", "/opt/barista-test/runtime-files"),
        (GUEST / "configure-engine.sh", "/opt/barista-test/configure-engine.sh"),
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
    if not package:
        files.append({"path": "/opt/barista-test/install.sh", "permissions": "0644",
                      "content": (ROOT / "install.sh").read_text(encoding="utf-8")})
    if gamepad_qp is not None:
        files.append({"path": "/etc/barista/gamepad-video-qp", "permissions": "0644",
                      "content": f"{gamepad_qp}\n"})
    if package:
        files.extend([
            {"path": "/opt/barista-test/package-version", "permissions": "0644", "content": version + "\n"},
            {"path": "/opt/barista-test/ubuntu.sources", "permissions": "0644", "content": (
                "Types: deb\n"
                f"URIs: https://snapshot.ubuntu.com/ubuntu/{snapshot}/\n"
                "Suites: noble noble-updates noble-security\n"
                "Components: main restricted universe multiverse\n"
                "Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n"
                "Check-Valid-Until: no\n")},
        ])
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
    if package:
        image.add_file(str(package.resolve(strict=True)), "/BARISTA.DEB;1", rr_name="barista.deb")
    image.write(str(output))
    image.close()


def seed_guest_ids(seed, recipe, witness, work):
    """Verify and fingerprint the files actually present on a provisioning ISO."""
    if file_digest(seed) != recipe["seedSha256"]:
        raise ValueError(f"seed digest differs from {seed.parent / 'recipe.json'}")
    iso = pycdlib.PyCdlib()
    iso.open(str(seed))
    try:
        walked = list(iso.walk(rr_path="/"))
        if len(walked) != 1 or walked[0][1] or set(walked[0][2]) != {"user-data", "meta-data", "barista.deb"}:
            raise ValueError("unrecognized files in provisioning seed")
        config_file = io.BytesIO()
        iso.get_file_from_iso_fp(config_file, rr_path="/user-data")
        header, data = config_file.getvalue().split(b"\n", 1)
        if header != b"#cloud-config":
            raise ValueError("expected cloud-config in the tested seed")
        meta = io.BytesIO()
        iso.get_file_from_iso_fp(meta, rr_path="/meta-data")
        package = work / "seed-package.deb"
        with package.open("wb") as stream:
            iso.get_file_from_iso_fp(stream, rr_path="/barista.deb")
        return guest_ids(recipe, json.loads(data), json.loads(meta.getvalue()), package, witness)
    finally:
        iso.close()


def build_provision_seed(argv):
    parser = argparse.ArgumentParser(prog=f"{Path(__file__).name} seed",
                                     description="Create the Windows provisioning seed from the tested Linux DEB.")
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--build-inputs", required=True, type=Path,
                        help="native build witness from windows-guest-build-inputs.py")
    parser.add_argument("--legacy-provision", type=Path, action="append", default=[],
                        help="old provisioning directory whose exact seed may qualify for migration")
    parser.add_argument("--version", required=True, help="Barista application version")
    parser.add_argument("--source", required=True, help="full source commit of the tested package")
    parser.add_argument("--output", required=True, type=Path, help="new directory for seed.iso and recipe.json")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", args.version) or not re.fullmatch(r"[0-9a-f]{40}", args.source):
        parser.error("expected a numeric Barista version and a full Git commit")
    package = args.package.resolve(strict=True)
    fields = subprocess.check_output([
        "dpkg-deb", "--show", "--showformat=${Package}\n${Architecture}\n${Version}\n", package
    ], text=True).splitlines()
    if len(fields) != 3 or fields[:2] != ["barista", "amd64"] or not re.fullmatch(
            re.escape(args.version) + r"-[0-9]+", fields[2]):
        parser.error("expected the tested amd64 Barista package for this version")
    package_version = fields[2]
    pins = json.loads((GUEST / "base.json").read_text(encoding="utf-8"))
    if (not re.fullmatch(r"[0-9a-f]{64}", pins["baseSha256"])
            or not re.fullmatch(r"[0-9]{8}T[0-9]{6}Z", pins["aptSnapshot"])):
        parser.error("invalid pinned Ubuntu digest or snapshot")
    output = args.output.resolve()
    if output.exists():
        parser.error("provisioning output directory already exists")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temporary:
        work = Path(temporary)
        payload = work / "provision"
        payload.mkdir()
        seed = payload / "seed.iso"
        make_seed(seed, gamepad_qp=pins["gamepadQp"], package=package, version=package_version, snapshot=pins["aptSnapshot"])
        recipe = {**pins, "seedSha256": file_digest(seed), "version": args.version, "source": args.source,
                  "packageVersion": package_version}
        witness = json.loads(args.build_inputs.read_text(encoding="utf-8"))
        recipe["backendId"], recipe["environmentId"] = seed_guest_ids(seed, recipe, witness, work)
        compatible = set()
        for legacy in args.legacy_provision:
            old = json.loads((legacy / "recipe.json").read_text(encoding="utf-8"))
            try:
                old_backend, _ = seed_guest_ids(legacy / "seed.iso", old, witness, work)
            except UnprovenPackage:
                print(f"Skipping {legacy}: no matching native package witness.", flush=True)
                continue
            if old_backend == recipe["backendId"]:
                compatible.add(old["seedSha256"])
        if compatible:
            recipe["compatibleSeedSha256"] = sorted(compatible)
        (payload / "recipe.json").write_text(json.dumps(recipe, indent=2) + "\n", encoding="utf-8")
        payload.rename(output)


def accelerator_args(accel):
    args = ["-machine", f"accel={accel}"]
    if "tcg" in accel.split(":"):
        args += ["-cpu", "max"]
    return args


def boot(qemu, accel, work, stage, network):
    report = work / (stage + "-result.txt")
    args = [str(qemu), *accelerator_args(accel), "-m", "3072", "-smp", "2", "-display", "none",
            "-monitor", "none", "-no-reboot", "-drive", "file=guest.qcow2,if=virtio,format=qcow2,discard=unmap",
            "-serial", "file:" + stage + "-console.log", "-serial", "file:" + report.name]
    if network:
        args += ["-drive", "file=seed.iso,media=cdrom,readonly=on", "-nic", "user,model=virtio-net-pci"]
    else:
        args += ["-nic", "none"]
        if stage == "update":
            args += ["-drive", "file=seed.iso,media=cdrom,readonly=on", "-fw_cfg", "name=opt/barista/update,string=1"]
    print(f"Booting {stage} with {accel}. Console: {work / (stage + '-console.log')}", flush=True)
    subprocess.run(args, cwd=work, check=True, timeout=5400 if network else 900)
    lines = report.read_text(errors="replace").splitlines()
    print("\n".join(lines), flush=True)
    if "BARISTA " + stage + " OK" not in lines:
        raise RuntimeError(f"{stage} failed. See the console log in {work}.")


def check_standalone(qemu, accel, work, disk, package_version=None):
    """Cold-boot the published bytes with the same control/state devices as the Windows service."""
    with tempfile.TemporaryDirectory(dir=work) as temp, socket.create_server(("127.0.0.1", 0)) as listener:
        state = Path(temp) / "state.raw"
        with state.open("xb") as stream:
            stream.truncate(64 << 20)
        # QEMU's -drive syntax escapes literal commas by doubling them.
        disk_path = str(disk).replace(",", ",,")
        state_path = str(state).replace(",", ",,")
        args = [qemu, *accelerator_args(accel), "-m", "2048", "-smp", "2", "-display", "none", "-monitor", "none",
                "-no-reboot", "-nic", "none", "-serial", "file:control-console.log", "-serial", "file:control-result.txt",
                "-drive", f"file={disk_path},snapshot=on,if=none,id=os,format=qcow2",
                "-device", "virtio-blk-pci,drive=os,bootindex=1",
                "-drive", f"file={state_path},if=none,id=state,format=raw",
                "-device", "virtio-blk-pci,drive=state,serial=barista-state",
                "-fw_cfg", "name=opt/barista/control,string=1", "-device", "virtio-serial-pci",
                "-chardev", f"socket,id=control,host=127.0.0.1,port={listener.getsockname()[1]},server=off",
                "-device", "virtserialport,chardev=control,name=org.barista.control.1"]
        with subprocess.Popen(args, cwd=work) as vm:
            try:
                listener.settimeout(45)
                channel, _ = listener.accept()
                with channel, channel.makefile("rwb", buffering=0) as stream:
                    channel.settimeout(480)
                    if json.loads(stream.readline(65536)).get("ready") is not True:
                        raise RuntimeError("Guest control channel did not become ready")
                    for method in ("GetStatus", "ListAdapters", "Shutdown"):
                        request_id = uuid.uuid4().hex
                        channel.sendall(json.dumps({"id": request_id, "method": method, "version": 1}).encode() + b"\n")
                        reply = json.loads(stream.readline(65536))
                        if reply.get("id") != request_id or reply.get("ok") is not True:
                            raise RuntimeError(f"Guest {method} failed: {reply}")
                        result = reply["result"]
                        if method == "GetStatus" and not (result["phase"] == "idle" and result["needsPairing"]
                                                           and result["engineInstalled"] and result["hostapdInstalled"]):
                            raise RuntimeError("Packaged guest did not report a clean idle engine")
                        if method == "GetStatus" and package_version and result["serviceVersion"] != package_version.split("-")[0]:
                            raise RuntimeError(f"Guest service version {result['serviceVersion']} differs from {package_version}")
                        if method == "ListAdapters" and result != []:
                            raise RuntimeError("Unexpected radio in the offline acceptance guest")
                if vm.wait(timeout=180):
                    raise RuntimeError("Guest shutdown failed")
            finally:
                if vm.poll() is None:
                    vm.kill()
    print("Standalone guest accepted GetStatus, ListAdapters and Shutdown with no network or USB.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path, help="Ubuntu 24.04 amd64 cloud image")
    parser.add_argument("--sha256", required=True, help="digest from an authenticated Ubuntu manifest")
    parser.add_argument("--output", required=True, type=Path, help="new directory for this trial")
    parser.add_argument("--qemu-dir", type=Path, help="QEMU binaries (defaults to Program Files/qemu on Windows or PATH on Linux)")
    parser.add_argument("--accel", choices=("whpx", "kvm", "tcg"), help="QEMU accelerator (auto-detected by default)")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--engine", type=Path, help="Linux x64 Barista engine built from this checkout")
    source.add_argument("--package", type=Path, help="amd64 Barista .deb to install from this run")
    source.add_argument("--seed", type=Path, help="use an existing provisioning seed ISO verbatim")
    parser.add_argument("--package-version", help="expected version of --package")
    parser.add_argument("--apt-snapshot", help="UTC Ubuntu archive snapshot used with --package")
    parser.add_argument("--standalone", type=Path, help="new standalone compressed qcow2 path")
    parser.add_argument("--check-update", action="store_true",
                        help="apply the supplied backend seed offline to an overlay of the finished environment")
    parser.add_argument("--gamepad-qp", type=int, choices=(28, 30, 32),
                        help="set the guest encoder quantizer for a hardware comparison")
    args = parser.parse_args()
    if args.gamepad_qp is not None and not (args.engine or args.package):
        parser.error("--gamepad-qp requires an engine built with DRCD_GAMEPAD_QP support")
    if args.package:
        if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9]+)?", args.package_version or ""):
            parser.error("--package requires --package-version with the full Debian package version")
        if not re.fullmatch(r"[0-9]{8}T[0-9]{6}Z", args.apt_snapshot or ""):
            parser.error("--package requires --apt-snapshot YYYYMMDDTHHMMSSZ")
    elif args.apt_snapshot or (args.package_version and not args.seed):
        parser.error("--apt-snapshot requires --package; --package-version requires --package or --seed")
    standalone = args.standalone.resolve() if args.standalone else None
    if args.check_update and not (args.seed and args.package_version and standalone):
        parser.error("--check-update requires --seed, --package-version and --standalone")
    if standalone and standalone.exists():
        parser.error("standalone output already exists")
    base = args.base.resolve(strict=True)
    with base.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != args.sha256.lower():
        parser.error("base image SHA-256 mismatch")
    work = args.output.resolve()
    if standalone == work / "guest.qcow2":
        parser.error("standalone output must differ from the writable overlay")
    work.mkdir(parents=True, exist_ok=False)
    if args.seed:
        shutil.copyfile(args.seed, work / "seed.iso")
    else:
        make_seed(work / "seed.iso", args.engine, args.gamepad_qp, args.package, args.package_version, args.apt_snapshot)
    qemu_dir = args.qemu_dir or (Path("C:/Program Files/qemu") if os.name == "nt" else None)
    suffix = ".exe" if os.name == "nt" else ""
    def executable(name):
        filename = name + suffix
        path = qemu_dir / filename if qemu_dir else shutil.which(filename)
        if not path or not Path(path).is_file():
            parser.error(f"QEMU executable missing: {filename}")
        return str(Path(path).resolve())
    qemu_img = executable("qemu-img")
    qemu = executable("qemu-system-x86_64")
    # Let QEMU try KVM itself. Hosted runners can allow Python to open
    # /dev/kvm while denying QEMU access to the same device.
    accel = args.accel or ("whpx" if os.name == "nt" else "kvm:tcg")
    subprocess.run([qemu_img, "create", "-q", "-f", "qcow2", "-F", "qcow2",
                    "-b", str(base), "guest.qcow2", "16G"], cwd=work, check=True)
    boot(qemu, accel, work, "prepare", network=True)
    boot(qemu, accel, work, "check", network=False)
    if standalone:
        standalone.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=standalone.parent) as temp:
            disk = Path(temp) / "standalone.qcow2"
            subprocess.run([qemu_img, "convert", "-c", "-f", "qcow2", "-O", "qcow2",
                            str(work / "guest.qcow2"), str(disk)], check=True)
            info = json.loads(subprocess.check_output([qemu_img, "info", "--output=json", str(disk)]))
            if info["format"] != "qcow2" or info.get("backing-filename") or info["format-specific"]["data"].get("data-file"):
                raise RuntimeError("standalone output requires all qcow2 data in one file")
            subprocess.run([qemu_img, "check", "-q", str(disk)], check=True)
            check_standalone(qemu, accel, work, disk, args.package_version)
            if args.check_update:
                update = work / "update-test"
                update.mkdir()
                shutil.copyfile(work / "seed.iso", update / "seed.iso")
                subprocess.run([qemu_img, "create", "-q", "-f", "qcow2", "-F", "qcow2",
                                "-b", str(disk), "guest.qcow2"], cwd=update, check=True)
                boot(qemu, accel, update, "update", network=False)
                check_standalone(qemu, accel, update, update / "guest.qcow2", args.package_version)
            disk.replace(standalone)


if __name__ == "__main__":
    if sys.argv[1:2] == ["seed"]:
        build_provision_seed(sys.argv[2:])
    else:
        main()
