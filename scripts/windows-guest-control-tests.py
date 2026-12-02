"""Exercise Start against fresh and previously enrolled guest state."""

import importlib.util
from pathlib import Path
import tempfile
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

path = Path(__file__).resolve().parents[1] / "packaging/windows/guest/status.py"
spec = importlib.util.spec_from_file_location("guest_status", path)
guest = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guest)


class MediaTimingTests(unittest.TestCase):
    def test_returns_latest_media_counters(self):
        service = Mock()
        control = guest.GuestControl(service, None)
        service.GetDiagnostics.return_value = {"report": "schema_version=1\nRecent events"}
        self.assertEqual(control.invoke("GetMediaTiming", {}), "")
        counters = "latest_media_timing=frames=90\nlatest_transport_stats=errors=0"
        service.GetDiagnostics.return_value = {"report": f"platform=linux\n{counters}\nRecent events"}
        self.assertEqual(control.invoke("GetMediaTiming", {}), counters)


class StartTests(unittest.TestCase):
    def test_status_preserves_legacy_pairings(self):
        service = Mock()
        service.GetStatus.return_value = {"phase": "idle"}
        service.SavedGamePads.return_value = []
        control = guest.GuestControl(service, None)
        with tempfile.TemporaryDirectory() as directory, patch.dict(sys.modules, {"dbus": SimpleNamespace(Boolean=bool)}):
            credential_file = Path(directory) / "credentials.conf"
            with patch.object(guest, "CREDENTIALS", credential_file):
                self.assertTrue(control.invoke("GetStatus", {})["needsPairing"])
                credential_file.touch()
                self.assertFalse(control.invoke("GetStatus", {})["needsPairing"])

    def test_new_installation_keeps_usb_free(self):
        service = Mock()
        service.SavedGamePads.return_value = []
        control = guest.GuestControl(service, "1-9")
        with tempfile.TemporaryDirectory() as directory, patch.object(guest, "CREDENTIALS", Path(directory) / "credentials.conf"):
            with patch.object(control, "adapter") as adapter:
                with self.assertRaisesRegex(ValueError, "Open GamePads → Add GamePad"):
                    control.invoke("Start", {"country": "US"})
                adapter.assert_not_called()
        service.StartSessionWithCountry.assert_not_called()

    def test_legacy_credentials_reach_native_engine(self):
        service = Mock()
        service.SavedGamePads.return_value = []
        control = guest.GuestControl(service, "1-9")
        with tempfile.TemporaryDirectory() as directory:
            credential_file = Path(directory) / "credentials.conf"
            credential_file.touch()
            with patch.object(guest, "CREDENTIALS", credential_file), patch.object(control, "adapter",
                    return_value={"interface": "wlan0", "usbId": "2357:011e", "ap": True}):
                control.invoke("Start", {"country": "US"})
        service.StartSessionWithCountry.assert_called_once_with("wlan0", "real", "US", timeout=135)


if __name__ == "__main__":
    unittest.main()
