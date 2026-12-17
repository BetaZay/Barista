"""Signed static repositories. Retained build-* releases are immutable archives.

Only the protected, serialized repository workflow calls this script. A failed
assembly never replaces Pages. Stable tags are written only after deployment.
"""
import datetime as dt
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

TARGETS = ("ubuntu-24.04-x86_64", "fedora-44-x86_64", "arch-x86_64")
PATTERN = r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)"
REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
GITHUB_RETRY_DELAYS = (2, 4, 8)
WINDOWS_MSI = "Barista.msi"
WINDOWS_SETUP = "BaristaSetup.exe"


def version(value):
    if not re.fullmatch(PATTERN, value):
        raise ValueError(f"Invalid version: {value!r}")
    result = tuple(map(int, value.split(".")))
    if not result[2]:
        raise ValueError("Development builds cannot be published")
    return result


def run(*args, cwd=None):
    if args[0] == "gh":
        for attempt in range(len(GITHUB_RETRY_DELAYS) + 1):
            result = subprocess.run(args, cwd=cwd, text=True, capture_output=True)
            if result.returncode == 0:
                return result.stdout.strip()
            output = result.stdout + result.stderr
            transient = re.search(r"\bHTTP (?:429|500|502|503|504)\b", output)
            if transient and attempt < len(GITHUB_RETRY_DELAYS):
                delay = GITHUB_RETRY_DELAYS[attempt]
                print(f"Transient GitHub API error; retrying in {delay} seconds", file=sys.stderr)
                time.sleep(delay)
                continue
            if result.stderr:
                print(result.stderr, end="", file=sys.stderr)
            raise subprocess.CalledProcessError(result.returncode, args,
                                                output=result.stdout, stderr=result.stderr)
    return subprocess.check_output(args, cwd=cwd, text=True).strip()


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def valid_sha256(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value) is not None


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")


def sign(path, clear=False, armor=True):
    output = path.with_name("InRelease") if clear else Path(str(path) + ".asc")
    run("gpg", "--batch", "--yes", "--local-user", os.environ["SIGNING_FINGERPRINT"],
        *(["--armor"] if armor else []), "--output", str(output), "--clearsign" if clear else "--detach-sign", str(path))
    return output


def appimage_name(number):
    return f"Barista-{number}-x86_64.AppImage"


def read_manifest(directory):
    run("gpg", "--batch", "--verify", str(directory / "build.json.asc"), str(directory / "build.json"))
    manifest = json.loads((directory / "build.json").read_text())
    version(manifest["version"])
    if set(manifest["packages"]) != set(TARGETS):
        raise ValueError("Archive is missing a supported target")
    # Older signed releases predate the portable Linux download.
    if "appimage" in manifest:
        image = manifest["appimage"]
        if (not isinstance(image, dict) or image.get("file") != appimage_name(manifest["version"])
                or not valid_sha256(image.get("sha256"))):
            raise ValueError("Invalid AppImage archive record")
    if "windows" in manifest:
        win = manifest["windows"]
        if not isinstance(win, dict):
            raise ValueError("Invalid Windows archive record")
        if "file" in win:  # Historical MSI-only or dual-installer archive.
            if (win["file"] != WINDOWS_MSI or not valid_sha256(win.get("sha256"))
                    or not valid_sha256(win.get("guest_sha256"))):
                raise ValueError("Invalid Windows MSI archive record")
        elif "setup" not in win or not valid_sha256(win.get("seed_sha256")):
            raise ValueError("Invalid Windows online archive record")
        if "setup" in win:
            setup = win["setup"]
            if (not isinstance(setup, dict) or setup.get("file") != WINDOWS_SETUP
                    or not valid_sha256(setup.get("sha256"))):
                raise ValueError("Invalid Windows setup archive record")
    return manifest


def windows_installers(windows):
    if "file" in windows:
        yield windows
    if "setup" in windows:
        yield windows["setup"]


def windows_notice(records):
    """Advertise releases with a published online installer and its verification files."""
    required = {"build.json", "build.json.asc", WINDOWS_SETUP, WINDOWS_SETUP + ".asc"}
    channels = {}
    for release in records:
        tag = re.fullmatch(r"(build-|v)(" + PATTERN + ")", release["tag_name"])
        if not tag or release["draft"] or release["prerelease"] != (tag[1] == "build-"):
            continue
        if not required <= {a["name"] for a in release["assets"] if a["state"] == "uploaded"}:
            continue
        channel = "preview" if release["prerelease"] else "stable"
        if channel not in channels or version(tag[2]) > version(channels[channel]["version"]):
            channels[channel] = {"version": tag[2]}
    return {"schema": 1, "channels": channels}


def write_mirror_index(site):
    """Let the legacy Pages host copy a complete, authenticated set of files."""
    index = site / "mirror-index.json"
    signature = index.with_suffix(".json.asc")
    files = {}
    for path in sorted(site.rglob("*")):
        if path.is_symlink():
            raise ValueError("Pages artifact contains a symlink")
        if path.is_file() and path not in (index, signature):
            files[path.relative_to(site).as_posix()] = {"size": path.stat().st_size, "sha256": digest(path)}
    write_json(index, {"schema": 1, "files": files})
    sign(index)
    total = sum(info["size"] for info in files.values()) + index.stat().st_size + signature.stat().st_size
    if total > 900 * 1024 * 1024:
        raise ValueError("Repository exceeds 900 MiB; existing Pages deployment is unchanged")


def write_windows_notice(records):
    path = Path("site/updates/windows-v1.json")
    notice = windows_notice(records)
    write_json(path, notice)
    sign(path)
    # This is the last file written on both initial publication and Stable refresh.
    write_mirror_index(Path("site"))
    return notice


def verify_attachment(directory, item):
    package = directory / item["file"]
    if digest(package) != item["sha256"]:
        raise ValueError(f"Release attachment checksum mismatch: {package.name}")
    run("gpg", "--batch", "--verify", str(package) + ".asc", str(package))


def verify_windows(directory, manifest):
    for installer in windows_installers(manifest["windows"]):
        verify_attachment(directory, installer)


def verify_archive(directory, *, packages_only=False):
    manifest = read_manifest(directory)
    for package in manifest["packages"].values():
        name = package["file"]
        if Path(name).name != name or digest(directory / name) != package["sha256"]:
            raise ValueError("Archive checksum or filename mismatch")
    if not packages_only:
        if "appimage" in manifest:
            verify_attachment(directory, manifest["appimage"])
        if "windows" in manifest:
            verify_windows(directory, manifest)
    return manifest


def retained(builds, stable, now):
    ordered = sorted(builds, key=version)
    stable_versions = sorted(set(stable) & set(builds), key=version)
    keep = set(ordered[-10:]) | set(stable_versions[-3:])
    for number, item in builds.items():
        age = now - dt.datetime.fromisoformat(item["published"])
        if age < dt.timedelta(days=7):
            keep.add(number)
    return keep


def releases():
    pages = run("gh", "api", "--paginate", "--slurp", f"repos/{os.environ['GH_REPO']}/releases")
    return [item for page in json.loads(pages) for item in page]


def download(tag, destination, patterns):
    destination.mkdir(parents=True, exist_ok=True)
    filters = [arg for pattern in patterns for arg in ("--pattern", pattern)]
    run("gh", "release", "download", tag, "--dir", str(destination), "--clobber", *filters)


def download_linux(number, destination):
    download("build-" + number, destination, ["build.json*", "*.deb", "*.rpm", "*.pkg.tar.zst*"])


def appimage_input(directory, number, *, legacy=False):
    images = list(directory.glob("*.AppImage"))
    if legacy and not images:
        return None
    image = directory / appimage_name(number)
    if images != [image] or image.is_symlink() or not image.is_file():
        raise ValueError(f"Expected exactly one tested AppImage named {image.name}")
    # The package job runs the smoke tests. Never execute the upload on the signing host.
    with image.open("rb") as stream:
        header = stream.read(64)
    if (len(header) != 64 or header[:6] != b"\x7fELF\x02\x01" or header[8:11] != b"AI\x02"
            or header[18:20] != b"\x3e\x00" or image.stat().st_size >= 2 * 1024**3):
        raise ValueError("Expected an x86_64 type 2 AppImage that fits in one GitHub Release asset")
    return {"file": image.name, "sha256": digest(image)}


def validate_setup_executable(path):
    size = path.stat().st_size
    if not 0 < size < 2 * 1024**3:
        raise ValueError("The Windows setup executable must fit in one GitHub Release asset")
    # Inspect the DOS and COFF headers without running the file on the publisher.
    with path.open("rb") as stream:
        dos = stream.read(64)
        offset = int.from_bytes(dos[60:64], "little")
        if dos[:2] != b"MZ" or not 64 <= offset <= size - 26:
            raise ValueError("Invalid Windows setup executable")
        stream.seek(offset)
        pe = stream.read(26)
    sections = int.from_bytes(pe[6:8], "little")
    optional_size = int.from_bytes(pe[20:22], "little")
    flags = int.from_bytes(pe[22:24], "little")
    if (pe[:6] != b"PE\0\0\x64\x86" or pe[24:26] != b"\x0b\x02" or
            flags & 0x2002 != 0x0002 or not sections or optional_size < 112 or
            offset + 24 + optional_size + 40 * sections > size):
        raise ValueError("Windows setup must be a PE32+ x64 executable")


def windows_input(number, source, *, archived_windows=None):
    directory = Path("dist")
    meta = json.loads((directory / "windows-build.json").read_text(encoding="utf-8-sig"))
    setup = directory / WINDOWS_SETUP
    if meta.get("version") != number or meta.get("source") != source:
        raise ValueError("Windows CI metadata does not match this build")
    if archived_windows and archived_windows.get("file") == WINDOWS_MSI:
        # Only a retry of an already signed MSI archive uses the old CI format.
        has_setup = "setup" in archived_windows
        if (meta.get("guest_sha256") != archived_windows["guest_sha256"]
                or setup.exists() != has_setup or ("setup_sha256" in meta) != has_setup):
            raise ValueError("Published version is immutable; Windows rerun metadata differs")
        for item in windows_installers(archived_windows):
            path = directory / item["file"]
            key = "msi_sha256" if path.name == WINDOWS_MSI else "setup_sha256"
            if meta.get(key) != item["sha256"] or not path.is_file() or digest(path) != item["sha256"]:
                raise ValueError("Published version is immutable; Windows rerun artifacts differ")
        return archived_windows
    if not setup.is_file():
        raise ValueError("Missing Windows setup executable")
    validate_setup_executable(setup)
    checksum = digest(setup)
    if meta.get("setup_sha256") != checksum or not valid_sha256(meta.get("seed_sha256")):
        raise ValueError("Windows CI metadata does not match this build")
    return {"setup": {"file": WINDOWS_SETUP, "sha256": checksum}, "seed_sha256": meta["seed_sha256"]}


def archive(existing):
    number = os.environ.get("RELEASE_VERSION", "")
    if not number:
        return
    assigned = version(number)
    source = os.environ["RELEASE_SOURCE"]
    if not re.fullmatch(r"[0-9a-f]{40}", source):
        raise ValueError("Invalid source revision")
    tag = "build-" + number
    inputs = list(Path("dist").glob("*.deb")) + list(Path("dist").glob("*.rpm")) + list(Path("dist").glob("*.pkg.tar.zst"))
    if len(inputs) != 3 or len({p.suffix for p in inputs}) != 3:
        raise ValueError("Expected exactly three tested packages")
    unsigned = {p.name: digest(p) for p in inputs}
    previous = next((r for r in existing if r["tag_name"] == tag), None)
    destination = Path("archives") / number
    old = None
    if previous and not previous["draft"]:
        download_linux(number, destination)
        old = verify_archive(destination, packages_only=True)
    image = appimage_input(Path("dist"), number, legacy=old is not None and "appimage" not in old)
    if image:
        unsigned[image["file"]] = image["sha256"]
    windows = windows_input(number, source, archived_windows=old.get("windows") if old else None)
    unsigned.update({item["file"]: item["sha256"] for item in windows_installers(windows)})
    if old is not None:
        if (old["source"] != source or old["unsigned"] != unsigned
                or old.get("windows") != windows or old.get("appimage") != image):
            raise ValueError("Published version is immutable; rerun artifacts differ. Run new CI for a new build number.")
        return
    counters = [version(r["tag_name"][6:]) for r in existing
                if re.fullmatch("build-" + PATTERN, r["tag_name"]) and not r["draft"]]
    if counters and (assigned <= max(counters) or assigned[2] <= max(v[2] for v in counters)):
        raise ValueError("Refusing a backward/reused build counter; preserve the Continuous workflow counter")
    destination.mkdir(parents=True, exist_ok=True)
    packages = {}
    release_files = []
    for package, target in zip(inputs, TARGETS):
        suffix = ".deb" if target.startswith("ubuntu") else ".rpm" if target.startswith("fedora") else ".pkg.tar.zst"
        file = destination / ("barista-" + number + "-" + target + suffix)
        shutil.copy2(package, file)
        release_files.append(file)
        if suffix == ".deb":
            actual = run("dpkg-deb", "-f", str(file), "Version")
            if actual != number + "-1":
                raise ValueError(f"DEB version mismatch: {actual}")
        elif suffix == ".rpm":
            actual = run("rpm", "-qp", "--qf", "%{VERSION}-%{RELEASE}", str(file))
            if actual != number + "-1":
                raise ValueError(f"RPM version mismatch: {actual}")
            run("rpmsign", "--define", "_gpg_name " + os.environ["SIGNING_FINGERPRINT"],
                "--define", "_gpg_path " + os.environ["GNUPGHOME"],
                "--define", "__gpg /usr/bin/gpg", "--addsign", str(file))
        else:
            actual = run("tar", "-xOf", str(file), ".PKGINFO")
            if f"pkgver = {number}-1\n" not in actual + "\n":
                raise ValueError("Arch version mismatch")
            signature = sign(file, armor=False)
            release_files.append(signature.rename(str(file) + ".sig"))
        packages[target] = {"file": file.name, "sha256": digest(file)}
    manifest = {"version": number, "source": source, "run": os.environ["GITHUB_RUN_ID"],
                "published": dt.datetime.now(dt.timezone.utc).isoformat(), "unsigned": unsigned, "packages": packages}
    for item in (*windows_installers(windows), image):
        package = destination / item["file"]
        shutil.copyfile(Path("dist") / package.name, package)
        release_files.extend((package, sign(package)))
    manifest["windows"] = windows
    manifest["appimage"] = image
    verify_windows(destination, manifest)
    verify_attachment(destination, image)
    write_json(destination / "build.json", manifest)
    release_files.extend((destination / "build.json", sign(destination / "build.json")))
    if previous:
        # A draft was never published; recover an interrupted upload.
        run("gh", "release", "delete", tag, "--yes")
    notes = f"Tested build {number} from {source}. Install Linux packages through the Preview repository."
    notes += " The Linux x86_64 AppImage, Windows online setup and their GPG signatures are attached."
    notes += f" [AppImage setup and service options](https://github.com/ProjectBarista/Barista/blob/{source}/docs/appimage.md)."
    run("gh", "release", "create", tag, "--target", source, "--draft", "--prerelease",
        "--title", "Preview " + number, "--notes", notes)
    run("gh", "release", "upload", tag, *map(str, sorted(release_files)))
    run("gh", "release", "edit", tag, "--draft=false")


def build_arch_database(directory, latest, package):
    # repo-add keeps one entry per package name. A shell glob can feed it
    # 0.1.99 after 0.1.100. Keep older files available for pinned downloads
    # but index only the version selected for this channel.
    run("docker", "run", "--rm", "-v", str(directory.resolve()) + ":/repo", "-w", "/repo",
        "archlinux:latest", "repo-add", "barista.db.tar.gz", "./" + package["file"])
    desc = run("tar", "-xOf", str(directory / "barista.db.tar.gz"), "--wildcards", "*/desc")
    expected = {"FILENAME": package["file"], "VERSION": latest + "-1", "SHA256SUM": package["sha256"]}
    for field, value in expected.items():
        if f"%{field}%\n{value}" not in desc.split("\n\n"):
            raise ValueError(f"Arch database {field} does not match the signed build for {latest}")


def prepare():
    fingerprint = os.environ["SIGNING_FINGERPRINT"]
    if not re.fullmatch(r"[A-Fa-f0-9]{40}", fingerprint):
        raise ValueError("Set the full signing-key fingerprint")
    archive(releases())
    records = releases()
    builds = {}
    for item in records:
        tag = item["tag_name"]
        if item["draft"] or not re.fullmatch("build-" + PATTERN, tag):
            continue
        number = tag[6:]
        directory = Path("archives") / number
        if not (directory / "build.json").exists():
            directory.mkdir(parents=True, exist_ok=True)
            run("gh", "release", "download", tag, "--pattern", "build.json*", "--dir", str(directory))
        manifest = read_manifest(directory)
        if manifest["version"] != number:
            raise ValueError("Archive tag/version mismatch")
        attachments = [("Windows", win) for win in windows_installers(manifest.get("windows", {}))]
        if "appimage" in manifest:
            attachments.append(("AppImage", manifest["appimage"]))
        assets = {a["name"]: a for a in item["assets"] if a["state"] == "uploaded"}
        for kind, attachment in attachments:
            name = attachment["file"]
            if name not in assets or name + ".asc" not in assets:
                raise ValueError(f"Missing {kind} assets for {name} on {tag}")
            checksum = assets[name].get("digest")
            if checksum and checksum != "sha256:" + attachment["sha256"]:
                raise ValueError(f"{name} digest does not match the signed manifest on {tag}")
        builds[number] = manifest
    if not builds:
        raise ValueError("No published Preview builds exist")
    published_tags = {r["tag_name"] for r in records if not r["draft"]}
    published_stable = {tag[1:] for tag in published_tags if re.fullmatch("v" + PATTERN, tag)}
    # Persist promotion intent before deployment. If final tagging fails, the
    # next publication completes the authorized promotion instead of reverting.
    pending_stable = {tag.removeprefix("stable-intent-") for tag in published_tags
                      if re.fullmatch("stable-intent-" + PATTERN, tag)}
    stable = published_stable | pending_stable
    promote = os.environ.get("PROMOTE_VERSION", "")
    if promote:
        version(promote)
        if promote not in builds:
            raise ValueError("Only an archived tested Preview may be promoted")
        if stable and version(promote) < max(map(version, stable)):
            raise ValueError("Stable cannot move backward")
        stable.add(promote)
        pending_stable.add(promote)
    if not pending_stable <= set(builds):
        raise ValueError("A pending Stable promotion is missing its Preview archive")
    for number in pending_stable:
        actual = tag_source("v" + number, missing_ok=True)
        if actual is not None and actual != builds[number]["source"]:
            raise ValueError(f"v{number} does not match the signed archive source")
    now = dt.datetime.now(dt.timezone.utc)
    keep = retained(builds, stable, now) | pending_stable
    windows_request = os.environ.get("WINDOWS_PROMOTE_VERSION", "")
    windows_pending = {tag.removeprefix("windows-intent-") for tag in published_tags
                       if re.fullmatch("windows-intent-" + PATTERN, tag)}
    if windows_request:
        version(windows_request)
        if windows_request not in stable:
            raise ValueError("Windows promotion requires a signed Windows Preview and its matching Stable version")
        if windows_request not in builds:
            # An older Stable installer outlives Preview retention. A retry may
            # verify that release, but cannot add any assets without the source archive.
            with tempfile.TemporaryDirectory() as temporary:
                windows_files("v" + windows_request, windows_request, Path(temporary))
            windows_request = ""
        else:
            if "windows" not in builds[windows_request]:
                raise ValueError("The selected Preview predates the Windows installer")
            windows_pending.add(windows_request)
    if not windows_pending <= set(builds):
        raise ValueError("A pending Windows promotion is missing its Preview archive")
    keep |= windows_pending
    for number in keep:
        directory = Path("archives") / number
        download_linux(number, directory)
        manifest = verify_archive(directory, packages_only=True)
        # AppImages live only on Releases. A metadata refresh need not fetch every retained image.
        if number in pending_stable and "appimage" in manifest:
            name = manifest["appimage"]["file"]
            download("build-" + number, directory, [name, name + ".asc"])
            verify_attachment(directory, manifest["appimage"])
    site = Path("site")
    site.mkdir(exist_ok=False)
    (site / "barista.asc").write_text(run("gpg", "--armor", "--export", fingerprint) + "\n")
    shutil.copy2(REPOSITORY_ROOT / "install.sh", site / "install.sh")
    (site / "install.sh").chmod(0o755)
    help_url = f"https://github.com/{os.environ['GH_REPO']}/blob/main/docs/updates.md"
    (site / "index.html").write_text(
        '<!doctype html><title>Barista updates</title><h1>Barista package repositories</h1>'
        f'<p>See <a href="{help_url}">setup instructions</a>.</p>')
    channels = {"preview": sorted(keep, key=version)}
    if stable:
        channels["stable"] = sorted(set(stable) & keep, key=version)
    notice = {"schema": 1, "channels": {}}
    for channel, numbers in channels.items():
        latest = numbers[-1]
        notice["channels"][channel] = {"version": latest, "targets": list(TARGETS)}
        apt = site / "apt/ubuntu/noble"
        pool = apt / "pool" / channel
        rpm = site / "rpm/fedora/44" / channel / "x86_64"
        arch = site / "arch" / channel / "x86_64"
        for directory in (pool, rpm, arch):
            directory.mkdir(parents=True, exist_ok=True)
        for number in numbers:
            for target, directory in zip(TARGETS, (pool, rpm, arch)):
                file = Path("archives") / number / builds[number]["packages"][target]["file"]
                shutil.copy2(file, directory / file.name)
                if target.startswith("arch"):
                    run("gpg", "--batch", "--verify", str(file) + ".sig", str(file))
                    shutil.copy2(str(file) + ".sig", directory / (file.name + ".sig"))
        index = apt / "dists" / channel / "main/binary-amd64"
        index.mkdir(parents=True)
        contents = run("apt-ftparchive", "packages", "pool/" + channel, cwd=apt) + "\n"
        (index / "Packages").write_text(contents)
        (index / "Packages.gz").write_bytes(gzip.compress(contents.encode(), mtime=0))
        suite = apt / "dists" / channel
        expiry = (now + dt.timedelta(days=30)).strftime("%a, %d %b %Y %H:%M:%S +0000")
        release = run("apt-ftparchive", "-o", f"APT::FTPArchive::Release::Suite={channel}",
                      "-o", f"APT::FTPArchive::Release::Codename={channel}",
                      "-o", "APT::FTPArchive::Release::Architectures=amd64",
                      "-o", "APT::FTPArchive::Release::Components=main", "release", ".", cwd=suite)
        (suite / "Release").write_text("Valid-Until: " + expiry + "\n" + release + "\n")
        sign(suite / "Release").rename(suite / "Release.gpg")
        sign(suite / "Release", clear=True)
        run("createrepo_c", str(rpm))
        sign(rpm / "repodata/repomd.xml")
        build_arch_database(arch, latest, builds[latest]["packages"]["arch-x86_64"])
        # Pages forbids symlinks; pacman expects .db and .files aliases.
        for name in ("barista.db", "barista.files"):
            alias = arch / name
            if alias.is_symlink():
                alias.unlink()
            shutil.copy2(arch / (name + ".tar.gz"), alias)
            sign(alias, armor=False).rename(str(alias) + ".sig")
    (site / "updates").mkdir()
    write_json(site / "updates/v1.json", notice)
    windows = write_windows_notice(records)
    if promote and not any(r["tag_name"] == "stable-intent-" + promote for r in records):
        create_promotion_release("stable-intent-" + promote, builds[promote]["source"],
            "--prerelease", "--title", "Stable promotion intent " + promote,
            "--notes", "Approved Stable promotion. The serialized repository publisher completes deployment and creates the v tag.")
    latest_stable = max(stable, key=version, default=None)
    write_json(Path("promotion.json"), [
        {"version": number, "source": builds[number]["source"], "latest": number == latest_stable}
        for number in sorted(pending_stable, key=version)
    ])
    if windows_request and not any(r["tag_name"] == "windows-intent-" + windows_request for r in records):
        create_promotion_release("windows-intent-" + windows_request, builds[windows_request]["source"],
            "--prerelease", "--latest=false", "--title", "Windows promotion intent " + windows_request,
            "--notes", "Approved promotion of the archived Windows installer to its matching Stable release.")
    # A Linux-only build may be newer than the last Windows Preview.
    # Keep that Windows release downloadable without growing the Linux repositories.
    windows_preview = windows["channels"].get("preview")
    if windows_preview:
        keep.add(windows_preview["version"])
    write_json(Path("cleanup.json"), sorted(set(builds) - keep, key=version))


def stable_asset(tag, file, checksum):
    repo = "repos/" + os.environ["GH_REPO"]
    release = json.loads(run("gh", "api", f"{repo}/releases/tags/{tag}"))
    if release["tag_name"] != tag or release["draft"] or release["prerelease"]:
        raise ValueError("Promotion requires the published Stable release")
    asset = next((asset for asset in release["assets"] if asset["name"] == file.name), None)
    if asset and asset["state"] == "uploaded":
        remote_digest = asset.get("digest")
        if not remote_digest:
            with tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                download(tag, directory, [file.name])
                remote_digest = "sha256:" + digest(directory / file.name)
        if remote_digest != "sha256:" + checksum:
            raise ValueError(f"Conflicting Stable asset: {tag}/{file.name}")
        return True
    if release.get("immutable"):
        raise ValueError(f"{tag} is immutable and cannot receive new assets")
    if asset:
        if asset["state"] != "starter" or asset["size"] != 0:
            raise ValueError(f"Unexpected incomplete asset: {tag}/{file.name}")
        run("gh", "api", "--method", "DELETE", f"{repo}/releases/assets/{int(asset['id'])}")
    return False


def windows_files(tag, number, directory):
    download(tag, directory, ["build.json", "build.json.asc"])
    manifest = read_manifest(directory)
    if manifest["version"] != number or "windows" not in manifest:
        raise ValueError("No matching signed Windows installer")
    payloads = [item["file"] for item in windows_installers(manifest["windows"])]
    download(tag, directory, payloads + [name + ".asc" for name in payloads])
    verify_windows(directory, manifest)
    verify_stable_source(number, manifest)
    return manifest


def tag_source(tag, *, missing_ok=False):
    repo = "repos/" + os.environ["GH_REPO"]
    try:
        ref = json.loads(run("gh", "api", f"{repo}/git/ref/tags/{tag}"))["object"]
    except subprocess.CalledProcessError as error:
        if missing_ok and re.search(r"\bHTTP 404\b", str(error.stderr)):
            return None
        raise
    while ref["type"] == "tag":
        ref = json.loads(run("gh", "api", f"{repo}/git/tags/{ref['sha']}"))["object"]
    if ref["type"] != "commit":
        raise ValueError(f"{tag} does not resolve to a commit")
    return ref["sha"]


def create_promotion_release(tag, source, *options):
    # Avoid the release endpoint's implicit tag creation for historical commits.
    # This also lets an operator supply an exact ref if repo policy blocks CI.
    if not re.fullmatch(r"[0-9a-f]{40}", source):
        raise ValueError("Promotion requires a full source commit SHA")
    actual = tag_source(tag, missing_ok=True)
    if actual is None:
        repo = "repos/" + os.environ["GH_REPO"]
        try:
            run("gh", "api", "--method", "POST", f"{repo}/git/refs",
                "-f", f"ref=refs/tags/{tag}", "-f", f"sha={source}")
        except subprocess.CalledProcessError as error:
            # The ref may have been created before the response was lost.
            actual = tag_source(tag, missing_ok=True)
            if actual is None:
                raise ValueError(f"Cannot create {tag} at {source}. If GitHub blocks the workflow "
                                 "token, create the exact tag with authorized credentials and "
                                 "start a fresh Package repositories run.") from error
        else:
            actual = tag_source(tag)
    if actual != source:
        raise ValueError(f"{tag} points to {actual}, not signed archive source {source}")
    run("gh", "release", "create", tag, "--verify-tag", *options)


def verify_stable_source(number, manifest):
    if manifest["version"] != number or tag_source("v" + number) != manifest["source"]:
        raise ValueError("Stable tag and signed archive source differ")


def promote_windows(number):
    version(number)
    # A fresh directory prevents a partial download from reusing stale local assets.
    with tempfile.TemporaryDirectory() as temporary:
        directory = Path(temporary)
        manifest = windows_files("build-" + number, number, directory)
        installers = [item["file"] for item in windows_installers(manifest["windows"])]
        upload_stable_files("v" + number, directory, [*(name + ".asc" for name in installers), *installers])


def upload_stable_files(stable, directory, names):
    missing = []
    for name in ["build.json", "build.json.asc", *names]:
        file = directory / name
        checksum = digest(file)
        if not stable_asset(stable, file, checksum):
            missing.append((file, checksum))
    for file, checksum in missing:
        try:
            run("gh", "release", "upload", stable, str(file))
        except subprocess.CalledProcessError:
            # An upload can succeed before its HTTP response is lost.
            if not stable_asset(stable, file, checksum):
                raise
        else:
            if not stable_asset(stable, file, checksum):
                raise ValueError(f"Stable upload did not finish: {file.name}")


def upload_linux(number):
    directory = Path("archives") / number
    manifest = verify_archive(directory, packages_only=True)
    verify_stable_source(number, manifest)
    arch = manifest["packages"]["arch-x86_64"]["file"]
    signature = arch + ".sig"
    run("gpg", "--batch", "--verify", str(directory / signature), str(directory / arch))
    files = [signature, *(p["file"] for p in manifest["packages"].values())]
    if "appimage" in manifest:
        verify_attachment(directory, manifest["appimage"])
        name = manifest["appimage"]["file"]
        files.extend((name + ".asc", name))
    upload_stable_files("v" + number, directory, files)


def finalize():
    records = releases()
    published = {r["tag_name"] for r in records if not r["draft"]}
    completed = set()
    # A newer promotion can arrive while an older deployment is recovering.
    # Finish every approved version so each Windows installer has its matching tag.
    for manifest in json.loads(Path("promotion.json").read_text()):
        tag = "v" + manifest["version"]
        if tag not in published:
            create_promotion_release(tag, manifest["source"],
                *([] if manifest["latest"] else ["--latest=false"]),
                "--title", "Barista " + manifest["version"],
                "--notes", "Stable promotion of the exact signed packages archived at build-" + manifest["version"] + ".")
            published.add(tag)
        upload_linux(manifest["version"])
        completed.add(manifest["version"])

    # Keep the intent until every Linux asset is available on the Stable tag.
    for item in records:
        intent = re.fullmatch("stable-intent-(" + PATTERN + ")", item["tag_name"])
        if intent and not item["draft"] and intent.group(1) in completed:
            run("gh", "release", "delete", item["tag_name"], "--yes", "--cleanup-tag")

    # Cleanup happens after deployment so a failed publication does not remove
    # archives that still back the live repositories.
    for number in json.loads(Path("cleanup.json").read_text()):
        version(number)
        tag = "build-" + number
        if tag in published:
            run("gh", "release", "delete", tag, "--yes", "--cleanup-tag")


def finish_windows_promotions():
    for item in releases():
        intent = re.fullmatch("windows-intent-(" + PATTERN + ")", item["tag_name"])
        if intent and not item["draft"]:
            promote_windows(intent.group(1))
            run("gh", "release", "delete", item["tag_name"], "--yes", "--cleanup-tag")


if __name__ == "__main__":
    {"prepare": prepare, "finalize": finalize, "windows-stable": finish_windows_promotions,
     "windows-notice": lambda: write_windows_notice(releases())}[sys.argv[1]]()
