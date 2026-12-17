import json
import textwrap
import unittest
import re
import shlex
from pathlib import Path
import subprocess
import tempfile
from unittest.mock import patch

from changes import FULL, LINUX_CHECKS, checks_for_event, decisions
from check_docs import missing_links


class ChangeDetectionTests(unittest.TestCase):
    def push(self, *paths, ref="refs/heads/main"):
        diff = b"".join(path.encode() + b"\0" for path in paths)
        with patch("changes.subprocess.check_output", return_value=diff):
            return checks_for_event("push", {"before": "abc", "ref": ref})

    def test_documentation_and_ci_helpers(self):
        self.assertEqual(self.push("README.md", "docs/user-guide.md", "docs/screenshots/home.png",
                                   ".github/scripts/test_ci.py"), set())
        self.assertEqual(self.push(".github/scripts/repositories.py", ".github/scripts/wait-for-pages-artifact.sh",
                                   ".github/workflows/repositories.yml", "README.md"), {"repositories"})

    def test_shared_changes_and_main_product_builds_are_paired(self):
        for path in ("VERSION", "app/gui/window.cpp", ".github/workflows/continuous.yml", "docs/example.cpp",
                     "core/drh/encoder/media_streamer.cpp", "packaging/linux/build-info.in", "CMakeLists.txt",
                     "app/windows/host_backend.cpp", "packaging/arch/PKGBUILD", "packaging/windows/guest/media.py"):
            with self.subTest(path=path):
                self.assertEqual(self.push("README.md", ".github/scripts/repositories.py", path), FULL)

    def test_manual_empty_and_unknown_history_require_build(self):
        self.assertEqual(self.push(), FULL)
        for name, event in (("workflow_dispatch", {}), ("merge_group", {}), ("push", {}),
                            ("push", {"before": "0" * 40}), ("pull_request", {"pull_request": None})):
            self.assertEqual(checks_for_event(name, event), FULL)

    def test_test_only_changes_select_their_toolchains_without_publishing(self):
        self.assertEqual(self.push("core/tests/keyboard_stream_tests.cpp"), {"linux"})
        self.assertEqual(self.push("app/windows/guest_status_test.cpp"), {"windows"})
        self.assertEqual(self.push("core/tests/core_tests.cpp"), {"linux", "desktop", "windows"})
        self.assertEqual(self.push(".github/scripts/check-guest-wifi.sh"), {"guest"})
        plan = self.push("core/tests/app_hook_pixels_tests.cpp", ".github/scripts/check-guest-wifi.sh",
                         ".github/scripts/repositories.py")
        self.assertEqual(plan, FULL - {"packages", "preview"})
        self.assertFalse(decisions(plan)["preview"])

    def test_deb_is_required_for_both_windows_consumers(self):
        for group in ("packages", "windows", "guest"):
            self.assertTrue(decisions({group})["deb"])
        for group in ("linux", "desktop", "repositories"):
            self.assertFalse(decisions({group})["deb"])
        self.assertFalse(any(decisions(set()).values()))

    def test_non_publishing_changes(self):
        def experiment(path):
            return self.push(path, ref="refs/heads/experiment/windows")
        self.assertEqual(experiment("packaging/arch/PKGBUILD"), {"packages"})
        self.assertEqual(experiment("packaging/appimage/build.sh"), {"packages"})
        self.assertEqual(self.push("packaging/appimage/build.sh"), FULL)
        self.assertEqual(experiment("app/windows/host_backend.cpp"), {"windows"})
        self.assertEqual(experiment("packaging/windows/guest/update.py"), {"guest", "windows"})
        self.assertEqual(experiment("scripts/windows_guest_identity.py"), {"guest", "windows"})
        self.assertEqual(experiment("core/drh/encoder/native_encoder.cpp"), FULL)
        self.assertEqual(experiment("VERSION"), FULL)

    def test_known_engine_tests_probes_and_benchmark_skip_packages_and_windows(self):
        for path in sorted(LINUX_CHECKS):
            with self.subTest(path=path):
                enabled = decisions(self.push(path))
                self.assertEqual({key for key, value in enabled.items() if value}, {"linux"})

    def test_remaining_engine_and_diagnostic_sources_are_linux_only(self):
        for name in ("app_hook_stream_tests.cpp", "hostapd_wps_tests.c", "pairing_tests.cpp",
                     "native_encoder_recon_probe.cpp", "minih264_cabac_probe.cpp",
                     "h264_qp_skip_probe.cpp", "native_encoder_benchmark.cpp"):
            with self.subTest(name=name):
                self.assertEqual(self.push(f"core/tests/{name}"), {"linux"})

    def test_unknown_test_like_paths_keep_full_checks(self):
        self.assertEqual(self.push("core/tests/new_probe.cpp"), FULL)
        self.assertEqual(self.push("app/gui/new_test.cpp"), FULL)

    def test_all_narrow_groups_together_cannot_publish(self):
        plan = self.push("docs/ci.md", "core/tests/native_encoder_recon_probe.cpp",
                         ".github/scripts/install-package.sh", ".github/scripts/repositories.py",
                         "app/windows/guest_status_test.cpp", "app/gui/x11_capture_test.cpp",
                         ".github/scripts/check-guest-wifi.sh")
        self.assertEqual(plan, FULL - {"preview"})
        self.assertFalse(decisions(plan)["preview"])

    @patch("changes.subprocess.check_output", side_effect=["base\n", b"README.md\0app/windows/service_main.cpp\0"])
    def test_pr_uses_merge_base_and_includes_both_sides_of_renames(self, command):
        selected = checks_for_event("pull_request", {"pull_request": {"base": {"sha": "abc"}}})
        self.assertEqual(selected, {"windows"})
        self.assertEqual(command.call_args_list[0].args[0], ["git", "merge-base", "abc", "HEAD"])
        self.assertEqual(command.call_args_list[1].args[0],
                         ["git", "diff", "--name-only", "--no-renames", "-z", "base", "HEAD"])

    @patch("changes.subprocess.check_output", side_effect=subprocess.CalledProcessError(1, "git"))
    def test_missing_git_history_fails_closed(self, command):
        self.assertEqual(checks_for_event("push", {"before": "missing"}), FULL)


class RequiredCheckTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        root = Path(__file__).resolve().parents[2]
        cls.workflow = (root / ".github/workflows/continuous.yml").read_text()
        gate = cls.workflow.split("  required:\n", 1)[1].split("python3 - <<'PY'\n", 1)[1].split("\n          PY", 1)[0]
        cls.gate = textwrap.dedent(gate)

    def run_gate(self, flags, **changes):
        jobs = {"changes": {"result": "success", "outputs": flags}, "docs": {"result": "success"}}
        for job, flag in re.findall(r"(?m)^  ([\w-]+):\n(?:(?!  \S).*\n)*?    if: needs\.changes\.outputs\.(\w+) == 'true'",
                                    self.workflow):
            jobs[job] = {"result": "success" if flags.get(flag) == "true" else "skipped"}
        for job, result in changes.items():
            jobs[job]["result"] = result
        with patch.dict("os.environ", NEEDS=json.dumps(jobs)):
            exec(self.gate, {"print": lambda *args: None})

    def flags(self, checks):
        return {key: str(value).lower() for key, value in decisions(checks).items()}

    def test_applicable_jobs(self):
        for checks in (set(), {"repositories"}, {"linux"}, {"desktop"}, {"packages"},
                       {"guest"}, {"windows"}, FULL - {"preview"}, FULL):
            with self.subTest(checks=checks):
                self.run_gate(self.flags(checks))

    def test_no_partial_or_malformed_preview(self):
        for job in ("docs", "changes", "test", "desktop", "deb", "rpm", "arch", "install",
                    "windows-guest", "windows", "repositories-test"):
            with self.subTest(job=job), self.assertRaises(AssertionError):
                self.run_gate(self.flags(FULL), **{job: "skipped"})
        for key, value in (("windows", "false"), ("guest", "false"), ("packages", "false"),
                           ("desktop", "false"), ("preview", ""), ("deb", "false")):
            with self.assertRaises(AssertionError):
                self.run_gate({**self.flags(FULL), key: value})
        with self.assertRaises(AssertionError):
            self.run_gate({**self.flags({"windows"}), "deb": "false"})
        with self.assertRaises(AssertionError):
            self.run_gate(self.flags({"windows"}), windows="failure")
        with self.assertRaises(AssertionError):
            self.run_gate(self.flags(set()), windows="success")
        with self.assertRaises(AssertionError):
            self.run_gate(self.flags(FULL), **{"windows-guest": "cancelled"})
        with self.assertRaises(AssertionError):
            self.run_gate(self.flags(FULL), install="failure")

    def test_publish_requires_main_event_selection_and_ci_gate(self):
        release = self.workflow.split("  release:\n", 1)[1]
        self.assertIn("needs: [changes, required]", release)
        for condition in ("github.event_name == 'push'", "github.event_name == 'workflow_dispatch'",
                          "github.ref == 'refs/heads/main'", "needs.changes.outputs.preview == 'true'",
                          "vars.BARISTA_REPOSITORIES_ENABLED == 'true'"):
            self.assertIn(condition, release)
        self.assertIn("source: ${{ github.sha }}", release)
        self.assertIn("version: ${{ needs.changes.outputs.version }}", release)

    def test_windows_jobs_share_one_verified_debian_seed_without_serialization(self):
        root = Path(__file__).resolve().parents[2]
        for name in ("windows", "windows-guest"):
            call = self.workflow.split(f"\n  {name}:\n", 1)[1].split("\n\n", 1)[0]
            self.assertIn("needs: [changes, deb]", call)
            called = (root / f".github/workflows/{name}.yml").read_text()
            self.assertIn("name: windows-provision", called)
            self.assertIn("actions/download-artifact@v4", called)
        deb = self.workflow.split("\n  deb:\n", 1)[1].split("\n  rpm:\n", 1)[0]
        self.assertLess(deb.index("ctest --test-dir build"), deb.index("prepare-windows-seed.sh"))
        self.assertEqual(self.workflow.count("name: windows-provision"), 1)


class PagesArtifactTests(unittest.TestCase):
    def test_each_deployment_uses_its_own_current_attempt_artifact(self):
        root = Path(__file__).resolve().parents[2]
        workflow = (root / ".github/workflows/repositories.yml").read_text()
        self.assertEqual(workflow.count("uses: actions/deploy-pages@v4"), 2)
        for var, prefix, upload in (
            ("PAGES_ARTIFACT", "github-pages", "upload-pages"),
            ("WINDOWS_PAGES_ARTIFACT", "github-pages-windows", "upload-windows-pages"),
        ):
            with self.subTest(artifact=var):
                self.assertIn(f"      {var}: {prefix}-${{{{ github.run_attempt }}}}", workflow)
                steps = workflow.split(f"        id: {upload}\n", 1)[1]
                steps = steps.split("      - uses: actions/deploy-pages@v4\n", 1)
                expression = f"${{{{ env.{var} }}}}"
                self.assertIn(f"          name: {expression}\n", steps[0])
                self.assertIn(f"steps.{upload}.outputs.artifact_id", steps[0])
                self.assertIn(f'wait-for-pages-artifact.sh "${var}" "$ARTIFACT_ID"', steps[0])
                self.assertIn(f"          artifact_name: {expression}\n", steps[1].split("      - ", 1)[0])


class DocumentationTests(unittest.TestCase):
    def test_local_links_images_and_external_urls(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            file = root / "README.md"
            (root / "guide.md").write_text("# Guide")
            file.write_text('[Guide](guide.md#section) [Web](https://example.com) '
                            '[Missing](missing.md) ![Image](missing.png) '
                            '<img src="logo.png">')
            errors = missing_links(root, file)
            self.assertEqual(len(errors), 3)
            self.assertTrue(any("missing.md" in error for error in errors))

    def test_fenced_examples_are_not_links(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            file = root / "README.md"
            file.write_text('```md\n[example](not-a-real-file.md)\n```')
            self.assertEqual(missing_links(root, file), [])


class BuildDependencyTests(unittest.TestCase):
    @staticmethod
    def installed_packages(job, manager):
        root = Path(__file__).resolve().parents[2]
        workflow = (root / ".github/workflows/continuous.yml").read_text()
        section = re.search(r"(?ms)^  " + re.escape(job) + r":\n(.*?)(?=^  [\w-]+:\n|\Z)", workflow)[1]
        for line in section.replace("\\\n", " ").splitlines():
            if manager not in line:
                continue
            words = shlex.split(line)
            if manager not in words:
                continue
            index = words.index(manager)
            if manager == "pacman" and "-Syu" in words:
                return set(word for word in words[index + 1:] if not word.startswith("-"))
            if "install" in words[index + 1:]:
                return set(word for word in words[words.index("install", index) + 1:] if not word.startswith("-"))
        raise AssertionError(f"No dependency installer found for {job}")

    def test_appimage_uses_tested_deb_before_signed_publication(self):
        root = Path(__file__).resolve().parents[2]
        workflows = root / ".github/workflows"
        continuous = (workflows / "continuous.yml").read_text()
        deb = continuous.split("\n  deb:\n", 1)[1].split("\n  rpm:\n", 1)[0]
        steps = ("ctest --test-dir build", "cpack --config", "bash packaging/appimage/build.sh",
                 "bash packaging/appimage/test.sh", "name: package-appimage")
        positions = [deb.index(step) for step in steps]
        self.assertEqual(positions, sorted(positions))
        for step in steps[-3:]:
            self.assertIn("if: needs.changes.outputs.packages == 'true'",
                          deb[:deb.index(step)].rsplit("\n      - ", 1)[1])
        self.assertIn("pattern: package-{deb,rpm,arch,appimage}", (workflows / "repositories.yml").read_text())
        self.assertTrue({"qt6-wayland", "squashfs-tools", "patchelf", "desktop-file-utils", "curl"}
                        <= self.installed_packages("deb", "apt-get"))

    def test_capture_test_dependencies_are_explicit(self):
        for job, manager, dependency in (("test", "apt-get", "python3-cryptography"),
                                          ("deb", "apt-get", "python3-cryptography"),
                                          ("rpm", "dnf", "python3-cryptography")):
            with self.subTest(job=job):
                self.assertIn(dependency, self.installed_packages(job, manager))

    def test_arch_installs_package_dependencies_before_makepkg(self):
        root = Path(__file__).resolve().parents[2]
        pkgbuild = (root / "packaging/arch/PKGBUILD").read_text()
        required = set()
        for field in ("depends", "checkdepends"):
            required.update(shlex.split(re.search(r"(?m)^" + field + r"=\((.*?)\)$", pkgbuild)[1]))
        installed = self.installed_packages("arch", "pacman")
        self.assertFalse(required - installed, f"Arch CI dependencies missing: {sorted(required - installed)}")


if __name__ == "__main__":
    unittest.main()
