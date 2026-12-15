"""Exercise the USB migration offline with mock flash and a temporary signing key."""
from contextlib import redirect_stdout
import hashlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import migrate_emodot as m


def app(build):
    data = bytearray(65536)
    data[:2] = b"\xe9\x01"
    data[12:14] = b"\x09\x00"
    data[23] = 1
    struct.pack_into("<II", data, 28, len(data) - 32 - 16 - 32, 0xabcd5432)
    data[48:53] = b"0.9.0"
    data[80:112] = b"daylight_emodot".ljust(32, b"\0")
    data[176:180] = bytes.fromhex(build)
    data[-32:] = hashlib.sha256(data[:-32]).digest()
    return bytes(data)


class Memory:
    def __init__(self):
        self.data = bytearray(b"\xff") * m.FLASH
        self.data[m.TABLE:m.TABLE + m.SECTOR] = m.partition_table("legacy.csv")
        old = app("aabbccdd")
        self.data[m.SECOND:m.SECOND + len(old)] = old
        self.data[0x600000] = 42
        self.data[0x920000] = 23
        self.writes = []
        self.fail_at = None

    def read(self, address, size):
        return bytes(self.data[address:address + size])

    def digest(self, address, size):
        return "bad" if self.fail_at == address else hashlib.md5(self.read(address, size)).hexdigest()

    def write(self, address, payload):
        self.writes.append(address)
        self.data[address:address + len(payload)] = payload


class Migration(unittest.TestCase):
    def setUp(self):
        self.link = Memory()
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.folder = root / "release"
        self.backups = root / "private"
        key = root / "test.pem"
        m.release.new_key(key)
        self.new = app("01020304")
        image = root / "app"
        image.write_bytes(self.new)
        for p in (patch.object(m, "LOADER_SHA", hashlib.sha256(self.link.data[:m.TABLE]).hexdigest()),
                  patch.object(m.release, "header_key", return_value=m.release.public_point(key))):
            p.start()
            self.addCleanup(p.stop)
        m.release.make(image, self.folder, key, emodot=True)

    def run_migration(self, install=True):
        with redirect_stdout(io.StringIO()):
            return m.migrate(self.link, self.folder, self.backups, install)

    def test_dry_run_private_verified_backup(self):
        self.assertIsNone(self.run_migration(False))
        self.assertEqual(self.link.writes, [])
        backup, = self.backups.glob("*.bin")
        self.assertEqual(backup.stat().st_mode & 0o077, 0)
        self.assertEqual(backup.read_bytes(), self.link.data)

    def test_migrate_preserves_everything_outside_three_writes(self):
        expected = self.link.data.copy()
        self.assertEqual(self.run_migration(), "01020304")
        self.assertEqual(self.link.writes, [m.FIRST, m.DATA, m.TABLE])
        backup, = self.backups.glob("*.bin")
        self.assertEqual(backup.read_bytes(), expected)
        expected[m.TABLE:m.TABLE + m.SECTOR] = m.partition_table("partitions.csv")
        expected[m.FIRST:m.FIRST + len(self.new)] = self.new
        for addr, sequence, state, crc in ((m.DATA, 3, 0, 0xed4a5011), (m.DATA + m.SECTOR, 2, 2, 0x55f63774)):
            struct.pack_into("<I20sII", expected, addr, sequence, b"\xff" * 20, state, crc)
        self.assertTrue(self.link.data == expected)
        with self.assertRaises(m.MigrationError):
            m.plan(self.link.data, self.new)

    def test_stop_before_activation_on_failed_digest(self):
        for addr, expected in ((0, []), (m.FIRST, [m.FIRST]), (m.DATA, [m.FIRST, m.DATA])):
            with self.subTest(addr=addr):
                self.link = Memory()
                self.link.fail_at = addr
                with self.assertRaises(m.MigrationError):
                    self.run_migration()
                self.assertEqual(self.link.writes, expected)
                self.assertEqual(self.link.read(m.TABLE, m.SECTOR), m.partition_table("legacy.csv"))
                if addr:
                    # A lost acknowledgement after a complete write allows a retry.
                    self.assertEqual(len(m.plan(self.link.data, self.new)), 3)

    def test_unknown_layout_or_occupied_bytes_fail_closed(self):
        for addr in (0, m.TABLE, m.FIRST + 130000, m.DATA + m.SECTOR, m.SECOND + 500):
            with self.subTest(addr=addr):
                self.link.data[addr] ^= 1
                with self.assertRaises(m.MigrationError):
                    m.plan(self.link.data, self.new)
                self.link.data[addr] ^= 1
        with patch.object(m, "save_backup", side_effect=OSError("disk full")), self.assertRaises(OSError):
            self.run_migration()
        self.assertEqual(self.link.writes, [])

    def test_bad_download_stops_before_flash_access(self):
        (self.folder / m.release.EMO_IMAGE).write_bytes(app("ffffffff"))
        with patch.object(self.link, "read", side_effect=AssertionError), self.assertRaises(m.release.ReleaseError):
            self.run_migration()

    def test_confirm_requires_expected_slot_and_build(self):
        ctl = MagicMock()
        ctl.DeviceError = RuntimeError
        status = "UPDATE board=emodot running=ota_0 build=01020304 state="
        with patch.dict(sys.modules, {"daylightctl": ctl, "serial": MagicMock()}), \
                patch.object(m.time, "sleep"), redirect_stdout(io.StringIO()):
            ctl.request.side_effect = [iter([status + s]) for s in ("trial", "confirmed", "confirmed")]
            m.confirm("test", "01020304")
            self.assertEqual(ctl.request.call_count, 2)
            with self.assertRaises(m.MigrationError):
                m.confirm("test", "ffeeddcc")


if __name__ == "__main__":
    unittest.main()
