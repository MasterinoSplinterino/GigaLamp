import json
import unittest

from ble_protocol import compact_status, parse_command


class BleProtocolTest(unittest.TestCase):
    def test_accepts_command_with_hub_token(self):
        data = json.dumps({"token": "a" * 32, "command": "timer 75"}).encode()
        self.assertEqual(parse_command(data, "a" * 32), "timer 75")

    def test_rejects_wrong_token_and_malformed_messages(self):
        expected = "a" * 32
        self.assertIsNone(parse_command(b"not-json", expected))
        self.assertIsNone(parse_command(json.dumps({"token": "b" * 32, "command": "off"}).encode(), expected))
        self.assertIsNone(parse_command(json.dumps({"token": expected, "command": ""}).encode(), expected))
        self.assertIsNone(parse_command(b"x" * 513, expected))

    def test_compacts_ten_lamps_for_a_ble_notification(self):
        status = {
            "online": 10,
            "total": 10,
            "applied": 8,
            "effect": "gradient",
            "remainingMs": 300000,
            "brightness": 255,
            "lamps": [{"slot": slot, "online": True, "applied": slot <= 8, "finding": slot == 3} for slot in range(1, 11)],
        }
        compact = compact_status(status)
        self.assertEqual(compact["l"][2], [3, 7])
        self.assertEqual(compact["l"][9], [10, 1])
        self.assertLessEqual(len(json.dumps(compact, separators=(",", ":")).encode()), 240)


if __name__ == "__main__":
    unittest.main()
