import sys
import time

from lamp_usb import open_lamp


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else None
    command = b"join " + sys.stdin.buffer.read(512) + b"\n"
    with open_lamp(port) as lamp:
        lamp.reset_input_buffer()
        lamp.write(command)
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            if lamp.readline().strip() == b"Join saved":
                return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
