import base64
from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import daylightctl as ctl


class Port:
    """Transcript delivered in short fragments, including partial lines."""
    def __init__(self, reply):
        self.reply = bytearray(reply)
        self.command = None

    @property
    def in_waiting(self):
        return min(37, len(self.reply))

    def read(self, size):
        data = bytes(self.reply[:size])
        del self.reply[:size]
        return data

    def reset_input_buffer(self):
        pass

    def write(self, data):
        self.command = data.decode().strip()

    def __enter__(self):
        assert self.dtr is True and self.rts is False
        return self

    def __exit__(self, *args):
        return False


NAME = "N0000001.WAV"
DATA = bytes(range(256)) * 3 + b"test"


def transfer(trailer=None):
    lines = [b"ESP boot\r\n", f"DL BEGIN {NAME}\r\n".encode()]
    for start in range(0, len(DATA), 384):
        lines += [b"DL DATA " + base64.b64encode(DATA[start:start + 384]) + b"\r\n"]
    lines.append(trailer or f"DL END {len(DATA)} {zlib.crc32(DATA):08x}\n".encode())
    return b"".join(lines)


class CompanionTest(unittest.TestCase):
    def run_cli(self, commands, transcript):
        import serial
        port = Port(transcript)
        with patch.object(serial, "Serial", return_value=port), redirect_stdout(io.StringIO()) as out:
            self.assertEqual(ctl.main(["--port", "mock", *commands]), 0)
        return port.command, out.getvalue()

    def test_status_clock_and_empty_list(self):
        self.assertEqual(self.run_cli(["status"], b"log\nDL STATUS app=daylight\r\n"),
                         ("status", "app=daylight\n"))
        self.assertEqual(self.run_cli(["sync-clock", "--time", "09:23"], b"DL OK clock\n")[0],
                         "clock 09:23")
        # Without a time the date is sent as well.
        command, said = self.run_cli(["sync-clock"], b"DL OK clock\n")
        self.assertRegex(command, r"^clock 20\d\d-\d\d-\d\d \d\d:\d\d:\d\d$")
        self.assertEqual(said, f"Device clock set to {command[6:]}.\n")
        self.assertEqual(self.run_cli(["list"], b"DL END files\r\n"), ("files", "No recordings.\n"))
        self.assertEqual(ctl.recordings(Port(b"DL FILE N0000002.WAV\nDL FILE N0000001.WAV\nDL END files\n")),
                         [NAME, "N0000002.WAV"])

    def test_full_size_crc_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as temp:
            dest = Path(temp, "memo.wav")
            self.assertEqual(ctl.export(Port(transfer()), NAME, dest), (len(DATA), zlib.crc32(DATA)))
            self.assertEqual(dest.read_bytes(), DATA)
            with self.assertRaises(FileExistsError):
                ctl.export(Port(transfer()), NAME, dest)
            self.assertEqual(list(dest.parent.iterdir()), [dest])

    def test_report_utc_and_set_from_host(self):
        state = "TLS CLOCK state=synced source=sntp utc=1796900000 age_s=1"
        self.assertEqual(self.run_cli(["tls-clock"], f"DL {state}\n".encode()),
                         ("tls-clock", state + "\n"))
        with patch.object(ctl.time, "time", return_value=1796900001.25):
            command, _ = self.run_cli(["tls-clock", "--set-from-host"],
                                      b"DL TLS CLOCK state=synced source=usb utc=1796900001 age_s=0\n")
            self.assertEqual(command, "tls-clock set 1796900001")

    def test_acoustic_confirmation_and_on_device_memo_levels(self):
        self.assertEqual(self.run_cli(["audio-test"], b"DL AUDIO mic=ok speaker=ok acoustic=ok\n")[0], "audio-test")
        with self.assertRaises(SystemExit):
            self.run_cli(["audio-test"], b"DL AUDIO mic=ok speaker=ok acoustic=failed\n")
        self.assertEqual(self.run_cli(["memo-level", NAME], b"DL LEVEL duration_ms=3000 peak=1000 rms=200\n"),
                         (f"level {NAME}", "duration_ms=3000 peak=1000 rms=200\n"))

    def test_bluetooth_commands_and_radio_check(self):
        self.assertEqual(self.run_cli(["ble", "connect", "2"], b"log\nDL BLE accepted connect\n"),
                         ("ble connect 2", "BLE accepted connect\n"))
        self.assertEqual(self.run_cli(["ble", "write", "0", "hello", "there"], b"DL BLE accepted write\n")[0],
                         "ble write 0 hello there")
        self.assertEqual(self.run_cli(["check", "ble"], b"DL CHECK ok cycles=2 off=1\n"),
                         ("check ble", "CHECK ok cycles=2 off=1\n"))
        for words, reply in ((["ble", "write", "0", "x" * 60], b"DL BLE accepted write\n"),
                             (["ble", "status"], b"DL ERR unknown\n"),
                             (["check", "ble"], b"DL CHECK failed radio in use\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_incomplete_and_corrupt_transfers_leave_no_file(self):
        for trailer in (b"DL END 0 00000000\n", b"DL END 772 01010101\n",
                        b"DL ERR transfer interrupted\n", b"DL DATA %%%\n"):
            with self.subTest(trailer=trailer), tempfile.TemporaryDirectory() as temp:
                with self.assertRaises(ctl.DeviceError):
                    ctl.export(Port(transfer(trailer)), NAME, Path(temp, "bad.wav"))
                self.assertFalse(list(Path(temp).iterdir()))

    def test_idle_timeout_after_unrelated_logs(self):
        with patch("daylightctl.time.monotonic", side_effect=[0, 0.01, 0.02, 0.03, 0.4]):
            with self.assertRaisesRegex(ctl.DeviceError, "No complete reply"):
                next(ctl.responses(Port(b"log\n"), idle_timeout=0.1))


def screen_transfer(width, height, runs, crc=None, cut=False):
    """A device screen dump: runs of (count, RGB565 colour), as main/diagnostics.c sends them."""
    packed = b"".join(bytes((count, colour & 255, colour >> 8)) for count, colour in runs)
    lines = [f"DL SCREEN {width} {height} rle565\r\n".encode()]
    for start in range(0, len(packed), 384):
        lines.append(b"DL DATA " + base64.b64encode(packed[start:start + 384]) + b"\r\n")
    if not cut:
        lines.append(f"DL END {len(packed)} {zlib.crc32(packed) if crc is None else crc:08x}\n".encode())
    return b"".join(lines)


WHITE, BLUE, RED = 0xFFFF, 0x001F, 0xF800
# 4x2: three white, one blue / four red.
TINY = [(3, WHITE), (1, BLUE), (4, RED)]
TINY_RGB = bytes([255, 255, 255] * 3 + [0, 0, 255] + [255, 0, 0] * 4)


class Replies(Port):
    """Answers each command when it is written, as the device does."""
    def __init__(self, *replies):
        super().__init__(b"")
        self.waiting = list(replies)

    def write(self, data):
        super().write(data)
        if self.waiting:
            self.reply += self.waiting.pop(0)


class ScreenTest(unittest.TestCase):
    def run_cli(self, commands, *replies):
        import serial
        port = Replies(*replies)
        with patch.object(serial, "Serial", return_value=port), redirect_stdout(io.StringIO()) as out, \
                patch("daylightctl.time.sleep"):
            code = ctl.main(["--port", "mock", *commands])
        return code, port.command, out.getvalue()

    def test_screen_dump_is_unpacked_and_checked(self):
        native = [(255, RED), (105, BLUE)] * 360
        self.assertEqual(ctl.screen(Port(screen_transfer(360, 360, native))),
                         (360, 360, (bytes([255, 0, 0])*255 + bytes([0, 0, 255])*105)*360))
        self.assertEqual(ctl.screen(Port(b"boot log\n" + screen_transfer(4, 2, TINY))), (4, 2, TINY_RGB))
        for broken in (screen_transfer(4, 2, TINY, crc=1),            # damaged on the way
                       screen_transfer(4, 2, TINY, cut=True) + b"DL ERR display busy\n",
                       screen_transfer(4, 2, TINY[:2]),               # too few pixels for the display
                       b"DL ERR display busy\n"):
            with self.subTest(broken=broken[:40]), self.assertRaises(ctl.DeviceError):
                ctl.screen(Port(broken))

    def test_png_round_trip_and_panel_colour_comparison(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp, "shot.png")
            ctl.write_png(path, 4, 2, TINY_RGB)
            self.assertEqual(ctl.read_png(path), (4, 2, TINY_RGB))
            Path(temp, "text.png").write_bytes(b"not a picture")
            with self.assertRaises(ctl.DeviceError):
                ctl.read_png(Path(temp, "text.png"))
        # The panel shows 5-6-5 bits: 255 and 250 red are the same colour on it, 240 is not.
        near = bytearray(TINY_RGB)
        near[0] = 250
        self.assertEqual(ctl.differing_pixels(4, 2, TINY_RGB, bytes(near), []), (0, None))
        near[0] = 240
        near[21] = 0  # the last pixel of the second row
        self.assertEqual(ctl.differing_pixels(4, 2, TINY_RGB, bytes(near), []), (2, (0, 0)))
        self.assertEqual(ctl.differing_pixels(4, 2, TINY_RGB, bytes(near), [(0, 0, 1, 1)]), (1, (3, 1)))
        self.assertEqual(ctl.differing_pixels(4, 2, TINY_RGB, bytes(near), [(0, 0, 4, 2)]), (0, None))

    def test_screenshot_command_saves_opens_and_compares(self):
        with tempfile.TemporaryDirectory() as temp:
            shot, same, other = Path(temp, "device.png"), Path(temp, "same.png"), Path(temp, "other.png")
            ctl.write_png(same, 4, 2, TINY_RGB)
            ctl.write_png(other, 4, 2, bytes(24))
            code, command, out = self.run_cli(["screenshot", str(shot), "--open", "41", "--expect", str(same)],
                                              b"DL OPEN ok 41\n", screen_transfer(4, 2, TINY))
            self.assertEqual((code, command), (0, "screen"))
            self.assertIn("SCREEN same pixels=0", out)
            self.assertEqual(ctl.read_png(shot), (4, 2, TINY_RGB))
            with self.assertRaises(SystemExit):
                self.run_cli(["screenshot", str(shot), "--expect", str(other)], screen_transfer(4, 2, TINY))
            # Everything but the first row may differ, and the first row does not.
            ctl.write_png(other, 4, 2, TINY_RGB[:12] + bytes(12))
            code, _, out = self.run_cli(["screenshot", str(shot), "--expect", str(other), "--ignore", "0,1,4,1"],
                                        screen_transfer(4, 2, TINY))
            self.assertEqual(code, 0)
            with self.assertRaises(SystemExit):
                self.run_cli(["screenshot", str(shot), "--open", "41"], b"DL ERR app 41 did not open\n")
            with self.assertRaises(SystemExit):
                self.run_cli(["screenshot", str(shot), "--ignore", "1,2,3"], screen_transfer(4, 2, TINY))

    def test_screens_compares_every_app_picture_in_a_folder(self):
        with tempfile.TemporaryDirectory() as temp:
            expected, kept = Path(temp, "sim"), Path(temp, "device")
            expected.mkdir()
            ctl.write_png(expected / "app-006.png", 4, 2, TINY_RGB)
            ctl.write_png(expected / "app-041.png", 4, 2, bytes(24))
            ctl.write_png(expected / "home.png", 4, 2, bytes(24))  # not an app picture
            replies = (b"DL OPEN ok 6\n", screen_transfer(4, 2, TINY), b"DL OPEN ok 41\n", screen_transfer(4, 2, TINY),
                       b"DL OPEN ok 1\n")
            code, command, out = self.run_cli(["screens", str(expected), "--save", str(kept), "--ignore", "3,1,1,1"], *replies)
            self.assertEqual((code, command), (0, "open 1"))  # Home is left showing
            self.assertIn("SCREEN app=6 same pixels=0", out)
            self.assertIn("SCREEN app=41 differs pixels=", out)
            self.assertIn("SCREENS same=1 of=2", out)
            self.assertEqual(ctl.read_png(kept / "app-041.png"), (4, 2, TINY_RGB))
            with self.assertRaises(SystemExit):
                self.run_cli(["screens", str(expected), "--strict", "--ignore", "3,1,1,1"], *replies)
            # An app that will not open is reported and the rest still run.
            code, _, out = self.run_cli(["screens", str(expected), "--ignore", "3,1,1,1"], b"DL ERR app 6 did not open\n",
                                        b"DL OPEN ok 41\n", screen_transfer(4, 2, TINY), b"DL OPEN ok 1\n")
            self.assertIn("SCREEN app=6 did not open", out)
            self.assertIn("SCREENS same=0 of=2", out)
            with self.assertRaises(SystemExit):
                self.run_cli(["screens", str(Path(temp, "device"), ), "--ignore", "9,9,9"])

    def test_perf_commands(self):
        self.assertEqual(self.run_cli(["perf"], b"DL PERF frames=3 mean_us=7000\n"),
                         (0, "perf", "PERF frames=3 mean_us=7000\n"))
        self.assertEqual(self.run_cli(["perf", "bench"], b"DL PERF full_frame_us mean=65824\n")[1], "perf bench")
        self.assertEqual(self.run_cli(["perf", "swipe"], b"DL PERF swipe_frame_us mean=30000 worst=31000\n")[1], "perf swipe")
        self.assertEqual(self.run_cli(["perf", "open", "3"], b"DL PERF open=3 build_us=1 paint_us=2\n")[1], "perf open 3")
        for words, reply in ((["perf", "open"], b""), (["perf", "open", "x"], b""), (["perf", "everything"], b""),
                             (["perf"], b"DL ERR display busy\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_update_sends_checked_frames(self):
        image = bytes([0xE9]) + bytes(range(256)) * 300
        frames = [image[i:i + 256] for i in range(0, len(image), 256)]

        class Device(Port):
            """Answers each frame as the firmware does, refusing the third once."""
            def __init__(self):
                super().__init__(b"")
                self.got, self.count, self.sent = 0, 0, []

            def write(self, data):
                if data.startswith(b"update begin "):
                    self.command = data.decode().strip()
                    self.reply += b"DL UPDATE ready frame=256\n"
                    return len(data)
                if data == b"update restart\n":
                    self.reply += b"DL UPDATE restarting\n"
                    return len(data)
                self.count += 1
                piece, crc = data[:-4], int.from_bytes(data[-4:], "little")
                assert crc == zlib.crc32(piece)
                if self.count == 3:
                    self.reply += f"DL UPDATE again {self.got}\n".encode()
                    return len(data)
                self.sent.append(piece)
                self.got += len(piece)
                self.reply += f"DL UPDATE got {self.got}\n".encode()
                if self.got == len(image):
                    self.reply += b"DL UPDATE done slot=ota_1 version=0.9.0\n"
                return len(data)

        device = Device()
        self.assertEqual(ctl.send_update(device, image), "UPDATE done slot=ota_1 version=0.9.0")
        self.assertEqual((device.command, device.sent), (f"update begin {len(image)}", frames))
        with self.assertRaises(ctl.DeviceError):
            ctl.send_update(Device(), b"not firmware" * 10000)

    def test_two_slots_reads_a_partition_table(self):
        sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
        import struct
        import two_slots

        def entry(label, kind, subtype, offset, size):
            return b"\xaa\x50" + struct.pack("<BBII", kind, subtype, offset, size) + label.encode().ljust(16, b"\0") + bytes(4)
        table = entry("nvs", 1, 2, 0x9000, 0x6000) + entry("ota_0", 0, 0x10, 0x10000, 0x270000) + b"\xff" * 64
        self.assertEqual(two_slots.partitions(table), [("nvs", 1, 2, 0x9000, 0x6000), ("ota_0", 0, 0x10, 0x10000, 0x270000)])

    def test_crash_commands(self):
        record = "CRASH boot=3 up=12s app=21 reset=panic core=0 build=1a2b3c4d pc=0x42001234 trace=0x42001234 reason=LoadProhibited"
        code, command, out = self.run_cli(["crashes"], f"DL CRASHES boots=4 faults=1\nDL {record}\nDL END crashes\n".encode())
        self.assertEqual((code, command), (0, "crashes"))
        self.assertEqual(out, f"CRASHES boots=4 faults=1\n{record}\n")
        self.assertEqual(self.run_cli(["crashes", "clear"], b"DL CRASHES boots=4 faults=0\nDL END crashes\n")[:2], (0, "crashes clear"))
        self.assertEqual(self.run_cli(["crash-test", "assert"], b"DL CRASH test\n")[:2], (0, "crash test assert"))
        for words, reply in ((["crashes", "all"], b""), (["crashes"], b"DL NOTICE shown\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_lock_commands(self):
        self.assertEqual(self.run_cli(["lock"], b"DL LOCK enabled=1 locked=0 wait_s=0\n"), (0, "lock", "LOCK enabled=1 locked=0 wait_s=0\n"))
        self.assertEqual(self.run_cli(["lock", "now"], b"DL LOCK enabled=1 locked=1 wait_s=0\n")[:2], (0, "lock now"))
        self.assertEqual(self.run_cli(["unlock", "2580"], b"DL LOCK open\n"), (0, "unlock 2580", "LOCK open\n"))
        # A wrong PIN and a locked device are errors, said in the device's words.
        for words, reply in ((["unlock", "2580"], b"DL ERR wrong PIN: wait 30 s\n"), (["screenshot", "x.png"], b"DL ERR locked: enter the PIN on the device, or send: unlock PIN\n"),
                             (["unlock", "12"], b""), (["unlock", "12ab"], b""), (["lock", "later"], b"")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_cat_commands(self):
        state = "CAT on=1 shown=1 doing=idle x=192 y=84 food=80 play=70 company=80 asks=- pile=0 needs=1 sounds=quiet coat=white rest=0"
        self.assertEqual(self.run_cli(["cat"], f"DL {state}\n".encode()), (0, "cat", state + "\n"))
        self.assertEqual(self.run_cli(["cat", "do", "yarn"], f"DL {state}\n".encode())[:2], (0, "cat do yarn"))
        self.assertEqual(self.run_cli(["cat", "say", "meow"], b"DL CAT said=meow played=1\n"), (0, "cat say meow", "CAT said=meow played=1\n"))
        for words, reply in ((["cat", "do"], b""), (["cat", "do", "Fly!"], b""), (["cat", "do", "fly"], b"DL ERR The cat is off or dozing, or does not know that\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_notice_command(self):
        self.assertEqual(self.run_cli(["notice", "!Battery 15%"], b"DL NOTICE shown\n"), (0, "notice !Battery 15%", "NOTICE shown\n"))
        self.assertEqual(self.run_cli(["notice", "\u041f\u0440\u0438\u0432\u0456\u0442"], b"DL NOTICE shown\n")[0], 0)
        for text in ("", "x" * 61, "\u0416" * 31, "two\nlines"):
            with self.subTest(text=text), self.assertRaises(SystemExit):
                self.run_cli(["notice", text], b"")

    def test_official_feed_clears_token_before_changing_source(self):
        url = "https://raw.githubusercontent.com/bendikv/daylight/updates/daylight-update.txt"
        for slot, args in ((0, ["source", "official"]), (1, ["source", url]), (0, ["source " + url])):
            port = Replies(f"DL UPDATE running=ota_{slot} state=confirmed version=0.9.0 other=ota_{1-slot}:empty room=2555904\n".encode(),
                           b"DL NETUPDATE state=idle source=raw.githubusercontent.com token=none\n",
                           b"DL NETUPDATE state=idle source=raw.githubusercontent.com token=none\n")
            with self.subTest(args=args), patch.object(port, "write", wraps=port.write) as sent:
                result = ctl.netupdate(port, args)
                self.assertIn("token=none", result)
                self.assertEqual([call.args[0] for call in sent.call_args_list],
                                 [b"update\n", b"netupdate token none\n", f"netupdate source {url}\n".encode()])

    def test_emodot_official_feed_uses_board_marker_on_either_slot(self):
        url = "https://raw.githubusercontent.com/bendikv/daylight/emodot-updates/daylight-update.txt"
        idle = b"DL NETUPDATE state=idle source=raw.githubusercontent.com token=none\n"
        for slot, source in ((0, "official"), (1, "official"), (1, url)):
            port = Replies(f"DL UPDATE running=ota_{slot} state=confirmed version=1.0 other=ota_{1-slot}:empty room=2686976 board=emodot\n".encode(),
                           idle, idle)
            with self.subTest(slot=slot, source=source), patch.object(port, "write", wraps=port.write) as sent:
                ctl.netupdate(port, ["source", source])
                self.assertEqual([call.args[0] for call in sent.call_args_list],
                                 [b"update\n", b"netupdate token none\n", f"netupdate source {url}\n".encode()])

    def test_wrong_official_feed_preserves_token_and_source(self):
        for marker, args in ((" board=emodot", ["source", ctl.OFFICIAL_UPDATE]),
                             ("", ["source " + ctl.EMODOT_UPDATE]), (" board=unknown", ["source", "official"])):
            port = Replies(f"DL UPDATE running=ota_1 state=confirmed version=1.0 other=ota_0:empty{marker}\n".encode())
            with self.subTest(marker=marker), self.assertRaisesRegex(ctl.DeviceError, "Source and token unchanged"):
                ctl.netupdate(port, args)
            self.assertEqual(port.command, "update")

    def test_official_feed_stops_on_unsupported_layout_or_token_error(self):
        for layout in ("running=daylight version=0.9.0 other=none", "running=ota_0 other=ota_0:empty", "unknown"):
            port = Replies(f"DL UPDATE {layout}\n".encode())
            with self.subTest(layout=layout), self.assertRaisesRegex(ctl.DeviceError, "two OTA slots"):
                ctl.netupdate(port, ["source", "official"])
            self.assertEqual(port.command, "update")
        for reply in (b"DL ERR locked\n", b"DL NETUPDATE state=idle token=set\n"):
            port = Replies(b"DL UPDATE running=ota_0 version=0.9.0 other=ota_1:empty\n", reply)
            with self.subTest(reply=reply), self.assertRaises(ctl.DeviceError):
                ctl.netupdate(port, ["source", "official"])
            self.assertEqual(port.command, "netupdate token none")

    def test_netupdate_commands(self):
        idle = b"DL NETUPDATE state=idle source=example.org token=set mine=0.9.0/de5c7090 seen=0\n"
        self.assertEqual(self.run_cli(["netupdate"], idle)[1:], ("netupdate", idle[3:].decode()))
        self.assertEqual(self.run_cli(["netupdate", "source", "https://example.org/f/daylight-update.txt"], idle)[1],
                         "netupdate source https://example.org/f/daylight-update.txt")
        self.assertEqual(self.run_cli(["netupdate", "source", "none"], idle)[1], "netupdate source none")
        # A check is waited for: asked again until it is no longer checking.
        code, last, out = self.run_cli(["netupdate", "check"], b"DL NETUPDATE state=checking\n", b"DL NETUPDATE state=checking\n",
                                       b"DL NETUPDATE state=available offer=0.9.1/a1b2c3d4\n")
        self.assertEqual((code, last, out), (0, "netupdate", "NETUPDATE state=available offer=0.9.1/a1b2c3d4\n"))
        # So is a download, also of the release that is already running.
        code, last, out = self.run_cli(["netupdate", "reinstall"], b"DL NETUPDATE state=downloading received=4096\n",
                                       b"DL NETUPDATE state=ready received=70000\n")
        self.assertEqual((code, last, out), (0, "netupdate", "NETUPDATE state=ready received=70000\n"))
        # The token comes from a file or a prompt, and is not printed.
        with tempfile.TemporaryDirectory() as temp:
            secret = Path(temp, "token")
            secret.write_text("github_pat_secret\n")
            code, last, out = self.run_cli(["netupdate", "token", "--token-file", str(secret)], idle)
            self.assertEqual((code, last), (0, "netupdate token github_pat_secret"))
            self.assertNotIn("secret", out)
        with patch("getpass.getpass", return_value="typed-token"):
            self.assertEqual(self.run_cli(["netupdate", "token"], idle)[1], "netupdate token typed-token")
        for words, reply in ((["netupdate", "token", "on-the-command-line"], b""), (["netupdate", "source", "ftp://example.org/x"], b""),
                             (["netupdate", "source", "https://example.org/a b"], b""), (["netupdate", "check"], b"DL ERR locked\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)

    def test_awake_command(self):
        self.assertEqual(self.run_cli(["awake"], b"DL AWAKE setting=0 auto_dim=1 plugged=1 dims=1\n"),
                         (0, "awake", "AWAKE setting=0 auto_dim=1 plugged=1 dims=1\n"))
        self.assertEqual(self.run_cli(["awake", "on"], b"DL AWAKE setting=1 auto_dim=1 plugged=1 dims=0\n"),
                         (0, "awake on", "AWAKE setting=1 auto_dim=1 plugged=1 dims=0\n"))

    def test_lang_command(self):
        self.assertEqual(self.run_cli(["lang"], b"DL LANG en\n"), (0, "lang", "LANG en\n"))
        self.assertEqual(self.run_cli(["lang", "ru"], b"DL LANG ru\n"), (0, "lang ru", "LANG ru\n"))
        with self.assertRaises(SystemExit):
            self.run_cli(["lang"], b"DL ERR unknown\n")

    def test_sync_clock_with_firmware_that_takes_the_time_alone(self):
        code, command, said = self.run_cli(["sync-clock"], b"DL ERR commands: status, clock HH:MM, audio-test\n", b"DL OK clock\n")
        self.assertEqual(code, 0)
        self.assertRegex(command, r"^clock \d\d:\d\d$")
        self.assertEqual(said, f"Device clock set to {command[6:]}.\n")
        with self.assertRaises(SystemExit):
            self.run_cli(["sync-clock"], b"DL ERR RTC write\n")

    def test_home_style_command(self):
        self.assertEqual(self.run_cli(["home-style"], b"DL HOME style=scenic\n"), (0, "home style", "HOME style=scenic\n"))
        self.assertEqual(self.run_cli(["home-style", "cards"], b"DL HOME style=cards\n"), (0, "home style cards", "HOME style=cards\n"))
        with self.assertRaises(SystemExit):
            self.run_cli(["home-style"], b"DL ERR unknown\n")
        with self.assertRaises(SystemExit):
            self.run_cli(["home-style", "tiles"], b"")

    def test_pmu_command(self):
        self.assertEqual(self.run_cli(["pmu"], b"DL PMU 69=05 pin0 driven=0 low=0/10000 edges=0\n"),
                         (0, "pmu", "PMU 69=05 pin0 driven=0 low=0/10000 edges=0\n"))
        with self.assertRaises(SystemExit):
            self.run_cli(["pmu"], b"DL ERR locked\n")

    def test_standby_commands(self):
        self.assertEqual(self.run_cli(["standby"], b"DL STANDBY screen=lit offs=0\n"), (0, "standby", "STANDBY screen=lit offs=0\n"))
        self.assertEqual(self.run_cli(["standby", "20", "sleep"], b"DL STANDBY screen=lit\n")[1], "standby 20 sleep")
        for words, reply in ((["standby", "soon"], b""), (["standby", "5", "nap"], b""), (["standby", "500"], b"DL ERR Use: standby\n")):
            with self.subTest(words=words), self.assertRaises(SystemExit):
                self.run_cli(words, reply)



if __name__ == "__main__":
    unittest.main()
