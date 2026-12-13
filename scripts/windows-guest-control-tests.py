"""Exercise the Windows guest control service and engine launcher."""

import importlib.util
from pathlib import Path
import subprocess
import tempfile
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

path = Path(__file__).resolve().parents[1] / "packaging/windows/guest/status.py"
spec = importlib.util.spec_from_file_location("guest_status", path)
guest = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guest)
radio_spec = importlib.util.spec_from_file_location("guest_radio", path.with_name("radio.py"))
radio = importlib.util.module_from_spec(radio_spec)
radio_spec.loader.exec_module(radio)


@unittest.skipUnless(sys.platform == "linux", "The guest launcher uses Linux sysfs and /bin/sh")
class EngineLauncherTests(unittest.TestCase):
    def launch(self, *, vendor="2357", product="011e", driver="rtw88_8821au", bus="vhci_hcd.0",
               pair=False, country="US", channel="149", **overrides):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            usb = root / bus / "usb1" / "1-2"
            device = usb / "1-2:1.0"
            device.mkdir(parents=True)
            (usb / "idVendor").write_text(vendor + "\n")
            (usb / "idProduct").write_text(product + "\n")
            (root / driver).mkdir()
            (device / "driver").symlink_to(root / driver)
            interface = root / "net" / "wlan0"
            interface.mkdir(parents=True)
            (interface / "device").symlink_to(device)

            launcher = path.with_name("engine.sh").read_text()
            (root / "engine").write_text(launcher.replace("/sys/class/net/", "./net/")
                                        .replace("/etc/barista/", "./etc/"))
            stub = root / "engine.guest"
            stub.write_text("#!/bin/sh\nexec env\n")
            stub.chmod(0o755)
            args = ["--interface", "wlan0"] + (["--pair"] if pair else [])
            env = {"PATH": "/usr/bin:/bin", "DRCD_REGULATORY_COUNTRY": country, "DRCD_AP_CHANNEL": channel}
            result = subprocess.run(["/bin/sh", "./engine", *args], cwd=root, env={**env, **overrides},
                                    check=True, text=True, stdout=subprocess.PIPE)
            return dict(line.split("=", 1) for line in result.stdout.splitlines()
                        if line.startswith(("DRCD_PERIODIC_IDR=", "DRCD_PAIR_")))

    def test_launcher_leaves_the_keyframe_policy_to_the_service(self):
        self.assertEqual(self.launch(), {})
        self.assertEqual(self.launch(country="JP", channel="36"), {})
        for value in ("1", "0", ""):
            with self.subTest(value=value):
                self.assertEqual(self.launch(DRCD_PERIODIC_IDR=value), {"DRCD_PERIODIC_IDR": value})
                self.assertEqual(self.launch(product="011f", DRCD_PERIODIC_IDR=value), {"DRCD_PERIODIC_IDR": value})

    def test_only_the_verified_virtual_usb_adapter_matches(self):
        for mismatch in ({"vendor": "1234"}, {"product": "011f"}, {"driver": "mt76x2u"}, {"bus": "xhci_hcd.0"}):
            with self.subTest(mismatch=mismatch):
                self.assertEqual(self.launch(**mismatch), {})
                self.assertEqual(self.launch(pair=True, **mismatch), {})

    def test_pairing_keeps_its_us_channel_policy_only(self):
        policy = {"DRCD_PAIR_WINDOW_SECONDS": "180", "DRCD_PAIR_CHANNEL_SWEEP": "0"}
        self.assertEqual(self.launch(pair=True), policy)
        self.assertEqual(self.launch(pair=True, DRCD_PERIODIC_IDR="1"), {**policy, "DRCD_PERIODIC_IDR": "1"})
        self.assertEqual(self.launch(pair=True, country="CA"), {})
        self.assertEqual(self.launch(pair=True, channel="36"), {})


class UsbRelayTests(unittest.TestCase):
    def test_partial_write_retries_only_unsent_bytes_and_resets_delay(self):
        stop = Mock()
        stop.wait.return_value = False
        with patch.object(radio.os, "write", side_effect=[2, 0, 0, 1, 0, 3]) as write:
            self.assertTrue(radio.write_usb(7, b"abcdef", stop))
        self.assertEqual([bytes(call.args[1]) for call in write.call_args_list],
                         [b"abcdef", b"cdef", b"cdef", b"cdef", b"def", b"def"])
        self.assertEqual([call.args[0] for call in stop.wait.call_args_list], [0.001, 0.002, 0.001])

    def test_zero_progress_wait_is_capped_and_cancelable(self):
        stop = Mock()
        stop.wait.side_effect = [False] * 9 + [True]
        with patch.object(radio.os, "write", side_effect=[0] * 10) as write:
            self.assertFalse(radio.write_usb(7, b"pending", stop))
        self.assertEqual(write.call_count, 10)
        self.assertEqual([call.args[0] for call in stop.wait.call_args_list][-3:], [0.05] * 3)

    def test_positive_writes_do_not_wait_and_errors_are_not_retried(self):
        stop = Mock()
        with patch.object(radio.os, "write", side_effect=[2, 2, BrokenPipeError()]):
            self.assertTrue(radio.write_usb(7, b"data", stop))
            with self.assertRaises(BrokenPipeError):
                radio.write_usb(7, b"error", stop)
        stop.wait.assert_not_called()


class MediaTimingTests(unittest.TestCase):
    def test_returns_latest_media_counters(self):
        service = Mock()
        control = guest.GuestControl(service, None)
        service.GetDiagnostics.return_value = {"report": "schema_version=1\nRecent events"}
        self.assertEqual(control.invoke("GetMediaTiming", {}), "")
        counters = "latest_media_timing=frames=90\nlatest_transport_stats=errors=0"
        service.GetDiagnostics.return_value = {"report": f"platform=linux\n{counters}\nRecent events"}
        self.assertEqual(control.invoke("GetMediaTiming", {}), counters)


class HeartbeatTests(unittest.TestCase):
    def test_reports_only_recognized_port_counters(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertEqual(list(guest.port_counters(root / "missing")), [])
            sample = ("name: org.barista.usb.1\nguest_connected: 1\nhost_connected: 1\noutvq_full: 0\n"
                      "bytes_sent: 218\nbytes_received: 4923456789\nbytes_discarded: 3\nother: secret\n")
            for index, record in enumerate((sample, sample.replace("usb", "other"),
                                            sample.replace("218", "1 secret"), sample.replace("full: 0", "full: 2"),
                                            sample.replace("usb.1", "usb.10"), "bytes_received: 42\n")):
                (root / f"vport2p{index}").write_text(record, encoding="ascii")
            (root / "vport2p6").write_bytes(b"\xff")
            (root / "vport2p7").mkdir()
            self.assertEqual(list(guest.port_counters(root)), ["BARISTA_PORT usb 1 1 0 218 4923456789 3"])

    def test_only_enabled_for_explicit_firmware_flag(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(guest.subprocess, "Popen") as spawn:
            flag = Path(directory) / "raw"
            with patch.object(guest, "KERNEL_TRACE", flag):
                self.assertIsNone(guest.start_heartbeat())
                flag.write_bytes(b"0")
                self.assertIsNone(guest.start_heartbeat())
                spawn.assert_not_called()
                flag.write_bytes(b"1\0")
                self.assertIs(guest.start_heartbeat(), spawn.return_value)
                spawn.assert_called_once_with([sys.executable, guest.__file__, "--kernel-heartbeat"],
                    stdin=guest.subprocess.DEVNULL, stdout=guest.subprocess.DEVNULL, stderr=guest.subprocess.DEVNULL)
                spawn.side_effect = OSError
                self.assertIsNone(guest.start_heartbeat())

    def test_reopens_after_getty_hangup_and_handles_busy_console(self):
        with patch.object(guest, "port_counters", return_value=["BARISTA_PORT control 1 1 0 25 12 0"]), \
             patch.object(guest.os, "O_NONBLOCK", 0x800, create=True), \
             patch.object(guest.os, "O_NOCTTY", 0x100, create=True), \
             patch.object(guest.os, "open", side_effect=[OSError(), 7, 8, 9]) as opened, \
             patch.object(guest.os, "write", side_effect=[OSError(5, "I/O error"), BlockingIOError(), 25, 33]) as written, \
             patch.object(guest.os, "close") as closed, \
             patch.object(guest.time, "monotonic_ns", side_effect=[6000000000, 11000000000, 16000000000]), \
             patch.object(guest.time, "sleep", side_effect=[None, None, None, StopIteration]) as slept:
            with self.assertRaises(StopIteration):
                guest.kernel_heartbeat()
            self.assertEqual([call.args for call in opened.call_args_list],
                             [("/dev/ttyS0", guest.os.O_WRONLY | guest.os.O_NONBLOCK | guest.os.O_NOCTTY)] * 4)
            self.assertEqual([call.args for call in written.call_args_list],
                             [(7, b"\nBARISTA_HEARTBEAT 6000\n"), (8, b"\nBARISTA_HEARTBEAT 11000\n"),
                              (9, b"\nBARISTA_HEARTBEAT 16000\n"), (9, b"\nBARISTA_PORT control 1 1 0 25 12 0\n")])
            self.assertEqual([call.args for call in slept.call_args_list], [(5,)] * 4)
            self.assertEqual([call.args for call in closed.call_args_list], [(7,), (8,), (9,)])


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
        service.StartSessionWithOptions.assert_not_called()

    def test_pair_without_options_uses_the_country_method(self):
        service = Mock()
        control = guest.GuestControl(service, "1-9")
        with patch.object(control, "adapter", return_value={"interface": "wlan0", "usbId": "2357:011e", "ap": True}):
            control.invoke("Pair", {"code": "0123", "country": "US"})
        self.assertEqual(service.method_calls, [call.PairWithCountry("wlan0", "0123", "real", "US", timeout=135)])

    def test_explicit_keyframe_policy_is_forwarded_as_a_boolean(self):
        for enabled in (True, False):
            with self.subTest(enabled=enabled):
                service = Mock()
                control = guest.GuestControl(service, "1-9")
                request = {"country": "JP", "periodicKeyframes": enabled}
                with patch.object(control, "needs_pairing", return_value=False), patch.object(
                        control, "adapter", return_value={"interface": "wlan1", "usbId": "1234:5678", "ap": True}):
                    control.invoke("Start", request)
                    control.invoke("Pair", {**request, "code": "3210"})
                self.assertEqual(service.method_calls, [
                    call.StartSessionWithOptions("wlan1", "real", "JP", enabled, timeout=135),
                    call.PairWithOptions("wlan1", "3210", "real", "JP", enabled, timeout=135),
                ])
                for invocation in service.method_calls:
                    self.assertIs(invocation.args[-1], enabled)

    def test_invalid_keyframe_policy_is_rejected_before_accessing_radio_or_service(self):
        service = Mock()
        control = guest.GuestControl(service, "1-9")
        with patch.object(control, "adapter") as adapter, patch.object(control, "needs_pairing") as needs_pairing:
            for method in ("Start", "Pair"):
                for value in (0, 1, "true", "false", None, [], {}):
                    with self.subTest(method=method, value=value), self.assertRaisesRegex(ValueError, "boolean"):
                        control.invoke(method, {"code": "0123", "periodicKeyframes": value})
            adapter.assert_not_called()
            needs_pairing.assert_not_called()
        self.assertEqual(service.method_calls, [])


class NfcTests(unittest.TestCase):
    def test_scan_and_cancel_reach_the_owned_session(self):
        service = Mock()
        control = guest.GuestControl(service, None)
        with patch.dict(sys.modules, {"dbus": SimpleNamespace(UInt32=int, Boolean=bool)}):
            self.assertEqual(control.invoke("ScanNfc", {"timeoutMs": 15000}), {})
            for bad in (999, 60001, "15000", 1.5, None):
                with self.assertRaisesRegex(ValueError, "Scan timeout"):
                    control.invoke("ScanNfc", {"timeoutMs": bad})
        service.ScanNfc.assert_called_once_with(15000, timeout=15)
        control.invoke("CancelNfc", {})
        service.CancelNfc.assert_called_once_with(timeout=15)

    def test_write_uses_exact_generation_and_images(self):
        service = Mock()
        control = guest.GuestControl(service, None)
        args = {"expectedGeneration": 0xffffffff, "expectedPages": "AB" * 540, "desiredPages": "cd" * 540}
        with patch.dict(sys.modules, {"dbus": SimpleNamespace(UInt32=int)}):
            for key, invalid in (("expectedGeneration", True), ("expectedGeneration", 0x100000000),
                                 ("expectedPages", "ab"), ("desiredPages", "z1" * 540)):
                with self.assertRaises(ValueError):
                    control.invoke("WriteNfc", {**args, key: invalid})
            service.WriteNfc.assert_not_called()
            self.assertEqual(control.invoke("WriteNfc", args), {})
        service.WriteNfc.assert_called_once_with(0xffffffff, "AB" * 540, "cd" * 540, timeout=15)

    def test_status_relays_tag_fields(self):
        service = Mock()
        service.GetStatus.return_value = {"phase": "runtime", "nfcState": "found", "nfcPages": "00" * 540,
                                          "nfcUid": "04aabbccddeeff", "unrelated": "dropped"}
        service.SavedGamePads.return_value = [{"mac": "00:00:00:00:00:01", "name": "Pad"}]
        control = guest.GuestControl(service, None)
        with patch.dict(sys.modules, {"dbus": SimpleNamespace(Boolean=bool)}):
            status = control.invoke("GetStatus", {})
        self.assertEqual(status["nfcState"], "found")
        self.assertEqual(len(status["nfcPages"]), 1080)
        self.assertNotIn("unrelated", status)


if __name__ == "__main__":
    unittest.main()
