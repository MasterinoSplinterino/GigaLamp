"""One USB transaction, releasing the port between requests and during disconnects."""
import json
import re
import sys
import time
from contextlib import contextmanager

import serial
from serial.tools import list_ports
from usb_lock import port_lock


@contextmanager
def open_lamp(port=None):
    if not port:
        ports = [p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x303A, 0x1001)]
        if len(ports) != 1:
            raise serial.SerialException("Select one ESP USB port")
        port = ports[0]
    with port_lock(port):
        with serial.Serial(port, 115200, timeout=0.15, write_timeout=0.5, exclusive=True) as lamp:
            yield lamp


def read_frame(command, port):
    with open_lamp(port) as lamp:
        lamp.reset_input_buffer()
        expected = b"OK " + command.encode("ascii")
        acknowledged = command == "frame"
        if not acknowledged:
            lamp.write(command.encode("ascii") + b"\n")
        lamp.write(b"frame\n")
        deadline = time.monotonic() + 1.5
        while time.monotonic() < deadline:
            line = lamp.read_until(b"\n", 2048).strip()
            if line == expected:
                acknowledged = True
            elif line.startswith(b"Change ") and line.endswith(b"from the hub"):
                return 3
            elif line == b"Unknown command":
                return 4
            elif acknowledged and line.startswith(b'{"effect":'):
                data = json.loads(line)
                side = data.get("matrix")
                pixels = data.get("pixels", "")
                if side in (8, 16) and len(pixels) == side * side * 6 and re.fullmatch("[0-9a-f]+", pixels):
                    print(json.dumps({key: data[key] for key in ("effect", "matrix", "remainingMs", "brightness", "palette", "pixels") if key in data}))
                    return 0
    return 1


if __name__ == "__main__":
    try:
        sys.exit(read_frame(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None))
    except (OSError, ValueError):
        sys.exit(1)
