import os
import tempfile
import unittest
from unittest.mock import patch

import serial
from usb_lock import port_lock


class UsbLockTests(unittest.TestCase):
    def test_competing_operation_is_rejected_and_port_is_released(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, LAMP_HUB_CONFIG=directory):
            with port_lock("/dev/ttyACM0"):
                with self.assertRaises(serial.SerialException):
                    with port_lock("/dev/ttyACM0"):
                        self.fail("The worker and panel acquired the same USB port")
            with port_lock("/dev/ttyACM0"):
                pass


if __name__ == "__main__":
    unittest.main()
