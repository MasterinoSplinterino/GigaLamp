"""Freeze a built XIAO ESP32-C3 USB release, without any Wi-Fi credentials."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys


def package(build, destination):
    build, destination = Path(build), Path(destination)
    project = Path(__file__).resolve().parent.parent / "firmware/Lamp_v3"
    firmware = (build / "firmware.bin").read_bytes()
    version = firmware[48:80].split(b"\0", 1)[0].decode("ascii")
    if (len(firmware) < 288 or firmware[0] != 0xE9 or firmware[12:14] != b"\x05\0"
            or firmware[32:36] != b"\x32\x54\xcd\xab"
            or firmware[80:112].split(b"\0", 1)[0] != b"lamp_v3"
            or firmware[23] != 1 or hashlib.sha256(firmware[:-32]).digest() != firmware[-32:]):
        raise ValueError("firmware.bin is not a valid Lamp v3 ESP32-C3 image")
    if not re.fullmatch(r"[1-9][0-9]{0,8}", version) or version != (project / "version.txt").read_text().strip():
        raise ValueError("Version embedded in firmware.bin differs from version.txt; rebuild before packaging")
    offsets = {"bootloader.bin": 0}
    for line in (project / "partitions.csv").read_text().splitlines():
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        name, _, _, offset, *_ = [value.strip() for value in line.split(",")]
        if name in ("otadata", "ota_0"):
            offsets["ota_data_initial.bin" if name == "otadata" else "firmware.bin"] = int(offset, 0)
    offsets["partitions.bin"] = 0x8000
    images = []
    for name, offset in sorted(offsets.items(), key=lambda item: item[1]):
        data = (build / name).read_bytes()
        images.append({"file": name, "offset": offset, "sha256": hashlib.sha256(data).hexdigest()})
    destination.mkdir(parents=True, exist_ok=True)
    for image in images:
        shutil.copyfile(build / image["file"], destination / image["file"])
    manifest = {"chip": "esp32c3", "version": version, "images": images}
    (destination / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


if __name__ == "__main__":
    package(*sys.argv[1:])
