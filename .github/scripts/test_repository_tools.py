"""Opt-in integration test using real signing and repository tools, fake GitHub.

Run only in a disposable container: BARISTA_REPOSITORY_TOOLS_TEST=1 python3
-m unittest discover -s .github/scripts -p test_repository_tools.py
"""
import fnmatch
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import repositories


@unittest.skipUnless(os.environ.get("BARISTA_REPOSITORY_TOOLS_TEST") == "1", "Requires disposable repository-tools container")
class RepositoryToolsTests(unittest.TestCase):
    def test_publish_promote_and_authenticate(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            home = root / "keys"
            home.mkdir(mode=0o700)
            env = dict(os.environ, GNUPGHOME=str(home), GH_REPO="test/Barista",
                       GITHUB_RUN_ID="123", RELEASE_VERSION="0.1.123", RELEASE_SOURCE="a" * 40,
                       PROMOTE_VERSION="", WINDOWS_PROMOTE_VERSION="")
            with patch.dict(os.environ, env):
                subprocess.run(["gpg", "--batch", "--passphrase", "", "--quick-generate-key",
                                "Barista repository test <test@example.invalid>", "rsa2048", "sign", "1d"], check=True)
                listing = repositories.run("gpg", "--with-colons", "--list-secret-keys")
                os.environ["SIGNING_FINGERPRINT"] = next(line.split(":")[9] for line in listing.splitlines() if line.startswith("fpr:"))
                original = Path.cwd()
                workspace = root / "work"
                workspace.mkdir()
                os.chdir(workspace)
                try:
                    self.exercise(root)
                finally:
                    os.chdir(original)
                    subprocess.run(["gpgconf", "--kill", "gpg-agent"], check=False)

    def check_mirror(self):
        site = Path("site")
        index = site / "mirror-index.json"
        signature = site / "mirror-index.json.asc"
        repositories.run("gpg", "--verify", str(signature), str(index))
        contents = json.loads(index.read_text())
        self.assertEqual(contents["schema"], 1)
        files = {path.relative_to(site).as_posix(): {"sha256": repositories.digest(path), "size": path.stat().st_size}
                 for path in site.rglob("*") if path.is_file() and path not in (index, signature)}
        self.assertEqual(contents["files"], files)
        self.assertIn("https://github.com/test/Barista/blob/main/docs/updates.md", (site / "index.html").read_text())

    def exercise(self, root):
        dist = Path("dist")
        dist.mkdir()
        deb = Path("deb/DEBIAN")
        deb.mkdir(parents=True)
        (deb / "control").write_text("Package: barista\nVersion: 0.1.123-1\nArchitecture: amd64\nMaintainer: Test <test@example.invalid>\nDescription: Repository format test\n")
        repositories.run("dpkg-deb", "--root-owner-group", "--build", "deb", "dist/barista.deb")
        rpmroot = root / "rpmbuild"
        for name in ("BUILD", "BUILDROOT", "RPMS", "SOURCES", "SPECS", "SRPMS"):
            (rpmroot / name).mkdir(parents=True)
        spec = rpmroot / "SPECS/test.spec"
        spec.write_text("""Name: barista
Version: 0.1.123
Release: 1
Summary: Repository format test
License: MIT
%description
Repository format test.
%install
mkdir -p %{buildroot}/usr/share/barista
echo test > %{buildroot}/usr/share/barista/test
%files
/usr/share/barista/test
""")
        repositories.run("rpmbuild", "--define", "_topdir " + str(rpmroot), "-bb", str(spec))
        shutil.copy2(next((rpmroot / "RPMS").rglob("*.rpm")), dist / "barista.rpm")
        arch = Path("arch")
        arch.mkdir()
        (arch / ".PKGINFO").write_text("pkgname = barista\npkgbase = barista\npkgver = 0.1.123-1\npkgdesc = Repository format test\nurl = https://example.invalid\nbuilddate = 1700000000\npackager = Test\nsize = 0\narch = x86_64\nlicense = MIT\n")
        repositories.run("tar", "--zstd", "-cf", "dist/barista.pkg.tar.zst", "-C", "arch", ".PKGINFO")
        # Link a genuine, minimal AMD64 PE with the binutils already used here.
        assembly = root / "setup.s"
        assembly.write_text(".text\n.globl entry\nentry: xor %eax,%eax\n ret\n")
        repositories.run("as", "--64", "-o", str(root / "setup.o"), str(assembly))
        repositories.run("ld", "-mi386pep", "--subsystem", "windows", "--entry", "entry",
                         "-o", "dist/BaristaSetup.exe", str(root / "setup.o"))
        repositories.write_json(dist / "windows-build.json", {
            "version": "0.1.123", "source": "a" * 40, "seed_sha256": "b" * 64,
            "setup_sha256": repositories.digest(dist / "BaristaSetup.exe")})
        # The packaging job tests the runnable image. Here exercise signing with a type 2 header.
        image_name = "Barista-0.1.123-x86_64.AppImage"
        image = dist / image_name
        image.write_bytes(b"\x7fELF\x02\x01\x01\0AI\x02" + bytes(7) + b"\x3e\0" + bytes(44) + b"payload")
        original_dist = root / "original-dist"
        shutil.copytree(dist, original_dist)
        real_run = repositories.run
        records = {}
        store = root / "remote"
        store.mkdir()
        lost_upload_responses = {("v0.1.123", "BaristaSetup.exe")}
        interrupt_upload = {("v0.1.123", "BaristaSetup.exe")}

        def fake_run(*args, cwd=None):
            if args[0] == "docker":
                directory = Path(args[4].split(":")[0])
                return real_run(*args[args.index("repo-add"):], cwd=directory)
            if args[0] != "gh":
                return real_run(*args, cwd=cwd)
            if args[1] == "api":
                if "/releases/tags/" in args[-1]:
                    return json.dumps(records[args[-1].rsplit("/", 1)[1]])
                if "/git/ref/tags/" in args[-1]:
                    return json.dumps({"object": {"type": "commit", "sha": "a" * 40}})
                return json.dumps([list(records.values())])
            command, tag = args[2:4]
            remote = store / tag
            if command == "create":
                records[tag] = {"tag_name": tag, "draft": "--draft" in args,
                                "prerelease": "--prerelease" in args, "assets": []}
                remote.mkdir()
            elif command == "upload":
                for file in args[4:]:
                    name = Path(file).name
                    if (tag, name) in interrupt_upload:
                        interrupt_upload.remove((tag, name))
                        raise subprocess.CalledProcessError(1, args, stderr="interrupted before upload")
                    self.assertFalse((remote / name).exists(), f"attempted to replace {tag}/{name}")
                    shutil.copy2(file, remote / name)
                    records[tag]["assets"].append({"name": name, "state": "uploaded",
                                                   "digest": "sha256:" + repositories.digest(remote / name)})
                    if (tag, name) in lost_upload_responses:
                        lost_upload_responses.remove((tag, name))
                        raise subprocess.CalledProcessError(1, args, stderr="HTTP 502 after upload")
            elif command == "edit":
                records[tag]["draft"] = False
            elif command == "delete":
                records.pop(tag)
                shutil.rmtree(remote)
            elif command == "download":
                directory = Path(args[args.index("--dir") + 1])
                patterns = [args[i + 1] for i, arg in enumerate(args) if arg == "--pattern"] or ["*"]
                for file in remote.iterdir():
                    if any(fnmatch.fnmatch(file.name, p) for p in patterns):
                        shutil.copy2(file, directory / file.name)
            else:
                self.fail(f"Unexpected fake GitHub command: {args}")
            return ""

        with patch.object(repositories, "run", side_effect=fake_run):
            staging = Path("archives/0.1.123")
            staging.mkdir(parents=True)
            (staging / "old-attachment.exe").write_bytes(b"from an interrupted draft")
            (staging / "Barista.msi").write_bytes(b"from an offline build")
            repositories.prepare()
            self.assertFalse((store / "build-0.1.123/old-attachment.exe").exists())
            self.check_mirror()
            preview = json.loads(Path("site/updates/v1.json").read_text())
            self.assertNotIn("stable", preview["channels"])
            self.assertEqual(Path("site/install.sh").read_bytes(),
                             (repositories.REPOSITORY_ROOT / "install.sh").read_bytes())
            self.assertTrue(Path("site/install.sh").stat().st_mode & 0o111)
            archive = repositories.verify_archive(Path("archives/0.1.123"))
            self.assertEqual(archive["version"], "0.1.123")
            image_hash = repositories.digest(image)
            self.assertEqual(archive["appimage"], {"file": image_name, "sha256": image_hash})
            self.assertEqual(archive["unsigned"][image_name], image_hash)
            self.assertFalse(list(Path("site").rglob("*.AppImage*")))
            self.assertEqual(preview["channels"]["preview"]["targets"], list(repositories.TARGETS))
            real_run("gpg", "--verify", str(staging / (image_name + ".asc")), str(staging / image_name))
            setup = {"file": "BaristaSetup.exe", "sha256": repositories.digest(dist / "BaristaSetup.exe")}
            self.assertEqual(archive["windows"], {"setup": setup, "seed_sha256": "b" * 64})
            self.assertEqual(archive["unsigned"]["BaristaSetup.exe"], setup["sha256"])
            self.assertNotIn("Barista.msi", archive["unsigned"])
            self.assertFalse(list((store / "build-0.1.123").glob("*.msi*")))
            self.assertFalse(list(Path("site").rglob("*.msi")))
            self.assertFalse(list(Path("site").rglob("*.exe")))
            windows_feed = Path("site/updates/windows-v1.json")
            real_run("gpg", "--verify", str(windows_feed) + ".asc", str(windows_feed))
            self.assertEqual(json.loads(windows_feed.read_text())["channels"], {"preview": {"version": "0.1.123"}})
            bad_dir = root / "bad-setup"
            shutil.copytree(store / "build-0.1.123", bad_dir)
            (bad_dir / image_name).write_bytes(b"damaged")
            with self.assertRaisesRegex(ValueError, "checksum mismatch: Barista-.*AppImage"):
                repositories.verify_archive(bad_dir)
            shutil.copy2(image, bad_dir / image_name)
            shutil.copy2(bad_dir / "build.json.asc", bad_dir / (image_name + ".asc"))
            with self.assertRaises(subprocess.CalledProcessError):
                repositories.verify_archive(bad_dir)
            shutil.copy2(staging / (image_name + ".asc"), bad_dir)
            (bad_dir / "BaristaSetup.exe").write_bytes(b"damaged")
            with self.assertRaisesRegex(ValueError, "checksum mismatch: BaristaSetup.exe"):
                repositories.verify_archive(bad_dir)
            shutil.copy2(dist / "BaristaSetup.exe", bad_dir / "BaristaSetup.exe")
            shutil.copy2(bad_dir / "build.json.asc", bad_dir / "BaristaSetup.exe.asc")
            with self.assertRaises(subprocess.CalledProcessError):
                repositories.verify_archive(bad_dir)
            # Validate actual signed APT, RPM metadata, and pacman databases.
            real_run("gpg", "--verify", "site/apt/ubuntu/noble/dists/preview/InRelease")
            real_run("gpg", "--verify", "site/rpm/fedora/44/preview/x86_64/repodata/repomd.xml.asc",
                     "site/rpm/fedora/44/preview/x86_64/repodata/repomd.xml")
            real_run("gpg", "--verify", "site/arch/preview/x86_64/barista.db.sig", "site/arch/preview/x86_64/barista.db")
            real_run("rpm", "--import", str(Path("site/barista.asc").resolve()))
            signed_rpm = next(Path("site/rpm").rglob("*.rpm"))
            real_run("rpmkeys", "--checksig", str(signed_rpm))
            aptlist = root / "barista.list"
            aptlist.write_text(f"deb [signed-by={Path('site/barista.asc').resolve()}] file://{Path('site/apt/ubuntu/noble').resolve()} preview main\n")
            lists = root / "lists"
            lists.mkdir()
            apt_args = ("apt-get", "-o", "APT::Sandbox::User=root", "-o", "Dir::Etc::sourceparts=-",
                        "-o", "Dir::Etc::sourcelist=" + str(aptlist), "-o", "Dir::State::lists=" + str(lists))
            real_run(*apt_args, "update")
            installed = root / "installed"
            (installed / "var/lib/dpkg").mkdir(parents=True)
            for candidate in ("0.1.0", "0.1.0.r42.gabcdef"):
                real_run("dpkg", "--compare-versions", candidate, "lt", "0.1.123-1")

            def install_deb(number):
                download = root / ("download-" + number)
                download.mkdir()
                real_run(*apt_args, "-o", "APT::Update::Error-Mode=any", "update")
                real_run(*apt_args, "download", "barista=" + number + "-1", cwd=download)
                real_run("dpkg", "--root=" + str(installed), "--install", str(next(download.glob("*.deb"))))
                actual = real_run("dpkg-query", "--admindir=" + str(installed / "var/lib/dpkg"), "-W", "-f=${Version}", "barista")
                self.assertEqual(actual, number + "-1")

            install_deb("0.1.123")
            shutil.rmtree("site")
            # Same run, same version, same unsigned inputs: archive is reused.
            repositories.prepare()
            shutil.rmtree("site")
            image.write_bytes(image.read_bytes() + b"different")
            with self.assertRaisesRegex(ValueError, "immutable"):
                repositories.archive(list(records.values()))
            shutil.copy2(original_dist / image_name, image)
            os.environ["RELEASE_VERSION"] = ""
            (staging / image_name).unlink()
            (staging / (image_name + ".asc")).unlink()
            assets = records["build-0.1.123"]["assets"]
            image_sig = next(item for item in assets if item["name"] == image_name + ".asc")
            assets.remove(image_sig)
            with self.assertRaisesRegex(ValueError, "Missing AppImage assets"):
                repositories.prepare()
            assets.append(image_sig)
            image_asset = next(item for item in assets if item["name"] == image_name)
            with patch.dict(image_asset, digest="sha256:" + "0" * 64):
                with self.assertRaisesRegex(ValueError, "digest does not match"):
                    repositories.prepare()
            repositories.prepare()
            self.assertFalse((staging / image_name).exists())  # Feed-only refresh.
            shutil.rmtree("site")
            os.environ["PROMOTE_VERSION"] = "0.1.123"
            repositories.prepare()
            self.assertEqual(repositories.digest(staging / image_name), image_hash)
            promoted = json.loads(Path("site/updates/v1.json").read_text())
            self.assertEqual(promoted["channels"]["stable"], promoted["channels"]["preview"])
            for item in archive["packages"].values():
                matches = list(Path("site").rglob(item["file"]))
                self.assertEqual(len(matches), 2)
                self.assertTrue(all(repositories.digest(p) == item["sha256"] for p in matches))
            self.assertIn("stable-intent-0.1.123", records)
            # Simulate failure after deployment but before finalize; refresh
            # completes intent rather than reverting the Stable channel.
            shutil.rmtree("site")
            os.environ["PROMOTE_VERSION"] = ""
            repositories.prepare()
            arch_name = archive["packages"]["arch-x86_64"]["file"]
            interrupt_upload.add(("v0.1.123", arch_name))
            with self.assertRaises(subprocess.CalledProcessError):
                repositories.finalize()
            self.assertIn("stable-intent-0.1.123", records)
            self.assertIn("v0.1.123", records)
            shutil.rmtree("site")
            repositories.prepare()
            repositories.finalize()
            self.assertIn("v0.1.123", records)
            self.assertNotIn("stable-intent-0.1.123", records)
            self.assertFalse((store / "v0.1.123/Barista.msi").exists())
            self.assertFalse((store / "v0.1.123/BaristaSetup.exe").exists())
            # Refreshing Linux metadata downloads only the Linux packages. The
            # independent Windows approval survives loss of the original run.
            (Path("archives/0.1.123") / "BaristaSetup.exe").unlink()
            shutil.rmtree("site")
            os.environ["WINDOWS_PROMOTE_VERSION"] = "0.1.123"
            assets = records["build-0.1.123"]["assets"]
            setup_sig = next(item for item in assets if item["name"] == "BaristaSetup.exe.asc")
            assets.remove(setup_sig)
            with self.assertRaisesRegex(ValueError, "Missing Windows assets for BaristaSetup.exe"):
                repositories.prepare()
            assets.append(setup_sig)
            repositories.prepare()
            self.assertFalse(Path("archives/0.1.123/BaristaSetup.exe").exists())
            os.environ["WINDOWS_PROMOTE_VERSION"] = ""
            with self.assertRaises(subprocess.CalledProcessError):
                repositories.finish_windows_promotions()
            self.assertIn("windows-intent-0.1.123", records)
            self.assertTrue((store / "v0.1.123/BaristaSetup.exe.asc").is_file())
            self.assertFalse((store / "v0.1.123/BaristaSetup.exe").exists())
            self.assertNotIn("stable", repositories.windows_notice(repositories.releases())["channels"])
            repositories.finish_windows_promotions()
            refreshed = repositories.write_windows_notice(repositories.releases())
            self.check_mirror()
            self.assertEqual(refreshed["channels"]["stable"], {"version": "0.1.123"})
            real_run("gpg", "--verify", str(windows_feed) + ".asc", str(windows_feed))
            self.assertFalse(lost_upload_responses)
            repositories.promote_windows("0.1.123")  # All uploaded assets are reused.
            self.assertNotIn("windows-intent-0.1.123", records)
            stable_files = {"BaristaSetup.exe", "BaristaSetup.exe.asc", "build.json", "build.json.asc"}
            stable_files.update(p["file"] for p in archive["packages"].values())
            stable_files.update((arch_name + ".sig", image_name, image_name + ".asc"))
            self.assertEqual({p.name for p in (store / "v0.1.123").iterdir()}, stable_files)
            for name in stable_files:
                self.assertEqual((store / "v0.1.123" / name).read_bytes(),
                                 (store / "build-0.1.123" / name).read_bytes())
            # Native signature verification must reject damaged RPM bytes.
            damaged = Path("damaged.rpm")
            damaged.write_bytes(signed_rpm.read_bytes()[:-32] + b"x" * 32)
            with self.assertRaises(subprocess.CalledProcessError):
                real_run("rpmkeys", "--checksig", str(damaged))
            Path("dist/barista.deb").write_bytes(b"different rerun bytes")
            os.environ["RELEASE_VERSION"] = "0.1.123"
            with self.assertRaisesRegex(ValueError, "immutable"):
                repositories.archive(list(records.values()))
            # Publish a second build and upgrade through authenticated APT
            # metadata into an isolated dpkg root. Stable stays on the promoted
            # build while Preview advances.
            (deb / "control").write_text((deb / "control").read_text().replace("0.1.123", "0.1.124"))
            real_run("dpkg-deb", "--root-owner-group", "--build", "deb", "dist/barista.deb")
            spec.write_text(spec.read_text().replace("0.1.123", "0.1.124"))
            real_run("rpmbuild", "--define", "_topdir " + str(rpmroot), "-bb", str(spec))
            shutil.copy2(next((rpmroot / "RPMS").rglob("barista-0.1.124-*.rpm")), dist / "barista.rpm")
            (arch / ".PKGINFO").write_text((arch / ".PKGINFO").read_text().replace("0.1.123", "0.1.124"))
            real_run("tar", "--zstd", "-cf", "dist/barista.pkg.tar.zst", "-C", "arch", ".PKGINFO")
            os.environ["RELEASE_VERSION"] = "0.1.124"
            image.rename(dist / "Barista-0.1.124-x86_64.AppImage")
            meta = json.loads((dist / "windows-build.json").read_text())
            meta["version"] = "0.1.124"
            repositories.write_json(dist / "windows-build.json", meta)
            shutil.rmtree("site")
            repositories.prepare()
            notices = json.loads(Path("site/updates/v1.json").read_text())
            self.assertEqual(notices["channels"]["preview"]["version"], "0.1.124")
            self.assertEqual(json.loads(windows_feed.read_text())["channels"]["preview"]["version"], "0.1.124")
            self.assertEqual(notices["channels"]["stable"]["version"], "0.1.123")
            install_deb("0.1.124")
            # APT refuses altered signed metadata (rather than accepting an
            # unsigned fallback); native RPM verification rejected damage above.
            inrelease = Path("site/apt/ubuntu/noble/dists/preview/InRelease")
            inrelease.write_text(inrelease.read_text().replace("Codename: preview", "Codename: altered"))
            with self.assertRaises(subprocess.CalledProcessError):
                real_run(*apt_args, "-o", "APT::Update::Error-Mode=any", "update")

            # Published Windows assets can still be verified after their Preview expires.
            shutil.rmtree("site")
            os.environ.update(RELEASE_VERSION="", PROMOTE_VERSION="0.1.124")
            repositories.prepare()
            repositories.finalize()
            fake_run("gh", "release", "delete", "build-0.1.123", "--yes", "--cleanup-tag")
            shutil.rmtree("site")
            os.environ.update(PROMOTE_VERSION="", WINDOWS_PROMOTE_VERSION="0.1.123")
            repositories.prepare()
            self.assertNotIn("windows-intent-0.1.123", records)
            self.assertEqual(repositories.digest(store / "v0.1.123/BaristaSetup.exe"), archive["windows"]["setup"]["sha256"])

            # Reconstruct both historical signed archive formats. The original
            # CI inputs must still be retryable and promote byte-for-byte.
            properties = root / "Property.idt"
            properties.write_bytes(("\r\n".join((
                "Property\tValue", "s72\tl0", "Property\tProperty", "ProductName\tBarista",
                "ProductVersion\t0.1.123", "UpgradeCode\t{B5D551E3-4526-44E6-893E-A71355CB6A7F}", ""
            ))).encode())
            old_msi = root / "Barista.msi"
            real_run("msibuild", str(old_msi), "-i", str(properties))
            msi_hash = repositories.digest(old_msi)
            os.environ["RELEASE_VERSION"] = "0.1.123"
            for format_name in ("msi-only", "dual"):
                with self.subTest(format_name=format_name):
                    store = root / (format_name + "-remote")
                    store.mkdir()
                    records.clear()
                    fake_run("gh", "release", "create", "build-0.1.123", "--prerelease")
                    fake_run("gh", "release", "create", "v0.1.123")
                    legacy = root / (format_name + "-archive")
                    legacy.mkdir()
                    for pattern in ("*.deb", "*.rpm", "*.pkg.tar.zst*"):
                        for package in bad_dir.glob(pattern):
                            shutil.copy2(package, legacy)
                    shutil.rmtree(dist)
                    shutil.copytree(original_dist, dist)
                    shutil.copy2(old_msi, dist)
                    shutil.copy2(old_msi, legacy)
                    repositories.sign(legacy / "Barista.msi")
                    old_meta = {"version": "0.1.123", "source": "a" * 40, "guest_sha256": "b" * 64,
                                "msi_sha256": msi_hash}
                    manifest = json.loads((bad_dir / "build.json").read_text())
                    # These older Preview builds had no AppImage and remain retryable.
                    del manifest["appimage"], manifest["unsigned"][image_name]
                    image.unlink()
                    manifest["windows"] = {"file": "Barista.msi", "sha256": msi_hash, "guest_sha256": "b" * 64}
                    manifest["unsigned"]["Barista.msi"] = msi_hash
                    expected = {"Barista.msi", "Barista.msi.asc", "build.json", "build.json.asc"}
                    if format_name == "dual":
                        old_meta["setup_sha256"] = setup["sha256"]
                        manifest["windows"]["setup"] = setup
                        shutil.copy2(dist / "BaristaSetup.exe", legacy)
                        repositories.sign(legacy / "BaristaSetup.exe")
                        expected.update(("BaristaSetup.exe", "BaristaSetup.exe.asc"))
                    else:
                        (dist / "BaristaSetup.exe").unlink()
                        del manifest["unsigned"]["BaristaSetup.exe"]
                    repositories.write_json(legacy / "build.json", manifest)
                    repositories.sign(legacy / "build.json")
                    repositories.write_json(dist / "windows-build.json", old_meta)
                    fake_run("gh", "release", "upload", "build-0.1.123", *map(str, legacy.iterdir()))
                    repositories.archive(list(records.values()))
                    if format_name == "msi-only":
                        shutil.copy2(original_dist / "BaristaSetup.exe", dist)
                        old_meta["setup_sha256"] = setup["sha256"]
                        repositories.write_json(dist / "windows-build.json", old_meta)
                        with self.assertRaisesRegex(ValueError, "immutable"):
                            repositories.archive(list(records.values()))
                    repositories.promote_windows("0.1.123")
                    stable = store / "v0.1.123"
                    self.assertEqual({p.name for p in stable.iterdir()}, expected)
                    for name in expected:
                        self.assertEqual((stable / name).read_bytes(), (legacy / name).read_bytes())


if __name__ == "__main__":
    unittest.main()
