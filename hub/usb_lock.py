"""Share USB ownership between the panel and the onboarding worker."""
import os
from contextlib import contextmanager
from pathlib import Path

import serial


@contextmanager
def port_lock(port):
    directory = Path(os.environ.get("LAMP_HUB_CONFIG", Path.home() / ".config/lamp-v3")) / "usb-locks"
    directory.mkdir(parents=True, exist_ok=True)
    # One lock also covers the port renumbering caused by ESP USB resets.
    with (directory / "operation.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt

            if lock.tell() == 0:
                lock.write(b"\0")
                lock.flush()
            lock.seek(0)
            acquire = lambda: msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            release = lambda: msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            acquire = lambda: fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            release = lambda: fcntl.flock(lock, fcntl.LOCK_UN)
        try:
            acquire()
        except OSError as error:
            raise serial.SerialException(f"USB port {port} is busy with another hub operation") from error
        try:
            yield
        finally:
            release()
