"""Offline release tests with synthetic app images, a disposable key and a simulated git remote."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import release as r


def firmware(project=b"daylight_emodot", build=1, size=r.LEAST):
    image = bytearray(size)
    image[0] = 0xE9
    image[0x20:0x24] = bytes.fromhex("3254cdab")
    image[0x30:0x35] = b"1.2.3"
    image[0x50:0x70] = project.ljust(32, b"\0")
    image[0xB0:0xB4] = build.to_bytes(4, "big")
    return bytes(image)


class EmodotRelease(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.key = self.root / "test.pem"
        r.new_key(self.key)
        self.point = r.public_point(self.key)
        header = self.root / "test.h"
        header.write_text(r.c_bytes(self.point))
        self.image = self.root / "image.bin"
        self.image.write_bytes(firmware())
        self.pair = self.root / "pair"
        self.feed = {}
        self.pushes = 0
        self.entries = "100644 blob abc\tdaylight-update.txt\n100644 blob def\tdaylight-emodot.bin"
        self.url = "https://raw.githubusercontent.com/example/project/emodot-updates/daylight-update.txt"
        for mock in (patch.object(r, "KEY_HEADER", header), patch.object(r, "KEY", self.root / "missing.pem"),
                     patch.object(r, "git", side_effect=self.git), patch.object(r.time, "time", return_value=1234)):
            mock.start()
            self.addCleanup(mock.stop)

    def git(self, *args, cwd):
        # No actual git writes, commits or network requests.
        ref = "refs/heads/emodot-updates"
        remote = "https://github.com/example/project.git"
        if args == ("remote", "get-url", "origin"):
            return remote
        if args[0] == "config":
            return "test"
        if args[0] == "ls-remote":
            self.assertEqual(args[-2:], (remote, ref))
            return "abc\t" + ref if self.feed else ""
        if args[0] == "ls-tree":
            return self.entries
        if args[0] == "checkout":
            self.assertEqual(args[-1], "FETCH_HEAD")
            for name, data in self.feed.items():
                (cwd / name).write_bytes(data)
        elif args[0] == "push":
            self.assertEqual(args, ("push", "--quiet", remote, "HEAD:" + ref))
            self.feed = {p.name: p.read_bytes() for p in cwd.iterdir()}
            self.assertEqual(set(self.feed), {"daylight-update.txt", "daylight-emodot.bin"})
            self.pushes += 1
        elif args[0] not in ("init", "fetch", "add", "-c"):
            self.fail(f"Unexpected git call: {args}")
        return ""

    def cli(self, *args):
        with redirect_stdout(io.StringIO()) as output, patch.object(sys, "argv", ["release.py", *map(str, args)]):
            r.main()
        return output.getvalue()

    def make_pair(self):
        self.cli("--emodot", "--key", self.key, "make", self.image, self.pair)

    def test_exact_signed_pair_publish_without_key_and_repeat(self):
        self.make_pair()
        expected = {p.name: p.read_bytes() for p in self.pair.iterdir()}
        self.assertIn(b"\nimage daylight-emodot.bin\n", expected[r.MANIFEST])
        (self.pair / "extra.txt").write_text("local only")
        with patch.object(r, "sign", side_effect=AssertionError("must not re-sign")):
            self.assertIn(self.url, self.cli("--emodot", "publish", self.pair))
            self.assertEqual(expected, self.feed)
            self.cli("--emodot", "publish", self.pair)
            self.cli("--emodot", "publish", self.image)
        self.assertEqual(self.pushes, 1)

    def test_monotonic_serial_and_unchanged_build(self):
        self.make_pair()
        self.cli("--emodot", "publish", self.pair)
        self.image.write_bytes(firmware(build=2))
        self.make_pair()
        with self.assertRaisesRegex(SystemExit, "newer"):
            self.cli("--emodot", "publish", self.pair)
        self.cli("--emodot", "--key", self.key, "publish", self.image)
        self.assertEqual(r.parse(self.feed[r.MANIFEST].decode())["serial"], "1235")
        self.image.write_bytes(firmware(build=2) + b"x")
        with self.assertRaisesRegex(SystemExit, "build ID"):
            self.cli("--emodot", "--key", self.key, "publish", self.image)
        self.assertEqual(self.pushes, 2)

    def test_guard_unrelated_branch_and_corrupt_existing_release(self):
        self.make_pair()
        self.cli("--emodot", "publish", self.pair)
        for bad in (self.entries + "\n100644 blob bad\tREADME.md", self.entries.replace("100644", "120000")):
            with patch.object(self, "entries", bad), self.assertRaisesRegex(SystemExit, "unrelated"):
                self.cli("--emodot", "publish", self.pair)
        self.feed[r.EMO_IMAGE] += b"!"
        with self.assertRaises(SystemExit):
            self.cli("--emodot", "publish", self.pair)
        self.assertEqual(self.pushes, 1)

    def test_slot_and_project(self):
        self.assertEqual(r.EMO_MOST, 0x290000)
        r.image_info(firmware(size=r.EMO_MOST), emodot=True)
        with self.assertRaisesRegex(r.ReleaseError, "slot"):
            r.image_info(firmware(size=r.EMO_MOST + 1), emodot=True)
        for project, emodot in ((b"daylight", True), (b"daylight_emodot", False), (b"other", True)):
            with self.assertRaises(r.ReleaseError):
                r.image_info(firmware(project), emodot=emodot)
        for serial in (0, -1, 2**32):
            with self.assertRaises(r.ReleaseError):
                r.manifest(firmware(), r.EMO_IMAGE, self.key, serial, emodot=True)

    def test_wrong_target_and_signed_metadata(self):
        image = firmware()
        info = r.image_info(image, emodot=True)
        for name, serial, version in ((r.IMAGE, 1, "1.2.3"), ("https://example.org/" + r.EMO_IMAGE, 1, "1.2.3"),
                                      (r.EMO_IMAGE, 2**32, "1.2.3"), (r.EMO_IMAGE, 1, "1.2.4")):
            data = r.unsigned_text(dict(info, version=version), serial, image, name)
            text = data + "signature " + r.sign(data, self.key) + "\n"
            with self.assertRaises(r.ReleaseError):
                r.verify(text, image, self.point, emodot=True)
        self.make_pair()
        text = (self.pair / r.MANIFEST).read_text()
        with self.assertRaises(r.ReleaseError):
            r.verify(text, image, self.point)
        (self.pair / r.MANIFEST).write_text(text.replace("serial 1234", "serial 1235"))
        with self.assertRaisesRegex(SystemExit, "signature"):
            self.cli("--emodot", "publish", self.pair)
        r.git.assert_not_called()

    def test_public_look_and_no_credential_flags(self):
        self.make_pair()
        text = (self.pair / r.MANIFEST).read_bytes()
        with patch.object(r, "get", side_effect=[text, firmware()]) as get:
            self.assertIn("signed and whole", self.cli("--emodot", "look", self.url))
            self.assertEqual(get.call_args_list, [
                call(self.url, None, 700, self.url, emodot=True),
                call(self.url.replace(r.MANIFEST, r.EMO_IMAGE), None, 0x290000, self.url, emodot=True)])
        with patch.object(r.subprocess, "run") as run, patch.object(r.urllib.request, "build_opener") as opener:
            for args in (("--gh-token",), ("--token-file", self.root / "absent")):
                with self.assertRaisesRegex(SystemExit, "without credentials"):
                    self.cli("--emodot", "look", self.url, *args)
            for url in ("http://example.org", "https://user@example.org", "https://example.org/?q=x"):
                with self.assertRaisesRegex(SystemExit, "without credentials"):
                    self.cli("--emodot", "look", url)
            run.assert_not_called()
            opener.return_value.open.assert_not_called()

    def test_core_default_and_external_image(self):
        core = firmware(b"daylight")
        self.image.write_bytes(core)
        self.cli("--key", self.key, "make", self.image, self.pair)
        self.assertEqual((self.pair / "daylight-app.bin").read_bytes(), core)
        text = r.manifest(core, "https://example.org/daylight-app.bin", self.key)
        r.verify(text, core, self.point)
        with patch.object(r, "get", return_value=text.encode()) as get:
            with self.assertRaises(SystemExit):
                self.cli("--emodot", "look", self.url)
            self.assertEqual(get.call_count, 1)


if __name__ == "__main__":
    unittest.main()
