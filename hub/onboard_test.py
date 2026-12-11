import hashlib
import io
import json
from contextlib import nullcontext
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import call, patch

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
    @patch("onboard.wait_online", side_effect=[TimeoutError("Offline"), None, None])
    def test_success_requires_confirmed_online_lamp_and_complete_flash(self, online, join, run, lock):
        prepared = self.worker.prepare()
        self.worker.onboard(self.port, prepared)
        arguments = run.call_args.args[0]
        self.assertEqual(arguments[arguments.index("--chip") + 1], "esp32c3")
        self.assertNotIn("--force", arguments)
        for offset in ("0x0", "0x8000", "0xd000", "0x10000"):
            self.assertIn(offset, arguments)
        join.assert_called_once_with("1cdbd4ef6d40", prepared[1])
        online.assert_has_calls([
            call("1cdbd4ef6d40", 8766, "2", timeout=12, stable_for=6),
            call("1cdbd4ef6d40", 8766, "2"),
        ])
        self.assertEqual(json.loads((self.directory / "onboarded.json").read_text())["1cdbd4ef6d40"], prepared[3])
        self.worker.onboard(self.port, prepared)
        self.assertEqual(run.call_count, 1, "A configured board must not be reflashed after service restart")

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run", return_value=SimpleNamespace(returncode=0))
    @patch("onboard.send_join")
    @patch("onboard.wait_online", side_effect=TimeoutError("Wi-Fi unavailable"))
    def test_no_success_record_when_wifi_confirmation_fails(self, online, join, run, lock):
        with self.assertRaises(TimeoutError):
            self.worker.onboard(self.port, self.worker.prepare())
        self.assertFalse((self.directory / "onboarded.json").exists())

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.subprocess.run")
    @patch("onboard.send_join")
    @patch("onboard.wait_online")
    def test_latest_lamp_gets_wifi_without_firmware_update(self, online, join, run, lock):
        self.worker.onboard(self.port, self.worker.prepare())
        run.assert_not_called()
        join.assert_called_once()
        self.assertEqual(online.call_args_list, [
            call("1cdbd4ef6d40", 8766, "2", timeout=12, stable_for=6),
            call("1cdbd4ef6d40", 8766, "2"),
        ])

    def test_new_credentials_change_the_onboarding_fingerprint(self):
        before = self.worker.prepare()[3]
        self.config["password"] = "new-password"
        (self.directory / "onboarding.json").write_text(json.dumps(self.config))
        self.assertNotEqual(before, self.worker.prepare()[3])

    def select_github_release(self):
        state = self.directory / "usb-firmware-release.json"
        state.write_text(json.dumps({"version": "2", "directory": None}))
        with self.assertRaises(onboard.ReleasePending):
            self.worker.prepare()
        package = self.directory / "usb-releases" / "2-abcdef"
        package.parent.mkdir()
        self.release.rename(package)
        state.write_text(json.dumps({"version": "2", "directory": package.name}))
        return package

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.read_usb_version", side_effect=["1", "2"])
    @patch("onboard.ota_in_progress", return_value=False)
    @patch("onboard.subprocess.run", return_value=SimpleNamespace(returncode=0))
    @patch("onboard.send_join")
    @patch("onboard.wait_online", side_effect=TimeoutError("Wi-Fi unavailable"))
    def test_managed_release_flashes_and_confirms_over_usb_without_wifi(self, online, join, run, ota, usb, lock):
        package = self.select_github_release()
        self.worker.onboard(self.port, self.worker.prepare())
        self.assertIn(str(package / "firmware.bin"), run.call_args.args[0])
        self.assertEqual(usb.call_count, 2)
        status = json.loads((self.directory / "onboarding-status.json").read_text())
        self.assertEqual((status["stage"], status["version"]), ("flashed", "2"))

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.read_usb_version", return_value="3")
    @patch("onboard.ota_in_progress", return_value=False)
    @patch("onboard.subprocess.run")
    @patch("onboard.send_join")
    @patch("onboard.wait_online", side_effect=TimeoutError("Wi-Fi unavailable"))
    def test_managed_release_does_not_downgrade_newer_offline_board(self, online, join, run, ota, usb, lock):
        self.select_github_release()
        self.worker.onboard(self.port, self.worker.prepare())
        run.assert_not_called()
        status = json.loads((self.directory / "onboarding-status.json").read_text())
        self.assertEqual(status["version"], "3")

    @patch("onboard.port_lock", side_effect=lambda _: nullcontext())
    @patch("onboard.ota_in_progress", return_value=True)
    @patch("onboard.read_usb_version")
    def test_managed_release_waits_for_an_active_ota(self, usb, ota, lock):
        self.select_github_release()
        with self.assertRaises(onboard.ReleasePending):
            self.worker.onboard(self.port, self.worker.prepare())
        usb.assert_not_called()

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
