import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch


spec = importlib.util.spec_from_file_location("guest_input", Path(__file__).with_name("windows-guest-input.py"))
guest_input = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guest_input)


class GuestArtifactTests(unittest.TestCase):
    def test_windows_installer_version_bounds(self):
        guest_input.validate_msi_version("0.1.23")
        guest_input.validate_msi_version("255.255.65535")
        for invalid in ("256.0.1", "0.256.1", "0.1.65536", "0.1.02", "0.1.2.0", "1.2"):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                guest_input.validate_msi_version(invalid)

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.guest = self.root / "guest.qcow2"
        self.guest.write_bytes(b"test image")
        self.checksum = self.root / "guest.qcow2.sha256"
        self.digest = hashlib.sha256(self.guest.read_bytes()).hexdigest()
        self.checksum.write_text(f"{self.digest}  guest.qcow2\n")

    @patch.object(guest_input.subprocess, "run")
    @patch.object(guest_input.subprocess, "check_output", return_value=b'{"format":"qcow2"}')
    def test_matching_standalone_artifact_gets_integrity_check(self, info, check):
        guest_input.verify(self.root, "qemu-img")
        info.assert_called_once_with(["qemu-img", "info", "--output=json", self.guest])
        check.assert_called_once_with(["qemu-img", "check", "-q", "-f", "qcow2", self.guest], check=True)

    @patch.object(guest_input.subprocess, "check_output")
    def test_wrong_digest_or_filename_never_reaches_qemu(self, info):
        for line in [f"{'0' * 64}  guest.qcow2", f"{self.digest}  other.qcow2"]:
            with self.subTest(line=line):
                self.checksum.write_text(line)
                with self.assertRaises(ValueError):
                    guest_input.verify(self.root, "qemu-img")
        info.assert_not_called()

    @patch.object(guest_input.subprocess, "run")
    @patch.object(guest_input.subprocess, "check_output")
    def test_unusable_or_dependent_images_fail_packaging(self, info, check):
        for description in [{"format": "raw"}, {"format": "qcow2", "backing-filename": "base.img"},
                            {"format": "qcow2", "format-specific": {"data": {"data-file": "external.raw"}}}]:
            with self.subTest(description=description):
                info.return_value = json.dumps(description)
                with self.assertRaises(ValueError):
                    guest_input.verify(self.root, "qemu-img")
        check.assert_not_called()
