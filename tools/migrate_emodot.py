#!/usr/bin/env python3
"""One-time USB conversion of Daylight's 1.8.8 EMO-Dot layout.
A check (the default) writes a verified private backup to the computer only.
Pass --install to stage and verify the new slot, then select the new table.
Requires esptool 5, OpenSSL and a signed EMO-Dot release directory.
"""
import argparse
import csv
import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile
import time
import zlib

import release

SECTOR, FLASH = 0x1000, 0x1000000
TABLE, FIRST, DATA, SECOND = 0x8000, 0x370000, 0x611000, 0x620000
BOARD = release.ROOT / "boards/emodot"
# Only this known stock loader was checked for NEW / PENDING_VERIFY rollback.
LOADER_SHA = "d7bcd944d7119e1a60b1dae07d14aa6ffeebecdaa367cdf6ed091fdb10e72d2a"
TABLE_SHA = {"legacy.csv": "e9e25f9f539caade68e7c7ed40a19b74db5c489126b1dd79ed18d6ec0d500857",
             "partitions.csv": "44ca0fb569b69fccb4b4149e41f9504ddbe0149353c94beb2058a50f42c4fe82"}


class MigrationError(Exception):
    pass


def require(ok, message):
    if not ok:
        raise MigrationError(message)


def partition_table(filename):
    """Byte-for-byte IDF tables with their MD5 record and erased padding."""
    subtypes = {"nvs": 2, "phy": 1, "factory": 0, "fat": 0x81, "ota": 0, "ota_0": 16, "ota_1": 17}
    table = bytearray()
    for row in csv.reader((BOARD / filename).read_text().splitlines()):
        if not row or row[0].startswith("#"):
            continue
        name, kind, subtype, offset, size = (s.strip() for s in row)
        table += struct.pack("<HBBII16sI", 0x50AA, {"app": 0, "data": 1}[kind], subtypes[subtype],
                             int(offset, 0), int(size, 0), name.encode("ascii"), 0)
    table += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(table).digest()
    table = bytes(table).ljust(0xc00, b"\xff")
    require(hashlib.sha256(table).hexdigest() == TABLE_SHA[filename], "Unrecognized partition definition.")
    return table.ljust(SECTOR, b"\xff")


def selection(seq, state):
    # esp_ota_select_entry_t. The CRC covers only the sequence number.
    crc = zlib.crc32(struct.pack("<I", seq), 0xffffffff)
    return struct.pack("<I20sII", seq, b"\xff" * 20, state, crc).ljust(SECTOR, b"\xff")


def check_app(image, *, installed=False):
    require(len(image) >= 65536 and image[0] == 0xe9 and 1 <= image[1] <= 16 and
            image[12:14] == b"\x09\x00" and image[23] == 1 and image[32:36] == b"\x32\x54\xcd\xab" and
            image[80:112].split(b"\0")[0] == b"daylight_emodot", "Expected a Daylight EMO-Dot S3 application.")
    pos = 24
    for _ in range(image[1]):
        require(pos + 8 <= len(image), "Truncated app segment.")
        pos += 8 + struct.unpack_from("<I", image, pos + 4)[0]
    # The last byte of the padded 16-byte block is the ESP checksum.
    pos = (pos + 16) & ~15
    require(pos + 32 <= len(image) and hashlib.sha256(image[:pos]).digest() == image[pos:pos+32],
            "The application digest does not match.")
    if not installed:
        require(pos + 32 == len(image) <= release.EMO_MOST, "Unexpected app length or slot overflow.")


def plan(flash, image):
    require(len(flash) == FLASH, "Expected a complete 16 MiB flash backup.")
    require(hashlib.sha256(flash[:TABLE]).hexdigest() == LOADER_SHA, "Unrecognized bootloader. Leave this unit unchanged.")
    require(flash[TABLE:TABLE+SECTOR] == partition_table("legacy.csv"),
            "Expected single-slot Daylight. Do not run migration on a factory or dual-slot cat.")
    check_app(flash[SECOND:0x920000], installed=True)
    check_app(image)
    # Slot 1 remains the previous, confirmed Daylight. On its first boot
    # slot 0 has a single trial before the loader falls back to slot 1.
    metadata = selection(3, 0) + selection(2, 2)
    for address, size, part in ((FIRST, release.EMO_MOST, image), (DATA, len(metadata), metadata)):
        old = flash[address:address+size]
        require(old == b"\xff" * size or old == part.ljust(size, b"\xff"),
                f"Occupied flash at 0x{address:x}. No writes allowed.")
    return [(FIRST, image), (DATA, metadata), (TABLE, partition_table("partitions.csv"))]


def save_backup(flash, directory):
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=directory, prefix="emodot-before-ota-", suffix=".bin", delete=False) as f:
        f.write(flash)
        f.flush()
        os.fsync(f.fileno())
    path = Path(f.name)
    require(path.read_bytes() == flash, "Could not verify the backup on disk.")
    return path


def migrate(link, folder, backups, install=False):
    image, _, fields = release.emodot_pair(folder, release.header_key())
    check_app(image)
    print("Reading all 16 MiB for backup. Keep USB connected.", flush=True)
    flash = link.read(0, FLASH)
    require(len(flash) == FLASH and link.digest(0, FLASH) == hashlib.md5(flash).hexdigest(),
            "The backup did not match a second on-device digest. No data written.")
    writes = plan(flash, image)
    saved = save_backup(flash, backups)
    print(f"Verified private backup: {saved}", flush=True)
    print(f"Verified layout and signed EMO-Dot app {fields['build']}.", flush=True)
    if not install:
        print("Check only. No device writes.")
        return
    for address, payload in writes:
        print(f"Writing and checking 0x{address:x} ({len(payload)} bytes)", flush=True)
        link.write(address, payload)
        require(link.digest(address, len(payload)) == hashlib.md5(payload).hexdigest(),
                f"Readback failed at 0x{address:x}. Keep the verified backup.")
    print("New table verified. Keep power connected during the 30-second trial.", flush=True)
    return fields["build"]


class Device:
    def __init__(self, chip):
        import esptool
        self.api = esptool
        self.chip = chip
        self.activating = False

    def connect(self):
        chip = self.chip
        require(chip.CHIP_NAME == "ESP32-S3" and not chip.secure_download_mode and
                not chip.get_flash_encryption_enabled() and not chip.get_secure_boot_enabled(),
                "Unsupported chip or flash configuration.")
        self.chip = chip.run_stub()
        # Never automatically reconnect to an unverified USB device.
        self.chip.WRITE_FLASH_ATTEMPTS = 1
        self.api.attach_flash(self.chip)
        require(self.api.detect_flash_size(self.chip) == "16MB", "Expected 16 MiB flash.")

    def read(self, address, size):
        return self.api.read_flash(self.chip, address, size, no_progress=True)

    def digest(self, address, size):
        return self.chip.flash_md5sum(address, size)

    def write(self, address, payload):
        self.activating = address == TABLE
        self.api.write_flash(self.chip, [(address, payload)], no_progress=True)


def confirm(port, build):
    """Check the exact new image without resetting the native USB bridge."""
    import daylightctl
    import serial
    until = time.monotonic() + 75
    while time.monotonic() < until:
        time.sleep(2)
        try:
            cable = serial.Serial(port=None, baudrate=115200, timeout=0.15, write_timeout=3)
            cable.dtr, cable.rts, cable.port = True, False, port
            with cable:
                while time.monotonic() < until:
                    status = next(daylightctl.request(cable, "update")).split()
                    if status and status[0] == "UPDATE":
                        require("board=emodot" in status and "running=ota_0" in status and "build="+build in status,
                                "The expected new build did not boot. Check for rollback and keep the backup.")
                        if "state=confirmed" in status:
                            print(f"EMO-Dot {build} confirmed on ota_0.")
                            return
                    time.sleep(2)
        except (OSError, daylightctl.DeviceError):
            continue
    raise MigrationError("USB verification timed out. Keep power on and use daylightctl update to check the running build.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port", required=True, help="one attached EMO-Dot USB port")
    p.add_argument("--backups", type=Path, default=release.ROOT / "backups")
    p.add_argument("--install", action="store_true", help="activate dual-slot firmware after backup and checks")
    p.add_argument("folder", type=Path, help="folder containing daylight-emodot.bin and daylight-update.txt")
    args = p.parse_args()
    try:
        # Reject incomplete downloads before resetting a working device.
        check_app(release.emodot_pair(args.folder, release.header_key())[0])
        import esptool
        require(esptool.__version__.split(".")[0] == "5", "Use esptool 5.")
        with esptool.detect_chip(port=args.port, baud=115200) as chip:
            link = Device(chip)
            try:
                link.connect()
                build = migrate(link, args.folder, args.backups, args.install)
            except BaseException:
                if link.activating:
                    print("Table verification incomplete. Keep USB connected for recovery from the saved backup.", file=sys.stderr)
                else:
                    try:
                        esptool.reset_chip(link.chip)
                    except (OSError, RuntimeError):
                        print("No table change. Power cycle to restore the previous firmware.", file=sys.stderr)
                raise
            esptool.reset_chip(link.chip)
        if build:
            confirm(args.port, build)
    except (MigrationError, release.ReleaseError, RuntimeError, ValueError, OSError, ImportError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
