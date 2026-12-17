import datetime as dt
import json
import os
from pathlib import Path
import tempfile
import subprocess
import unittest
from unittest.mock import call, patch

import repositories
from version import assign


class RepositoryTests(unittest.TestCase):
    @patch("repositories.time.sleep")
    @patch("repositories.subprocess.run")
    def test_transient_github_errors_are_retried(self, process, sleep):
        process.side_effect = [
            subprocess.CompletedProcess(("gh", "api"), 1, "", "HTTP 500 (example)\n"),
            subprocess.CompletedProcess(("gh", "api"), 0, "result\n", ""),
        ]
        self.assertEqual(repositories.run("gh", "api"), "result")
        self.assertEqual(process.call_count, 2)
        sleep.assert_called_once_with(2)

    @patch("repositories.time.sleep")
    @patch("repositories.subprocess.run")
    def test_non_transient_github_errors_are_not_retried(self, process, sleep):
        process.return_value = subprocess.CompletedProcess(("gh", "api"), 1, "", "HTTP 422 (example)\n")
        with self.assertRaises(subprocess.CalledProcessError):
            repositories.run("gh", "api")
        self.assertEqual(process.call_count, 1)
        sleep.assert_not_called()

    @patch("repositories.sign")
    def test_mirror_index_covers_nested_files_and_excludes_itself_on_refresh(self, sign):
        with tempfile.TemporaryDirectory() as root:
            site = Path(root)
            index = site / "mirror-index.json"
            sign.side_effect = lambda path: Path(str(path) + ".asc").write_bytes(b"signature")
            payload = site / "updates" / "windows-v1.json"
            payload.parent.mkdir()
            for data in (b"preview", b"stable"):
                payload.write_bytes(data)
                repositories.write_mirror_index(site)
                sign.assert_called_with(index)
                self.assertEqual(json.loads(index.read_text()), {
                    "schema": 1, "files": {
                        "updates/windows-v1.json": {"sha256": repositories.digest(payload), "size": len(data)}
                    }
                })

    @unittest.skipUnless(os.name == "posix", "Requires symlink support")
    def test_mirror_rejects_symlinks_before_signing(self):
        with tempfile.TemporaryDirectory() as root, patch("repositories.sign") as sign:
            site = Path(root)
            (site / "mirror-index.json").symlink_to("../outside")
            with self.assertRaisesRegex(ValueError, "symlink"):
                repositories.write_mirror_index(site)
            sign.assert_not_called()

    def test_assignment(self):
        self.assertEqual(assign("0.1", "147"), "0.1.147")
        self.assertEqual(assign("0.2", "148"), "0.2.148")
        for series, counter in [("0.1.0", "1"), ("01.1", "1"), ("0.1", "0"), ("0.1", "1;exit")]:
            with self.assertRaises(ValueError):
                assign(series, counter)

    def test_ordering(self):
        self.assertLess(repositories.version("0.1.99"), repositories.version("0.1.100"))
        for value in ("0.1.0", "v0.1.123", "0.1.1-beta", "0.1.01", "../evil"):
            with self.assertRaises(ValueError):
                repositories.version(value)

    @patch("repositories.run")
    def test_arch_database_uses_channel_version_across_digit_boundary(self, run):
        latest = "0.1.100"
        package = {"file": f"barista-{latest}-arch-x86_64.pkg.tar.zst", "sha256": "d" * 64}
        desc = f"%FILENAME%\n{package['file']}\n\n%VERSION%\n{latest}-1\n\n%SHA256SUM%\n{package['sha256']}"
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "barista-0.1.99-arch-x86_64.pkg.tar.zst").touch()
            (directory / package["file"]).touch()
            run.side_effect = ["", desc]
            repositories.build_arch_database(directory, latest, package)
            self.assertEqual(run.call_args_list[0].args[-3:],
                             ("repo-add", "barista.db.tar.gz", "./" + package["file"]))
            for invalid in (desc.replace(latest, "0.1.99"), desc.replace("d" * 64, "c" * 64)):
                run.side_effect = ["", invalid]
                with self.assertRaisesRegex(ValueError, "Arch database"):
                    repositories.build_arch_database(directory, latest, package)

    def test_retention(self):
        now = dt.datetime.now(dt.timezone.utc)
        old = (now - dt.timedelta(days=30)).isoformat()
        builds = {f"0.1.{i}": {"published": old} for i in range(1, 31)}
        builds["0.1.7"]["published"] = now.isoformat()
        keep = repositories.retained(builds, ["0.1.1", "0.1.2", "0.1.3", "0.1.4"], now)
        self.assertEqual(keep, {f"0.1.{i}" for i in range(21, 31)} | {"0.1.2", "0.1.3", "0.1.4", "0.1.7"})

    @patch.dict(os.environ, {"GH_REPO": "owner/repo"})
    @patch("repositories.run")
    def test_promotion_creates_explicit_ref_for_historical_source(self, run):
        tag = "stable-intent-0.2.105"
        source = "a" * 40
        get = call("gh", "api", f"repos/owner/repo/git/ref/tags/{tag}")
        post = call("gh", "api", "--method", "POST", "repos/owner/repo/git/refs",
                    "-f", f"ref=refs/tags/{tag}", "-f", f"sha={source}")
        missing = subprocess.CalledProcessError(1, "gh", stderr="HTTP 404")
        ref = json.dumps({"object": {"type": "commit", "sha": source}})
        for post_result in ["", subprocess.CalledProcessError(1, "gh", stderr="HTTP 502")]:
            with self.subTest(post_result=post_result):
                run.reset_mock()
                run.side_effect = [missing, post_result, ref, ""]
                repositories.create_promotion_release(tag, source, "--prerelease")
                self.assertEqual(run.call_args_list, [
                    get, post, get, call("gh", "release", "create", tag, "--verify-tag", "--prerelease")
                ])

    @patch.dict(os.environ, {"GH_REPO": "owner/repo"})
    @patch("repositories.run")
    def test_promotion_never_moves_a_mismatched_tag(self, run):
        run.side_effect = [
            json.dumps({"object": {"type": "tag", "sha": "b" * 40}}),
            json.dumps({"object": {"type": "commit", "sha": "c" * 40}}),
        ]
        with self.assertRaisesRegex(ValueError, "not signed archive source"):
            repositories.create_promotion_release("v0.2.105", "a" * 40)
        self.assertEqual(run.call_args_list, [
            call("gh", "api", "repos/owner/repo/git/ref/tags/v0.2.105"),
            call("gh", "api", f"repos/owner/repo/git/tags/{'b' * 40}")
        ])

    @patch.dict(os.environ, {"GH_REPO": "owner/repo"})
    @patch("repositories.run")
    def test_promotion_cannot_publish_when_ref_creation_is_denied(self, run):
        missing = subprocess.CalledProcessError(1, "gh", stderr="HTTP 404")
        run.side_effect = [missing, subprocess.CalledProcessError(1, "gh", stderr="HTTP 403"), missing]
        with self.assertRaisesRegex(ValueError, "create the exact tag"):
            repositories.create_promotion_release("windows-intent-0.2.105", "a" * 40)
        self.assertEqual(run.call_count, 3)

    @patch("repositories.run")
    @patch("repositories.releases")
    @patch("repositories.upload_linux")
    @patch("repositories.create_promotion_release")
    def test_finalize_releases_and_cleans_up(self, create_release, upload_linux, releases, run):
        releases.return_value = [
            {"tag_name": "stable-intent-0.1.9", "draft": False},
            {"tag_name": "stable-intent-0.1.8", "draft": False},
            {"tag_name": "stable-intent-0.1.7", "draft": False},
            {"tag_name": "windows-intent-0.1.7", "draft": False},
            {"tag_name": "v0.1.8", "draft": False},
            {"tag_name": "build-0.1.1", "draft": False},
            {"tag_name": "build-0.1.9", "draft": False},
        ]
        with tempfile.TemporaryDirectory() as root:
            promotion = Path(root) / "promotion.json"
            cleanup = Path(root) / "cleanup.json"
            promotion.write_text(json.dumps([{"version": "0.1.7", "source": "b" * 40, "latest": False},
                                             {"version": "0.1.8", "source": "c" * 40, "latest": False},
                                             {"version": "0.1.9", "source": "a" * 40, "latest": True}]))
            cleanup.write_text(json.dumps(["0.1.1"]))
            original = Path.cwd()
            try:
                os.chdir(root)
                repositories.finalize()
            finally:
                os.chdir(original)

        create_release.assert_any_call("v0.1.9", "a" * 40,
                            "--title", "Barista 0.1.9",
                            "--notes", "Stable promotion of the exact signed packages archived at build-0.1.9.")
        create_release.assert_any_call("v0.1.7", "b" * 40, "--latest=false",
                            "--title", "Barista 0.1.7",
                            "--notes", "Stable promotion of the exact signed packages archived at build-0.1.7.")
        run.assert_any_call("gh", "release", "delete", "stable-intent-0.1.7", "--yes", "--cleanup-tag")
        run.assert_any_call("gh", "release", "delete", "stable-intent-0.1.9", "--yes", "--cleanup-tag")
        self.assertEqual(upload_linux.call_args_list, [call("0.1.7"), call("0.1.8"), call("0.1.9")])
        run.assert_any_call("gh", "release", "delete", "stable-intent-0.1.8", "--yes", "--cleanup-tag")
        run.assert_any_call("gh", "release", "delete", "build-0.1.1", "--yes", "--cleanup-tag")
        self.assertNotIn(call("gh", "release", "delete", "build-0.1.9", "--yes", "--cleanup-tag"),
                         run.call_args_list)

    @patch("repositories.run")
    def test_archive_checksums(self, run):
        with tempfile.TemporaryDirectory() as root:
            directory = Path(root)
            package = directory / "package.deb"
            package.write_bytes(b"tested bytes")
            record = {"file": package.name, "sha256": repositories.digest(package)}
            manifest = {"version": "0.1.1", "packages": {t: record for t in repositories.TARGETS}}
            (directory / "build.json").write_text(json.dumps(manifest))
            self.assertEqual(repositories.verify_archive(directory), manifest)
            package.write_bytes(b"tampered")
            with self.assertRaises(ValueError):
                repositories.verify_archive(directory)

    @patch("repositories.run", side_effect=RuntimeError("bad signature"))
    def test_invalid_signature_rejected(self, run):
        with self.assertRaises(RuntimeError):
            repositories.verify_archive(Path("unused"))


class AppImageReleaseTests(unittest.TestCase):
    def test_exactly_one_versioned_x86_64_type_2_image_is_required(self):
        with tempfile.TemporaryDirectory() as root:
            directory = Path(root)
            image = directory / "Barista-0.2.111-x86_64.AppImage"

            def check():
                return repositories.appimage_input(directory, "0.2.111")

            self.assertIsNone(repositories.appimage_input(directory, "0.2.111", legacy=True))
            with self.assertRaisesRegex(ValueError, "Expected exactly one"):
                check()
            elf = b"\x7fELF\x02\x01\x01\0AI\x02" + bytes(7) + b"\x3e\0" + bytes(44)
            for damaged in [b"wrong format", elf[:-1], elf.replace(b"AI\x02", b"AI\x01"),
                            elf.replace(b"\x3e\0", b"\xb7\0"), elf.replace(b"ELF\x02", b"ELF\x01")]:
                image.write_bytes(damaged)
                with self.subTest(header=damaged[:20]), self.assertRaisesRegex(ValueError, "type 2"):
                    check()
            image.write_bytes(elf)
            self.assertEqual(check(), {"file": image.name, "sha256": repositories.digest(image)})
            with self.assertRaisesRegex(ValueError, "Expected exactly one"):
                repositories.appimage_input(directory, "0.2.112")
            (directory / "extra.AppImage").write_bytes(elf)
            with self.assertRaisesRegex(ValueError, "Expected exactly one"):
                check()

    @patch("repositories.run")
    def test_signed_image_record_matches_the_release(self, run):
        with tempfile.TemporaryDirectory() as root:
            directory = Path(root)
            image = directory / "Barista-0.2.111-x86_64.AppImage"
            image.write_bytes(b"tested image")
            record = {"file": image.name, "sha256": repositories.digest(image)}
            manifest = {"version": "0.2.111", "packages": dict.fromkeys(repositories.TARGETS, record),
                        "appimage": record}
            repositories.write_json(directory / "build.json", manifest)
            self.assertEqual(repositories.verify_archive(directory), manifest)
            run.assert_called_with("gpg", "--batch", "--verify", str(image) + ".asc", str(image))
            for bad in [None, {}, {**record, "file": "../" + image.name}, {**record, "sha256": "bad"},
                        {**record, "file": image.name.replace("111", "110")}]:
                repositories.write_json(directory / "build.json", {**manifest, "appimage": bad})
                with self.subTest(record=bad), self.assertRaisesRegex(ValueError, "Invalid AppImage"):
                    repositories.read_manifest(directory)


class WindowsReleaseTests(unittest.TestCase):
    def test_update_notice_requires_a_complete_published_release_per_channel(self):
        files = ["BaristaSetup.exe", "BaristaSetup.exe.asc", "build.json", "build.json.asc"]
        def release(tag, files=files, draft=False):
            return {"tag_name": tag, "draft": draft, "prerelease": tag.startswith("build-"),
                    "assets": [{"name": name, "state": "uploaded"} for name in files]}

        self.assertEqual(repositories.windows_notice([release("v0.1.9", [])])["channels"], {})
        for missing in files:
            with self.subTest(missing=missing):
                incomplete = release("v0.1.10", [f for f in files if f != missing])
                self.assertEqual(repositories.windows_notice([incomplete])["channels"], {})
        records = [release("v0.1.9", files + ["Barista.msi", "Barista.msi.asc"]),
                   release("v0.1.10", ["Barista.msi", "Barista.msi.asc", "build.json", "build.json.asc"]),
                   release("build-0.1.11"),
                   release("build-0.1.12", draft=True), release("build-0.1.13", files[:2]),
                   release("build-0.1.2"), release("windows-intent-0.1.99")]
        self.assertEqual(repositories.windows_notice(records)["channels"],
                         {"stable": {"version": "0.1.9"}, "preview": {"version": "0.1.11"}})

    @patch.dict(os.environ, {"GH_REPO": "test/Barista"})
    @patch("repositories.run")
    def test_partial_stable_upload(self, run):
        checksum = "a" * 64
        release = {"tag_name": "v0.1.5", "draft": False, "prerelease": False, "assets": []}

        def response(*args):
            return "" if "DELETE" in args else json.dumps(release)

        run.side_effect = response

        def check():
            return repositories.stable_asset("v0.1.5", Path("BaristaSetup.exe"), checksum)

        self.assertFalse(check())
        asset = {"id": 42, "name": "BaristaSetup.exe", "state": "starter", "size": 0}
        release["assets"].append(asset)
        self.assertFalse(check())
        run.assert_any_call("gh", "api", "--method", "DELETE", "repos/test/Barista/releases/assets/42")
        asset.update(state="uploaded", size=123, digest="sha256:" + checksum)
        self.assertTrue(check())
        asset["digest"] = "sha256:" + "b" * 64
        with self.assertRaisesRegex(ValueError, "Conflicting Stable asset"):
            check()
        release.update(assets=[], immutable=True)
        with self.assertRaisesRegex(ValueError, "immutable"):
            check()

    @patch.dict(os.environ, {"GH_REPO": "test/Barista"})
    @patch("repositories.download")
    @patch("repositories.read_manifest", return_value={"version": "0.1.5", "source": "a" * 40,
                                                      "windows": {"seed_sha256": "c" * 64, "setup": {
                                                          "file": "BaristaSetup.exe", "sha256": "b" * 64}}})
    @patch("repositories.verify_windows")
    @patch("repositories.run")
    def test_stable_tag_must_match_preview_source(self, run, verify, manifest, download):
        run.side_effect = [json.dumps({"object": {"type": "tag", "sha": "b" * 40}}),
                           json.dumps({"object": {"type": "commit", "sha": "c" * 40}})]
        with self.assertRaisesRegex(ValueError, "Stable tag"):
            repositories.promote_windows("0.1.5")
        self.assertEqual(run.call_count, 2)

    def test_msi_archives_can_only_be_retried_with_the_original_inputs(self):
        with tempfile.TemporaryDirectory() as root:
            original = Path.cwd()
            os.chdir(root)
            try:
                package = Path("dist/Barista.msi")
                package.parent.mkdir()
                package.write_bytes(b"CI-tested payload")
                checksum = repositories.digest(package)
                meta = {"version": "0.1.5", "source": "a" * 40, "msi_sha256": checksum, "guest_sha256": "b" * 64}
                manifest = {"file": package.name, "sha256": checksum, "guest_sha256": "b" * 64}
                def retry():
                    repositories.write_json(Path("dist/windows-build.json"), meta)
                    return repositories.windows_input("0.1.5", "a" * 40, archived_windows=manifest)

                self.assertEqual(retry(), manifest)
                with self.assertRaisesRegex(ValueError, "Missing Windows setup"):
                    repositories.windows_input("0.1.5", "a" * 40)
                setup = Path("dist/BaristaSetup.exe")
                setup.write_bytes(b"previously signed setup bytes")
                meta["setup_sha256"] = repositories.digest(setup)
                with self.assertRaisesRegex(ValueError, "immutable"):
                    retry()
                manifest["setup"] = {"file": setup.name, "sha256": meta["setup_sha256"]}
                self.assertEqual(retry(), manifest)
                for key in ("msi_sha256", "setup_sha256", "guest_sha256"):
                    with self.subTest(key=key), patch.dict(meta, {key: "0" * 64}):
                        with self.assertRaisesRegex(ValueError, "immutable"):
                            retry()
                setup.write_bytes(b"changed setup")
                with self.assertRaisesRegex(ValueError, "immutable"):
                    retry()
            finally:
                os.chdir(original)

    def test_setup_metadata_and_executable_must_match(self):
        with tempfile.TemporaryDirectory() as root:
            original = Path.cwd()
            os.chdir(root)
            try:
                dist = Path("dist")
                dist.mkdir()
                setup = dist / "BaristaSetup.exe"
                meta = {"source": "a" * 40, "version": "0.1.5", "seed_sha256": "b" * 64}
                def check():
                    repositories.write_json(dist / "windows-build.json", meta)
                    return repositories.windows_input("0.1.5", "a" * 40)

                with self.assertRaisesRegex(ValueError, "Missing Windows setup"):
                    check()
                setup.write_bytes(b"wrong format")
                with self.assertRaisesRegex(ValueError, "Invalid Windows setup"):
                    check()
                dos = b"MZ" + bytes(58) + (64).to_bytes(4, "little")
                pe = b"PE\0\0\x64\x86\x01\0" + bytes(12) + (112).to_bytes(2, "little")
                optional_and_section = b"\x0b\x02" + bytes(110 + 40)
                setup.write_bytes(dos + pe + b"\x02\x20" + optional_and_section)
                with self.assertRaisesRegex(ValueError, "PE32\\+ x64 executable"):
                    check()
                setup.write_bytes(dos + pe + b"\x02\x00" + optional_and_section)
                with self.assertRaisesRegex(ValueError, "CI metadata"):
                    check()
                meta["setup_sha256"] = repositories.digest(setup)
                self.assertEqual(check(), {"setup": {"file": setup.name, "sha256": meta["setup_sha256"]},
                                           "seed_sha256": meta["seed_sha256"]})
                for key in ("version", "source", "setup_sha256", "seed_sha256"):
                    with self.subTest(key=key), patch.dict(meta, {key: "wrong"}):
                        with self.assertRaisesRegex(ValueError, "CI metadata"):
                            check()
                del meta["seed_sha256"]
                with self.assertRaisesRegex(ValueError, "CI metadata"):
                    check()
            finally:
                os.chdir(original)

    @patch("repositories.run")
    def test_manifest_accepts_signed_installer_formats(self, run):
        with tempfile.TemporaryDirectory() as root:
            directory = Path(root)
            msi = {"file": "Barista.msi", "sha256": "a" * 64, "guest_sha256": "b" * 64}
            setup = {"file": "BaristaSetup.exe", "sha256": "c" * 64}
            online = {"setup": setup, "seed_sha256": "d" * 64}
            dual = {**msi, "setup": setup}
            manifest = {"version": "0.1.5", "packages": dict.fromkeys(repositories.TARGETS, {})}
            for win, installers in [(online, [setup]), (msi, [msi]), (dual, [dual, setup])]:
                manifest["windows"] = win
                repositories.write_json(directory / "build.json", manifest)
                self.assertEqual(repositories.read_manifest(directory), manifest)
                self.assertEqual(list(repositories.windows_installers(win)), installers)
            for win in [{"setup": setup}, {"seed_sha256": "d" * 64}, {**online, "seed_sha256": "bad"},
                        {**msi, "guest_sha256": None}, {**msi, "file": "../Barista.msi"},
                        {**dual, "setup": {**setup, "file": "../BaristaSetup.exe"}},
                        {**online, "setup": {**setup, "sha256": "bad"}}]:
                manifest["windows"] = win
                repositories.write_json(directory / "build.json", manifest)
                with self.subTest(win=win), self.assertRaisesRegex(ValueError, "Invalid Windows"):
                    repositories.read_manifest(directory)


if __name__ == "__main__":
    unittest.main()
