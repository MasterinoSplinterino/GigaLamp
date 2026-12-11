import hashlib
import io
import json
from contextlib import nullcontext
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import onboard


class OnboardingTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.release = self.directory / "usb-firmware"
        self.release.mkdir()
        (self.directory / "hub-token").write_text("a" * 32)
        self.config = {"ssid": "Test Wi-Fi", "password": "test-pass", "host": "192.168.4.3", "port": 8766}
        (self.directory / "onboarding.json").write_text(json.dumps(self.config))
        images = []
        for file, offset in (("bootloader.bin", 0), ("partitions.bin", 0x8000),
                             ("ota_data_initial.bin", 0xD000), ("firmware.bin", 0x10000)):
            data = file.encode()
            (self.release / file).write_bytes(data)
            images.append({"file": file, "offset": offset, "sha256": hashlib.sha256(data).hexdigest()})
        (self.release / "manifest.json").write_text(json.dumps({"chip": "esp32c3", "version": "2", "images": images}))
        self.worker = onboard.Worker(self.directory)
        self.port = SimpleNamespace(vid=0x303A, pid=0x1001, serial_number="1C:DB:D4:EF:6D:40", device="/dev/ttyACM0")
        waiter = patch("onboard.wait_port", return_value=self.port.device)
        waiter.start()
        self.addCleanup(waiter.stop)

    def test_only_native_espressif_devices_with_mac_identity_are_accepted(self):
        self.assertEqual(onboard.device_id(self.port), "1cdbd4ef6d40")
        self.port.vid = 0x1234
        self.assertIsNone(onboard.device_id(self.port))
        self.port.vid, self.port.serial_number = 0x303A, "not-a-mac"
        self.assertIsNone(onboard.device_id(self.port))

    def test_corrupted_or_incomplete_firmware_is_rejected_before_usb_access(self):
        (self.release / "firmware.bin").write_bytes(b"corrupt")
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.worker.prepare()
        manifest_file = self.release / "manifest.json"
        manifest = json.loads(manifest_file.read_text())
        manifest["images"].pop()
        manifest_file.write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, "complete"):
            self.worker.prepare()

    def test_wifi_settings_are_bounded_and_not_in_public_status(self):
        settings, command = onboard.load_settings(self.directory)
        self.assertTrue(command.startswith(b"join {"))
        self.assertEqual(json.loads(command[5:])["password"], self.config["password"])
        self.assertEqual(settings["token"], "a" * 32)
        self.worker.status("wifi", "Sending Wi-Fi settings")
        public = (self.directory / "onboarding-status.json").read_text()
        self.assertNotIn(self.config["password"], public)
        self.assertNotIn("a" * 32, public)
        self.config["ssid"] = "я" * 17
        (self.directory / "onboarding.json").write_text(json.dumps(self.config))
        with self.assertRaisesRegex(ValueError, "SSID"):
            onboard.load_settings(self.directory)

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run", return_value=SimpleNamespace(returncode=0))
    @patch("onboard.send_join")
    @patch("onboard.wait_online")
    @patch("onboard.probe_lamp", return_value=False)
    @patch("onboard.flash_is_empty", return_value=True)
    def test_success_requires_confirmed_online_lamp_and_complete_flash(self, empty, probe, online, join, run, lock):
        prepared = self.worker.prepare()
        self.worker.onboard(self.port, prepared)
        arguments = run.call_args.args[0]
        self.assertEqual(arguments[arguments.index("--chip") + 1], "esp32c3")
        self.assertNotIn("--force", arguments)
        for offset in ("0x0", "0x8000", "0xd000", "0x10000"):
            self.assertIn(offset, arguments)
        join.assert_called_once_with("1cdbd4ef6d40", prepared[1])
        online.assert_called_once_with("1cdbd4ef6d40", 8766, "2")
        self.assertEqual(json.loads((self.directory / "onboarded.json").read_text())["1cdbd4ef6d40"], prepared[3])
        self.worker.onboard(self.port, prepared)
        self.assertEqual(run.call_count, 1, "A configured board must not be reflashed after service restart")

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run", return_value=SimpleNamespace(returncode=0))
    @patch("onboard.send_join")
    @patch("onboard.wait_online", side_effect=TimeoutError("Wi-Fi unavailable"))
    @patch("onboard.probe_lamp", return_value=False)
    @patch("onboard.flash_is_empty", return_value=True)
    def test_no_success_record_when_wifi_confirmation_fails(self, empty, probe, online, join, run, lock):
        with self.assertRaises(TimeoutError):
            self.worker.onboard(self.port, self.worker.prepare())
        self.assertFalse((self.directory / "onboarded.json").exists())

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run")
    @patch("onboard.send_join")
    @patch("onboard.probe_lamp", return_value=False)
    @patch("onboard.flash_is_empty", return_value=False)
    def test_other_firmware_is_preserved(self, empty, probe, join, run, lock):
        self.worker.onboard(self.port, self.worker.prepare())
        run.assert_not_called()
        join.assert_not_called()
        self.assertEqual(json.loads((self.directory / "onboarding-status.json").read_text())["stage"], "skipped")
        self.assertFalse((self.directory / "onboarded.json").exists())

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run")
    @patch("onboard.send_join")
    @patch("onboard.wait_online")
    @patch("onboard.probe_lamp", return_value=True)
    @patch("onboard.flash_is_empty")
    def test_existing_lamp_gets_wifi_without_firmware_update(self, empty, probe, online, join, run, lock):
        self.worker.onboard(self.port, self.worker.prepare())
        empty.assert_not_called()
        run.assert_not_called()
        join.assert_called_once()
        online.assert_called_once_with("1cdbd4ef6d40", 8766, None)

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run")
    @patch("onboard.probe_lamp", return_value=False)
    @patch("onboard.flash_is_empty", side_effect=RuntimeError("Read failed"))
    def test_unreadable_flash_is_never_treated_as_empty(self, empty, probe, run, lock):
        with self.assertRaisesRegex(RuntimeError, "Read failed"):
            self.worker.onboard(self.port, self.worker.prepare())
        run.assert_not_called()

    def test_empty_check_compares_entire_flash_with_erased_image(self):
        def verify(arguments, **kwargs):
            if "verify_flash" in arguments:
                self.assertEqual(arguments[-2], "0")
                self.assertEqual(Path(arguments[-1]).read_bytes(), b"\xff" * onboard.FLASH_SIZE)
                self.assertIn("--diff", arguments)
            else:
                self.assertEqual(arguments[-1], "chip_id")
            self.assertNotIn("write_flash", arguments)
            return SimpleNamespace(returncode=0, stdout="", stderr="")

        with patch("onboard.subprocess.run", side_effect=verify):
            self.assertTrue(onboard.flash_is_empty(self.port.device))

        def nonempty(arguments, **kwargs):
            return SimpleNamespace(returncode=2, stdout="-- verify FAILED (digest mismatch)", stderr="") \
                if "verify_flash" in arguments else SimpleNamespace(returncode=0)

        with patch("onboard.subprocess.run", side_effect=nonempty):
            self.assertFalse(onboard.flash_is_empty(self.port.device))

    def test_failed_or_timed_out_verification_never_allows_writing_and_resets_board(self):
        def failed_verify(arguments, **kwargs):
            return SimpleNamespace(returncode=2, stdout="USB error", stderr="") \
                if "verify_flash" in arguments else SimpleNamespace(returncode=0)

        with patch("onboard.subprocess.run", side_effect=failed_verify):
            with self.assertRaisesRegex(RuntimeError, "Cannot verify empty flash"):
                onboard.flash_is_empty(self.port.device)
        with patch("onboard.subprocess.run", side_effect=[onboard.subprocess.TimeoutExpired('verify_flash', 45),
                                                         SimpleNamespace(returncode=0)]) as run:
            with self.assertRaisesRegex(RuntimeError, "Cannot verify empty flash"):
                onboard.flash_is_empty(self.port.device)
            self.assertEqual(run.call_args.args[0][-1], "chip_id")
            for call in run.call_args_list:
                self.assertNotIn("write_flash", call.args[0])

    def test_new_credentials_change_the_onboarding_fingerprint(self):
        before = self.worker.prepare()[3]
        self.config["password"] = "new-password"
        (self.directory / "onboarding.json").write_text(json.dumps(self.config))
        self.assertNotEqual(before, self.worker.prepare()[3])

    def test_stale_online_entry_is_not_accepted_as_a_working_lamp(self):
        elapsed = 0

        def sleep(seconds):
            nonlocal elapsed
            elapsed += seconds

        def status(*args, **kwargs):
            lamp = {"id": "1cdbd4ef6d40", "online": True, "applied": True,
                    "firmware": "2", "confirmed": True}
            # The hub retains a disconnected lamp for five seconds.
            return io.StringIO(json.dumps({"lamps": [lamp] if elapsed < 5 else []}))

        with patch("onboard.time.monotonic", side_effect=lambda: elapsed), \
             patch("onboard.time.sleep", side_effect=sleep), \
             patch("onboard.urlopen", side_effect=status):
            with self.assertRaises(TimeoutError):
                onboard.wait_online("1cdbd4ef6d40", 8766, "2", timeout=8, stable_for=6)


if __name__ == "__main__":
    unittest.main()
