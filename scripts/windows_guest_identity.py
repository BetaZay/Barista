"""Identify the Linux code and configuration that run inside the Windows guest."""

import copy
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile


PROGRAMS = {
    "usr/bin/barista-cli": "app/barista-cli",
    "usr/libexec/barista/barista-engine": "app/drcd",
    "usr/libexec/barista/barista-service": "app/barista-service",
}
DIGEST = re.compile(r"[0-9a-f]{64}")


class UnprovenPackage(ValueError):
    """The Debian builder did not attest this package's stamped binaries."""


def file_digest(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def object_digest(value):
    data = json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode()
    return hashlib.sha256(data).hexdigest()


def guest_path(name):
    # Includes new runtime payloads by default. The graphical desktop and
    # native capture tools are never launched in the managed Linux guest.
    return name not in {
        "usr/bin/barista", "usr/bin/barista-capture", "usr/libexec/barista/barista-capture-helper",
        "usr/share/barista/build-info", "usr/share/barista/Figtree-OFL.txt",
        "usr/share/polkit-1/actions/org.barista.capture-session.policy",
    } and not name.startswith((
        "usr/share/applications/", "usr/share/pixmaps/", "usr/share/icons/", "usr/share/licenses/",
        "usr/share/doc/", "usr/libexec/barista/capture-analysis/",
    ))


def package_inputs(package):
    metadata = {}
    payload = {}
    fields = ("Package", "Version", "Architecture", "Pre-Depends", "Depends", "Recommends", "Breaks",
              "Conflicts", "Provides", "Replaces", "Multi-Arch")
    values = subprocess.check_output(["dpkg-deb", "--show", "--showformat=" + "".join(
        "${" + field + "}\n" for field in fields), package], text=True).splitlines()
    control = dict(zip(fields, values, strict=True))
    version = control.pop("Version")
    for option in ("--fsys-tarfile", "--ctrl-tarfile"):
        directories = {}
        with tempfile.TemporaryFile() as stream:
            subprocess.run(["dpkg-deb", option, package], stdout=stream, check=True)
            stream.seek(0)
            with tarfile.open(fileobj=stream, mode="r:") as archive:
                for member in archive:
                    name = member.name.removeprefix("./")
                    if option == "--fsys-tarfile" and name == "usr/share/barista/build-info":
                        metadata = dict(line.split("=", 1) for line in
                                        archive.extractfile(member).read().decode().splitlines() if "=" in line)
                    if option == "--fsys-tarfile" and not guest_path(name):
                        continue
                    if option == "--ctrl-tarfile" and name in ("control", "md5sums"):
                        continue
                    path = name if option == "--fsys-tarfile" else "DEBIAN/" + name
                    if member.isdir():
                        directories[path] = (member.mode, member.uid, member.gid)
                        continue
                    payload[path] = {
                        "mode": member.mode, "uid": member.uid, "gid": member.gid,
                        "type": member.type.decode(), "link": member.linkname,
                    }
                    if member.isfile():
                        payload[path]["sha256"] = hashlib.file_digest(archive.extractfile(member), "sha256").hexdigest()
        # Only directories containing an installed runtime input affect it.
        ancestors = {parent.as_posix() for path in payload for parent in Path(path).parents}
        for path in ancestors.intersection(directories):
            payload[path] = {"directory": directories[path]}
    if (control["Package"] != "barista" or control["Architecture"] != "amd64"
            or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", metadata.get("version", ""))
            or not re.fullmatch(r"[0-9a-f]{40}", metadata.get("revision", ""))
            or not re.fullmatch(re.escape(metadata["version"]) + r"-[0-9]+", version)):
        raise ValueError("expected an amd64 Barista DEB with matching version and source metadata")
    runtime = {"control": control, "payload": payload}
    extra = {key: value for key, value in metadata.items() if key not in ("version", "revision")}
    if extra:
        runtime["buildInfo"] = extra
    return metadata, version, runtime


def guest_ids(recipe, config, meta, package, witness):
    metadata, package_version, runtime = package_inputs(package)
    if (recipe["source"] != metadata["revision"] or recipe["version"] != metadata["version"]
            or recipe["packageVersion"] != package_version):
        raise ValueError("seed recipe and installed package provenance differ")
    digest = file_digest(package)
    if witness.get("schema") != 1 or not isinstance(witness.get("packages"), dict):
        raise ValueError("unsupported native build witness")
    if digest not in witness["packages"]:
        raise UnprovenPackage("no native build witness for the seed's exact DEB")
    programs = witness["packages"][digest]
    if programs.keys() != PROGRAMS.keys() or not all(DIGEST.fullmatch(value) for value in programs.values()):
        raise ValueError("incomplete native build witness")
    for path, normalized in programs.items():
        runtime["payload"][path]["sha256"] = normalized
    config = copy.deepcopy(config)
    stamps = [item for item in config["write_files"] if item["path"] == "/opt/barista-test/package-version"]
    if len(stamps) != 1 or stamps[0]["content"] != package_version + "\n":
        raise ValueError("cloud-init package version does not match the DEB")
    stamps[0]["content"] = "<matched Debian package version>"
    # Cloud-init gets a fresh instance-id for every ISO. Keep other machine
    # metadata (such as hostname), all provisioning instructions and base bytes.
    meta = dict(meta)
    del meta["instance-id"]
    backend = object_digest({"identityFormat": 1, "baseSha256": recipe["baseSha256"],
                             "aptSnapshot": recipe["aptSnapshot"], "gamepadQp": recipe["gamepadQp"],
                             "cloudConfig": config, "machine": meta, "package": runtime})
    manifests = [item for item in config["write_files"] if item["path"] == "/opt/barista-test/runtime-files"]
    if not manifests:
        return backend, None  # Older disks cannot boot an offline update.
    mutable = set(manifests[0]["content"].splitlines())
    for item in config["write_files"]:
        if item["path"] in mutable:
            # These exact files and their contents are reapplied by update.py.
            item["content"] = "<installed from update seed>"
    # Pin the dependency declarations and package install/upgrade hooks along
    # with Ubuntu, its snapshot, the provisioning steps and maintenance code.
    # An updated DEB supplies the application files without fetching packages.
    environment = object_digest({"environmentFormat": 1, "baseSha256": recipe["baseSha256"],
                                 "aptSnapshot": recipe["aptSnapshot"], "cloudConfig": config, "machine": meta,
                                 "control": runtime["control"], "maintainerFiles": {
                                     name: item for name, item in runtime["payload"].items() if name.startswith("DEBIAN/")
                                 }})
    return backend, environment


def backend_id(recipe, config, meta, package, witness):
    return guest_ids(recipe, config, meta, package, witness)[0]
