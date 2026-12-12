import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from windows_guest_identity import PROGRAMS, UnprovenPackage, file_digest, guest_ids


@unittest.skipUnless(sys.platform == "linux" and all(shutil.which(tool) for tool in ("c++", "ar", "ranlib")),
                     "native Linux toolchain required")
class NativeBuildWitnessTests(unittest.TestCase):
    def test_replay_replaces_archive_members_across_release_lengths(self):
        script = Path(__file__).resolve().parents[2] / "scripts" / "windows-guest-build-inputs.py"
        spec = importlib.util.spec_from_file_location("guest_build_inputs", script)
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            commands = {}
            for index, output in enumerate(builder.OBJECTS):
                source = build / f"{index}.cpp"
                if index == 2:
                    source.write_text('extern const char* stamp(); int main() { return stamp()[0]; }')
                else:
                    source.write_text('const char* stamp() { return BARISTA_VERSION_STRING BARISTA_SOURCE_REVISION; }')
                commands[output] = f'c++ -DBARISTA_VERSION_STRING=x -DBARISTA_SOURCE_REVISION=y -c "{source}" -o {output}'
            for archive, obj in zip(builder.ARCHIVES, builder.OBJECTS[:2]):
                commands[archive] = f": && ar qc {archive} {obj} && ranlib {archive} && :"
            main = builder.OBJECTS[2]
            for target, linked in (("app/drcd", builder.ARCHIVES[0]), ("app/barista-cli", builder.ARCHIVES[1]),
                                   ("app/barista-service", builder.OBJECTS[3])):
                commands[target] = f": && c++ {main} {linked} -o {target} && :"
            original = builder.replay(build, commands, build / "reused", "0.1.9", "a" * 40)
            changed = builder.replay(build, commands, build / "reused", "0.1.1000", "b" * 40)
            fresh = builder.replay(build, commands, build / "fresh", "0.1.1000", "b" * 40)
            self.assertEqual(changed, fresh)
            self.assertTrue(all(changed[name] != original[name] for name in PROGRAMS))


@unittest.skipUnless(shutil.which("dpkg-deb"), "Ubuntu DEB tools required")
class BackendIdentityTests(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.stage = self.root / "stage"
        self.package = self.root / "barista.deb"
        self.recipe = {"baseSha256": "0" * 64, "aptSnapshot": "20261201T000000Z", "gamepadQp": 28,
                       "version": "0.1.9", "packageVersion": "0.1.9-1", "source": "a" * 40}
        self.config = {"write_files": [{"path": "/opt/barista-test/package-version", "content": "0.1.9-1\n"},
                                       {"path": "/opt/barista-test/radio.py", "content": "guest radio"},
                                       {"path": "/opt/barista-test/runtime-files",
                                        "content": "/opt/barista-test/package-version\n/opt/barista-test/radio.py\n"},
                                       {"path": "/opt/barista-test/dispatch.sh", "content": "maintenance entry"}]}
        self.meta = {"instance-id": "first", "local-hostname": "barista"}
        self.programs = {name: "d" * 64 for name in PROGRAMS}
        self.witness = {"schema": 1, "packages": {}}
        self.write("usr/share/barista/fonts/Jost-Regular.ttf", "GamePad font")
        self.write("usr/bin/barista", "Qt desktop")
        self.write("usr/libexec/barista/barista-hostapd", "Wireless daemon")
        self.write("DEBIAN/postinst", "#!/bin/sh\nexit 0\n").chmod(0o755)
        self.build()

    def write(self, path, text):
        file = self.stage / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text)
        return file

    def build(self, dependency="libc6"):
        recipe = self.recipe
        self.write("DEBIAN/control", f"Package: barista\nArchitecture: amd64\nVersion: {recipe['packageVersion']}\n"
                   f"Depends: {dependency}\nMaintainer: Barista <test@example.com>\nDescription: fixture\n")
        self.write("usr/share/barista/build-info", f"version={recipe['version']}\nrevision={recipe['source']}\n")
        for path in PROGRAMS:
            self.write(path, "program with stamps " + recipe["version"] + recipe["source"])
        subprocess.run(["dpkg-deb", "--root-owner-group", "-Znone", "--build", self.stage, self.package],
                       stdout=subprocess.DEVNULL, check=True)
        self.witness["packages"][file_digest(self.package)] = self.programs.copy()

    def identity(self):
        return guest_ids(self.recipe, self.config, self.meta, self.package, self.witness)[0]

    def environment(self):
        return guest_ids(self.recipe, self.config, self.meta, self.package, self.witness)[1]

    def test_host_release_and_desktop_do_not_change_guest(self):
        original = self.identity()
        environment = self.environment()
        self.recipe.update(version="0.1.1000", packageVersion="0.1.1000-2", source="b" * 40)
        self.config["write_files"][0]["content"] = "0.1.1000-2\n"
        self.meta["instance-id"] = "second"
        self.write("usr/bin/barista", "new setup text")
        self.write("usr/share/icons/new-icon.svg", "new desktop branding")
        self.build()
        self.assertEqual(self.identity(), original)
        self.assertEqual(self.environment(), environment)

    def test_engine_bridge_and_assets_update_in_same_environment(self):
        original = self.identity()
        environment = self.environment()
        self.assertRegex(environment, r"^[0-9a-f]{64}$")
        self.config["write_files"][1]["content"] += " updated"
        self.programs[next(iter(PROGRAMS))] = "e" * 64
        self.write("usr/share/barista/fonts/Jost-Regular.ttf", "new runtime asset")
        self.build()
        self.assertNotEqual(self.identity(), original)
        self.assertEqual(self.environment(), environment)

    def test_whpx_boot_fix_reuses_existing_ubuntu_environment(self):
        guest = Path(__file__).resolve().parents[2] / "packaging/windows/guest"
        self.config["write_files"][2]["content"] = (guest / "runtime-files").read_text()
        for name in ("configure-engine.sh", "check.sh"):
            entry = {"path": f"/opt/barista-test/{name}", "content": "old runtime"}
            self.config["write_files"].append(entry)
            previous, environment = self.identity(), self.environment()
            entry["content"] = (guest / name).read_text()
            with self.subTest(name=name):
                self.assertNotEqual(self.identity(), previous)
                self.assertEqual(self.environment(), environment)

    def test_image_compatibility_rejects_system_or_bootstrap_changes(self):
        original = self.environment()
        for field in ("baseSha256", "aptSnapshot"):
            value = self.recipe[field]
            self.recipe[field] += "1"
            self.assertNotEqual(self.environment(), original)
            self.recipe[field] = value
        self.config["write_files"][3]["content"] += " changed"
        self.assertNotEqual(self.environment(), original)
        self.config["write_files"][3]["content"] = "maintenance entry"
        self.build(dependency="libc6, iw")
        self.assertNotEqual(self.environment(), original)
        self.write("DEBIAN/postinst", "#!/bin/sh\nexit 1\n")
        self.build()
        self.assertNotEqual(self.environment(), original)
        del self.config["write_files"][2]
        self.assertIsNone(self.environment())

    def test_runtime_changes_require_a_new_guest(self):
        original = self.identity()
        for field, value in (("baseSha256", "9" * 64), ("aptSnapshot", "20270101T000000Z"), ("gamepadQp", 30)):
            with self.subTest(field=field):
                saved = self.recipe[field]
                self.recipe[field] = value
                self.assertNotEqual(self.identity(), original)
                self.recipe[field] = saved
        self.config["write_files"][1]["content"] += "fix"
        self.assertNotEqual(self.identity(), original)
        self.config["write_files"][1]["content"] = "guest radio"
        for path in ("usr/libexec/barista/barista-hostapd", "usr/share/barista/fonts/Jost-Regular.ttf",
                     "DEBIAN/postinst"):
            with self.subTest(path=path):
                saved = (self.stage / path).read_text()
                self.write(path, saved + "update")
                self.build()
                self.assertNotEqual(self.identity(), original)
                self.write(path, saved)
        self.build(dependency="libc6, wireless-regdb")
        self.assertNotEqual(self.identity(), original)
        self.programs[next(iter(PROGRAMS))] = "e" * 64
        self.build()
        self.assertNotEqual(self.identity(), original)

    def test_mismatch_requires_a_new_build_witness(self):
        self.witness["packages"].clear()
        with self.assertRaises(UnprovenPackage):
            self.identity()
        self.build()
        self.config["write_files"][0]["content"] = "unknown"
        with self.assertRaisesRegex(ValueError, "cloud-init"):
            self.identity()
        self.recipe["source"] = "b" * 40
        with self.assertRaisesRegex(ValueError, "provenance"):
            self.identity()

    @unittest.skipUnless(sys.platform == "linux" and importlib.util.find_spec("pycdlib"),
                         "Linux seed builder needs pycdlib")
    def test_shared_ci_seed_requires_matching_deb_version_and_source(self):
        repo = Path(__file__).resolve().parents[2]
        script = repo / ".github/scripts/prepare-windows-seed.sh"
        witness = self.root / "witness.json"
        witness.write_text(json.dumps(self.witness))
        expected = {"BARISTA_VERSION": self.recipe["version"], "GITHUB_SHA": self.recipe["source"]}

        def run(name, **overrides):
            destination = self.root / name
            result = subprocess.run(["bash", script, self.package, witness, destination],
                                    cwd=repo, env={**os.environ, **expected, **overrides},
                                    text=True, capture_output=True)
            return result, destination

        for name, change in (("wrong-version", {"BARISTA_VERSION": "0.2.9"}),
                             ("wrong-source", {"GITHUB_SHA": "b" * 40})):
            with self.subTest(name=name):
                result, destination = run(name, **change)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse((destination / "seed.iso").exists())

        result, destination = run("matched")
        self.assertEqual(result.returncode, 0, result.stderr)
        recipe = json.loads((destination / "recipe.json").read_text())
        self.assertEqual(recipe["source"], expected["GITHUB_SHA"])
        self.assertEqual(recipe["version"], expected["BARISTA_VERSION"])
        self.assertEqual(recipe["seedSha256"], file_digest(destination / "seed.iso"))

    @unittest.skipUnless(importlib.util.find_spec("pycdlib"), "seed builder needs pycdlib")
    def test_legacy_migration_requires_verified_equivalent_seed(self):
        script = Path(__file__).resolve().parents[2] / "scripts" / "windows-guest-smoke.py"
        witness = self.root / "witness.json"
        def seed(name, *legacy, check=True):
            witness.write_text(json.dumps(self.witness))
            out = self.root / name
            result = subprocess.run([sys.executable, script, "seed", "--package", self.package,
                                     "--build-inputs", witness, "--source", self.recipe["source"],
                                     "--version", self.recipe["version"], "--output", out, *legacy],
                                    text=True, capture_output=True)
            if not check:
                return result
            self.assertEqual(result.returncode, 0, result.stderr)
            return json.loads((out / "recipe.json").read_text())

        old = seed("old")
        old.pop("backendId")
        old.pop("environmentId")
        (self.root / "old" / "recipe.json").write_text(json.dumps(old))
        legacy = ("--legacy-provision", self.root / "old")
        equivalent = seed("new", *legacy)
        self.assertNotEqual(equivalent["seedSha256"], old["seedSha256"])
        self.assertEqual(equivalent["compatibleSeedSha256"], [old["seedSha256"]])
        self.write("usr/libexec/barista/barista-hostapd", "changed radio backend")
        self.build()
        changed = seed("changed", *legacy)
        self.assertNotEqual(changed["backendId"], equivalent["backendId"])
        self.assertEqual(changed["environmentId"], equivalent["environmentId"])
        self.assertNotIn("compatibleSeedSha256", changed)
        self.witness["packages"] = {file_digest(self.package): self.programs}
        self.assertNotIn("compatibleSeedSha256", seed("unproven", *legacy))
        with (self.root / "old" / "seed.iso").open("ab") as stream:
            stream.write(b"corrupt")
        corrupt = seed("corrupt", *legacy, check=False)
        self.assertNotEqual(corrupt.returncode, 0)
        self.assertIn("seed digest differs", corrupt.stderr)


if __name__ == "__main__":
    unittest.main()
