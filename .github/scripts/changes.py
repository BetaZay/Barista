"""Select CI checks conservatively. Unknown inputs run the full pipeline."""
import json
import os
from pathlib import PurePosixPath
import subprocess


# Each Preview needs the Linux packages and Windows installer from one commit.
# Only a full build may publish. A union of test-only changes never does.
FULL = frozenset({"linux", "desktop", "packages", "windows", "guest", "repositories", "preview"})
CI_HELPERS = {
    ".github/scripts/check_docs.py",
    ".github/scripts/test_ci.py",
    ".github/scripts/test_windows_guest_input.py",
    ".github/scripts/windows-guest-input.py",
}
REPOSITORY_TOOLS = {
    ".github/scripts/repositories.py",
    ".github/scripts/test_repositories.py",
    ".github/scripts/test_repository_tools.py",
    ".github/scripts/wait-for-pages-artifact.sh",
    ".github/workflows/repositories.yml",
}
WINDOWS_CHECKS = {
    ".github/scripts/test-windows-setup.ps1",
    ".github/scripts/windows-install-test.ps1",
    ".github/scripts/windows-verify-msi.ps1",
    "scripts/windows-guest-control-tests.py",
    "core/tests/windows_apphook_stream_test.cpp",
    "app/gui/windows_setup_test.cpp",
    "packaging/windows/online/tests/PackageTest.cs",
    "packaging/windows/apply-update-test.ps1",
    "packaging/windows/provision-guest-test.ps1",
    "packaging/windows/setup-usb-test.ps1",
}
GUEST_CHECKS = {
    ".github/workflows/windows-guest.yml",
    ".github/scripts/check-guest-wifi.sh",
    ".github/scripts/test_windows_backend_identity.py",
}
PACKAGE_CHECKS = {
    ".github/scripts/build-test-ffmpeg.sh",
    ".github/scripts/check-package.sh",
    ".github/scripts/install-package.sh",
    ".github/scripts/test_init_scripts.py",
    ".github/scripts/test_package_hooks.py",
}
# Test sources compiled under BARISTA_BUILD_ENGINE, including probes and the
# benchmark built by the default Linux target, plus Linux-only service tests.
LINUX_CHECKS = {
    "scripts/prepare-real-replay-tests.py",
    "scripts/test-capture-workflow.py",
    "scripts/test-encoder-reconstruction.py",
    "scripts/test-minih264-cabac.py",
    "scripts/test-qp-after-skips.py",
    "app/service/log_sanitizer_test.cpp",
    "app/service/uinput_output_test.cpp",
    *("core/tests/" + name for name in (
        "ap_tsf_clock_tests.cpp", "app_hook_nfc_tests.cpp", "app_hook_stream_tests.cpp",
        "app_hook_tests.cpp", "format_slot_scheduler_tests.cpp", "gamepad_home_menu_tests.cpp",
        "gamepad_media_tests.cpp", "h264_bit_writer_tests.cpp", "h264_cabac_tests.cpp",
        "h264_contexts_tests.cpp", "h264_qp_skip_probe.cpp", "hostapd_output_tests.cpp",
        "hostapd_regulatory_tests.c", "hostapd_wps_tests.c", "keyboard_ipc_tests.cpp",
        "keyboard_stream_tests.cpp", "legacy_control_tests.cpp", "media_recovery_tests.cpp",
        "minih264_cabac_probe.cpp", "minih264_tests.cpp", "monitor_tsf_estimator_tests.cpp",
        "native_encoder_benchmark.cpp", "native_encoder_recon_probe.cpp", "nfc_tests.cpp",
        "pairing_tests.cpp", "real_replay_tests.cpp", "serial_video_sender_tests.cpp",
        "server_core_tests.cpp", "software_keyboard_tests.cpp", "video_backpressure_tests.cpp",
        "video_packet_schedule_tests.cpp", "wifi_capability_tests.cpp", "x264_encoder_tests.cpp",
    )),
}
LINUX_DESKTOP_CHECKS = {
    "app/gui/x11_capture_test.cpp",
    "app/gui/portal_capture_test.cpp",
    "core/tests/subnet_conflict_tests.cpp",
}
PORTABLE_CHECKS = {
    "app/branding/idle_screen_test.cpp",
    "app/cli/cli_test.cpp",
    "app/gui/amiibo_catalog_test.cpp",
    "app/gui/desktop_audio_test.cpp",
    "app/gui/single_instance_test.cpp",
    "app/gui/update_checker_test.cpp",
    "app/gui/window_test.cpp",
    "core/tests/app_hook_pixels_tests.cpp",
    "core/tests/core_tests.cpp",
    "core/tests/desktop_input_tests.cpp",
    "core/tests/motion_calibration_tests.cpp",
    "core/tests/touch_mouse_tests.cpp",
}


def documentation(path):
    suffix = PurePosixPath(path).suffix.lower()
    return suffix == ".md" or (path.startswith("docs/screenshots/") and suffix in {".png", ".jpg", ".webp"})


def checks_for_path(path, *, paired):
    if documentation(path) or path in CI_HELPERS:
        return set()  # The docs and CI helper checks always run.
    if path in REPOSITORY_TOOLS:
        return {"repositories"}
    if path in PACKAGE_CHECKS:
        return {"packages"}
    if path in LINUX_DESKTOP_CHECKS:
        return {"linux", "desktop"}
    if path in LINUX_CHECKS:
        return {"linux"}
    if path in GUEST_CHECKS:
        return {"guest"}
    if path in WINDOWS_CHECKS or (path.startswith("app/windows/") and path.endswith("_test.cpp")):
        return {"windows"}
    if path in PORTABLE_CHECKS:
        return {"linux", "desktop", "windows"}

    # Only narrow product builds on PRs and the non-publishing experiment branch.
    # The Linux service, encoder and DEB also ship inside the Windows guest.
    if not paired:
        if path.startswith(("packaging/arch/", "packaging/openrc/", "packaging/runit/", "packaging/appimage/")):
            return {"packages"}
        if path.startswith(("app/gui/x11_capture.", "app/gui/portal_capture.")):
            return {"linux", "desktop", "packages"}
        if path.startswith("packaging/windows/guest/") or path in {
            "scripts/windows-guest-build-inputs.py", "scripts/windows-guest-smoke.py",
            "scripts/windows_guest_identity.py", ".github/scripts/prepare-windows-seed.sh",
        }:
            return {"guest", "windows"}
        if path.startswith(("app/windows/", "app/gui/windows_", "core/api/app_hook_windows",
                            "packaging/windows/")) or path in {
            ".github/workflows/windows.yml", ".github/scripts/windows-tools.ps1",
            ".github/scripts/build-windows-setup.ps1", ".github/scripts/prepare-windows-verifier.cmake",
        }:
            return {"windows"}
    return FULL


def checks_for_event(event_name, event):
    if event_name not in {"push", "pull_request"}:
        return FULL
    try:
        pr = event_name == "pull_request"
        base = event["pull_request"]["base"]["sha"] if pr else event["before"]
        if not base or set(base) == {"0"}:
            return FULL
        if pr:
            base = subprocess.check_output(["git", "merge-base", base, "HEAD"], text=True).strip()
        changed = subprocess.check_output(["git", "diff", "--name-only", "--no-renames", "-z", base, "HEAD"])
        paths = changed.decode().rstrip("\0").split("\0") if changed else []
    except (KeyError, TypeError, OSError, subprocess.CalledProcessError, UnicodeError):
        return FULL
    if not paths:
        return FULL
    paired = not pr and event.get("ref") != "refs/heads/experiment/windows"
    selected = set()
    for path in paths:
        selected.update(checks_for_path(path, paired=paired))
        if selected == FULL:
            break
    return selected


def decisions(checks):
    return {
        "linux": "linux" in checks,
        "desktop": "desktop" in checks,
        "packages": "packages" in checks,
        "deb": bool(checks & {"packages", "guest", "windows"}),
        "windows": "windows" in checks,
        "guest": "guest" in checks,
        "repositories": "repositories" in checks,
        "preview": "preview" in checks,
    }


if __name__ == "__main__":
    with open(os.environ["GITHUB_EVENT_PATH"], encoding="utf-8") as source:
        checks = checks_for_event(os.environ["GITHUB_EVENT_NAME"], json.load(source))
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
        for key, enabled in decisions(checks).items():
            print(f"{key}={str(enabled).lower()}", file=output)
    print("Selected checks:", ", ".join(sorted(checks)) or "documentation and CI helpers only")
