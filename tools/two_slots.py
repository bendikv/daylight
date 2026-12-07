#!/usr/bin/env python3
"""Move a CoreS3 from the one-copy flash layout to the two-copy layout, once.

Daylight 0.9 keeps two copies of its firmware so that an update can be tried
and taken back (main/update.h). Devices installed before that have one 4 MB
copy at 0x10000 and the notes partition at 0x410000. This tool makes room for
the second copy by moving the notes partition, unchanged, to 0x500000.

It reads the whole flash into a backup file first and stops if anything about
the device is not what it expects. Settings (NVS) are not touched. If it is
interrupted, write the backup file back with:

    esptool --chip esp32s3 --port PORT --before usb-reset write-flash 0 BACKUP

Usage: two_slots.py --port PORT --build DIR [--backup FILE] [--use-backup]
DIR holds bootloader.bin, partitions.bin and firmware.bin of the new build.
"""
import argparse
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

FLASH = 0x1000000
TABLE = 0x8000
OLD_NOTES, NEW_NOTES, NOTES_SIZE = 0x410000, 0x500000, 0xB00000
OTADATA, OTADATA_SIZE = 0x4F0000, 0x2000
SLOT = 0x270000


def partitions(table: bytes):
    """The entries of a partition table image: (label, type, subtype, offset, size)."""
    found = []
    for at in range(0, 0xC00, 32):
        entry = table[at:at + 32]
        if entry[:2] != b"\xaa\x50":
            break
        kind, subtype, offset, size = struct.unpack_from("<BBII", entry, 2)
        found.append((entry[12:28].rstrip(b"\0").decode("ascii", "replace"), kind, subtype, offset, size))
    return found


def esptool(port, *words):
    command = ["esptool", "--chip", "esp32s3", "--port", port, "--before", "usb-reset", *words]
    print("+", " ".join(command), flush=True)
    subprocess.run(command, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", required=True)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--backup", type=Path, default=Path("daylight-flash-backup.bin"))
    parser.add_argument("--use-backup", action="store_true", help="The backup file already holds this device's flash: do not read it again")
    args = parser.parse_args()

    images = {name: (args.build / name).read_bytes() for name in ("bootloader.bin", "partitions.bin", "firmware.bin")}
    new = {label: (offset, size) for label, _, _, offset, size in partitions(images["partitions.bin"])}
    wanted = {"ota_0": (0x10000, SLOT), "ota_1": (0x10000 + SLOT, SLOT), "otadata": (OTADATA, OTADATA_SIZE), "notes": (NEW_NOTES, NOTES_SIZE)}
    for label, place in wanted.items():
        if new.get(label) != place:
            sys.exit(f"The new build's partition table is not the two-copy layout ({label}).")
    if len(images["firmware.bin"]) > SLOT or images["firmware.bin"][0] != 0xE9:
        sys.exit("The new firmware does not fit a copy's room, or is not firmware.")

    if not args.use_backup:
        if args.backup.exists():
            sys.exit(f"{args.backup} exists. Move it away, or pass --use-backup if it is this device's flash.")
        esptool(args.port, "read-flash", "0", hex(FLASH), str(args.backup))
    backup = args.backup.read_bytes()
    if len(backup) != FLASH:
        sys.exit("The backup is not a whole 16 MB flash.")
    print(f"Backup: {args.backup} sha256={hashlib.sha256(backup).hexdigest()}")
    old = {label: (offset, size) for label, _, _, offset, size in partitions(backup[TABLE:TABLE + 0xC00])}
    if old.get("notes") == (NEW_NOTES, NOTES_SIZE) and "ota_0" in old:
        sys.exit("This device already has the two-copy layout. Nothing to do.")
    if old.get("notes") != (OLD_NOTES, NOTES_SIZE) or old.get("daylight") != (0x10000, 0x400000):
        sys.exit("This device does not have the one-copy Daylight layout. Nothing was changed.")

    work = args.backup.with_suffix(".notes.bin")
    work.write_bytes(backup[OLD_NOTES:OLD_NOTES + NOTES_SIZE])
    blank = args.backup.with_suffix(".otadata.bin")
    blank.write_bytes(b"\xff" * OTADATA_SIZE)
    # One command: the table, the boot loader, the firmware, a blank choice of
    # copy (the first one starts) and the notes in their new place.
    esptool(args.port, "write-flash", "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "16MB",
            "0x0", str(args.build / "bootloader.bin"), hex(TABLE), str(args.build / "partitions.bin"),
            "0x10000", str(args.build / "firmware.bin"), hex(OTADATA), str(blank), hex(NEW_NOTES), str(work))
    work.unlink()
    blank.unlink()
    print("Done. Keep the backup until the notes have been seen on the device.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
