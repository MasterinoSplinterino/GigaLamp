"""Flash outdated native USB ESP32-C3 boards and provision Lamp v3 over USB."""
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
from urllib.error import URLError
from urllib.request import urlopen

import serial
from serial.tools import list_ports

from usb_lock import port_lock


class ReleasePending(Exception):
    pass


def atomic_json(path, value):
    temporary = path.with_suffix(".tmp")
    with temporary.open("w", encoding="utf-8") as output:
        os.chmod(temporary, 0o600)
        json.dump(value, output, ensure_ascii=False)
    temporary.replace(path)


def device_id(port):
    if (port.vid, port.pid) != (0x303A, 0x1001):
        return None
    identity = (port.serial_number or "").replace(":", "").lower()
    return identity if re.fullmatch("[0-9a-f]{12}", identity) else None


def load_settings(directory):
    config = json.loads((directory / "onboarding.json").read_text())
    token = (directory / "hub-token").read_text().strip()
    ssid, password = config.get("ssid"), config.get("password")
    if not isinstance(ssid, str) or not 1 <= len(ssid.encode()) <= 32:
        raise ValueError("Set a valid Wi-Fi SSID in onboarding.json")
    if not isinstance(password, str) or (password and not 8 <= len(password.encode()) <= 63):
        raise ValueError("Set a valid Wi-Fi password in onboarding.json")
    if any(ord(char) < 32 for char in ssid + password) or not re.fullmatch("[a-f0-9]{32}", token):
        raise ValueError("Invalid onboarding settings")
    host = str(ipaddress.IPv4Address(config["host"]))
    port = config.get("port", 8766)
    if type(port) is not int or not 1 <= port <= 65535:
        raise ValueError("Invalid hub port")
    settings = {"ssid": ssid, "password": password, "host": host, "port": port, "token": token}
    command = b"join " + json.dumps(settings, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"
    if len(command) > 511:
        raise ValueError("Onboarding settings exceed the lamp USB command size")
    return settings, command


def load_release(directory):
    manifest = json.loads((directory / "manifest.json").read_text())
    if manifest.get("chip") != "esp32c3" or not re.fullmatch("[1-9][0-9]{0,8}", manifest.get("version", "")):
        raise ValueError("USB release must target ESP32-C3 with a numeric version")
    expected = {"bootloader.bin": 0, "partitions.bin": 0x8000,
                "ota_data_initial.bin": 0xD000, "firmware.bin": 0x10000}
    images = manifest.get("images", [])
    if len(images) != 4 or {image.get("file"): image.get("offset") for image in images} != expected:
        raise ValueError("USB release must contain the complete Lamp v3 OTA flash layout")
    for image in images:
        data = (directory / image["file"]).read_bytes()
        if hashlib.sha256(data).hexdigest() != image["sha256"]:
            raise ValueError("USB release checksum mismatch")
    return manifest


def find_port(identity):
    return next((port.device for port in list_ports.comports() if device_id(port) == identity), None)


def wait_port(identity, timeout=10):
    # esptool resets USB after reading flash; the device may get another tty name.
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        port = find_port(identity)
        if port:
            return port
        time.sleep(0.2)
    raise TimeoutError("ESP USB port did not return after flash inspection")


def send_join(identity, command):
    until = time.monotonic() + 30
    while time.monotonic() < until:
        port = find_port(identity)
        if port:
            try:
                with serial.Serial(port, 115200, timeout=0.2, write_timeout=1, exclusive=True) as lamp:
                    lamp.reset_input_buffer()
                    lamp.write(command)
                    acknowledgement = time.monotonic() + 3
                    while time.monotonic() < acknowledgement:
                        line = lamp.readline().strip()
                        if line == b"Join saved":
                            return
                        if line.startswith(b"Join error"):
                            raise ValueError("Lamp rejected the Wi-Fi settings")
            except serial.SerialException:
                pass
        time.sleep(1)
    raise TimeoutError("Lamp did not acknowledge Wi-Fi settings over USB")


def read_usb_version(identity, timeout=5):
    until = time.monotonic() + timeout
    opened = False
    while time.monotonic() < until:
        port = find_port(identity)
        if port:
            try:
                with serial.Serial(port, 115200, timeout=0.2, write_timeout=1, exclusive=True) as lamp:
                    opened = True
                    lamp.reset_input_buffer()
                    lamp.write(b"\nversion\n")
                    response_until = min(until, time.monotonic() + 1)
                    while time.monotonic() < response_until:
                        match = re.fullmatch(rb"Lamp v3 firmware=([1-9][0-9]{0,8})", lamp.readline().strip())
                        if match:
                            return match[1].decode("ascii")
            except serial.SerialException:
                pass
        time.sleep(0.2)
    if not opened:
        raise TimeoutError("ESP32-C3 USB port is unavailable")
    return None


def hub_lamps(port):
    with urlopen(f"http://127.0.0.1:{port}/api/status", timeout=3) as response:
        return json.load(response)["lamps"]


def ota_in_progress(identity, port):
    try:
        lamps = hub_lamps(port)
    except (OSError, ValueError, KeyError):
        return False
    return any(lamp["id"] == identity and lamp.get("updateState") in ("queued", "transferring")
               for lamp in lamps)


def wait_online(identity, port, version, timeout=100, stable_for=0):
    until = time.monotonic() + timeout
    healthy_since = None
    while time.monotonic() < until:
        try:
            lamps = hub_lamps(port)
            if any(lamp["id"] == identity and lamp.get("online") and lamp.get("applied")
                   and (version is None or lamp.get("firmware") == version)
                   and lamp.get("confirmed") for lamp in lamps):
                if healthy_since is None:
                    healthy_since = time.monotonic()
                if time.monotonic() - healthy_since >= stable_for:
                    return
            else:
                healthy_since = None
        except (URLError, OSError):
            healthy_since = None
        time.sleep(1)
    raise TimeoutError("Lamp did not connect to Wi-Fi and confirm its firmware; check the network and password")


class Worker:
    def __init__(self, directory):
        self.directory = Path(directory)

    def selected_release(self):
        state_file = self.directory / "usb-firmware-release.json"
        try:
            state = json.loads(state_file.read_text())
        except FileNotFoundError:
            if os.environ.get("LAMP_HUB_MANAGED_USB") == "1":
                raise ReleasePending("Ожидаю проверку релиза GitHub") from None
            return self.directory / "usb-firmware", None
        version = state.get("version")
        if version is None:
            raise ReleasePending("Ожидаю проверку релиза GitHub")
        if not isinstance(version, str) or not re.fullmatch(r"[1-9][0-9]{0,8}", version):
            raise ValueError("Invalid USB release version")
        directory = state.get("directory")
        if directory is None:
            raise ReleasePending(f"Ожидаю проверенный USB-пакет v{version}")
        if not isinstance(directory, str) or not re.fullmatch(re.escape(version) + r"-[a-zA-Z0-9]+", directory):
            raise ValueError("Invalid USB release directory")
        return self.directory / "usb-releases" / directory, version

    def status(self, stage, message, **fields):
        atomic_json(self.directory / "onboarding-status.json", {
            "stage": stage, "message": message, "updatedAt": int(time.time() * 1000), **fields})
        print(message, flush=True)

    def prepare(self):
        release_dir, version = self.selected_release()
        settings, command = load_settings(self.directory)
        manifest = load_release(release_dir)
        if version is not None and version != manifest["version"]:
            raise ValueError("USB release does not match the latest known version")
        fingerprint = hashlib.sha256(command + json.dumps(manifest, sort_keys=True).encode()).hexdigest()
        return settings, command, manifest, fingerprint, release_dir, version

    def onboard(self, port, prepared):
        identity = device_id(port)
        settings, command, manifest, fingerprint, release_dir, managed_version = prepared
        history_file = self.directory / "onboarded.json"
        history = json.loads(history_file.read_text()) if history_file.exists() else {}
        fields = {"device": identity}
        with port_lock(port.device):
            self.status("checking", "Проверяю версию прошивки ESP32-C3…", version=manifest["version"], **fields)
            if managed_version and ota_in_progress(identity, settings["port"]):
                raise ReleasePending("Жду завершения обновления лампы по Wi-Fi")
            installed = read_usb_version(identity) if managed_version else None
            if managed_version:
                current = installed is not None and int(installed) >= int(managed_version)
            else:
                # Longer than the hub's 5-second online expiry: a stale entry
                # must not hide a board that was erased or reprogrammed elsewhere.
                try:
                    wait_online(identity, settings["port"], manifest["version"], timeout=12, stable_for=6)
                except TimeoutError:
                    current = False
                else:
                    current = True
            if current and history.get(identity) == fingerprint:
                self.status("ready", "Лампа уже настроена. Ожидаю следующую ESP32-C3 по USB.",
                            version=installed or manifest["version"], **fields)
                return
            if installed:
                fields["version"] = installed
            flashed = not current
            if flashed:
                flash_port = wait_port(identity)
                if self.selected_release() != (release_dir, managed_version):
                    raise ReleasePending("Ожидаю актуальный USB-пакет")
                fields["version"] = manifest["version"]
                self.status("flashing", f"Записываю Lamp v3 версии {manifest['version']} поверх существующей прошивки…", **fields)
                arguments = [sys.executable, "-m", "esptool", "--chip", "esp32c3", "--port", flash_port,
                             "--baud", "460800", "--before", "default_reset", "--after", "hard_reset", "write_flash",
                             "--flash_size", "4MB"]
                for image in sorted(manifest["images"], key=lambda image: image["offset"]):
                    arguments += [hex(image["offset"]), str(release_dir / image["file"])]
                result = subprocess.run(arguments, capture_output=True, text=True, timeout=180)
                if result.returncode:
                    print((result.stdout + result.stderr)[-3000:], flush=True)
                    raise RuntimeError("USB flashing failed; check the cable and ESP32-C3 boot mode")
                if managed_version and read_usb_version(identity, timeout=20) != managed_version:
                    raise RuntimeError(f"Лампа не подтвердила запуск прошивки v{managed_version} по USB")
                installed = manifest["version"]
            self.status("wifi", "Передаю настройки Wi-Fi без перезаписи существующей прошивки…" if not flashed
                        else "Прошивка записана. Передаю настройки Wi-Fi…", **fields)
            send_join(identity, command)
            self.status("connecting", "Настройки сохранены. Жду подключения лампы к хабу…", **fields)
            try:
                wait_online(identity, settings["port"], installed or manifest["version"])
            except TimeoutError:
                if not managed_version:
                    raise
                self.status("flashed" if flashed else "wifi-offline",
                            f"Прошивка v{installed} подтверждена по USB. Лампа ещё не подключилась по Wi-Fi.",
                            device=identity, version=installed)
                return
            history[identity] = fingerprint
            atomic_json(history_file, history)
            self.status("ready", "Лампа прошита и подключена к хабу. Можно подключать следующую." if flashed
                        else "Лампа подключена к хабу. Последняя прошивка уже установлена.", **fields)

    def run(self):
        attempted = {}
        last_error = None
        self.status("waiting", "Подключите ESP32-C3 к USB хаба для прошивки и настройки Wi-Fi.")
        while True:
            try:
                prepared = self.prepare()
            except ReleasePending as pending:
                if str(pending) != last_error:
                    self.status("waiting", str(pending))
                    last_error = str(pending)
                time.sleep(2)
                continue
            except (OSError, ValueError, KeyError) as error:
                message = "Автонастройка не готова: " + str(error)
                if message != last_error:
                    self.status("error", message)
                    last_error = message
                time.sleep(5)
                continue
            last_error = None
            devices = {device_id(port): port for port in list_ports.comports() if device_id(port)}
            attempted = {key: value for key, value in attempted.items() if key in devices}
            for identity, port in devices.items():
                if attempted.get(identity) == prepared[3]:
                    continue
                attempted[identity] = prepared[3]
                try:
                    self.onboard(port, prepared)
                except ReleasePending as pending:
                    attempted.pop(identity, None)
                    self.status("waiting", str(pending), device=identity)
                except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
                    self.status("error", "Ошибка настройки: " + str(error) + ". Переподключите плату по USB.", device=identity)
            time.sleep(2)


if __name__ == "__main__":
    Worker(os.environ.get("LAMP_HUB_CONFIG", "/var/lib/lamp-v3")).run()
