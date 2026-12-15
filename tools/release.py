#!/usr/bin/env python3
"""Sign a Daylight firmware image and put it where devices look for updates.

A release is two files side by side: the image, and daylight-update.txt, a few
lines that name it (version, build, size, SHA-256) and carry a signature made
with a key that never leaves this computer. A device takes an update over
Wi-Fi only when that signature fits the public key built into its firmware.

  release.py keygen                 make the signing key (once) and main/update_key.h
  release.py make IMAGE DIR         write the two files into DIR
  release.py publish IMAGE          push them to the 'updates' branch of origin
  release.py look URL [--token-file F]  fetch a release as a device would and check it
  release.py fixtures               regenerate main/netupdate_fixture.h for the tests

For the separate, public EMO-Dot feed, use the same key:
  release.py --emodot make IMAGE DIR
  release.py --emodot publish DIR   append those exact signed files to emodot-updates
  release.py --emodot publish IMAGE sign and append in one step
  release.py --emodot look URL      verify the public manifest and image without tokens

Needs the openssl command.
"""
import argparse
import hashlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEY = ROOT / ".update-key.pem"  # in the project folder, ignored by git
KEY_HEADER = ROOT / "main" / "update_key.h"
FIXTURE = ROOT / "main" / "netupdate_fixture.h"
MANIFEST = "daylight-update.txt"
IMAGE = "daylight-app.bin"
BRANCH = "updates"
LEAST, MOST = 64 * 1024, 16 * 1024 * 1024
EMO_IMAGE = "daylight-emodot.bin"
EMO_BRANCH = "emodot-updates"
EMO_MOST = 0x290000


class ReleaseError(Exception):
    pass


def openssl(*words, data=None):
    try:
        done = subprocess.run(["openssl", *words], input=data, capture_output=True, check=True)
    except FileNotFoundError:
        raise ReleaseError("The openssl command is needed.") from None
    except subprocess.CalledProcessError as error:
        raise ReleaseError("openssl: " + error.stderr.decode(errors="replace").strip()) from None
    return done.stdout


def image_info(image: bytes, *, emodot=False) -> dict:
    """What an ESP-IDF application image says about itself."""
    if len(image) < LEAST or len(image) > MOST or image[0] != 0xE9 or image[0x20:0x24] != bytes.fromhex("3254cdab"):
        raise ReleaseError("That is not a firmware image.")
    text = lambda at: image[at:at + 32].split(b"\0")[0].decode("ascii", "replace")
    version, project = text(0x30), text(0x50)
    if project != ("daylight_emodot" if emodot else "daylight"):
        raise ReleaseError(f"That is firmware for something else ({project}).")
    if emodot and len(image) > EMO_MOST:
        raise ReleaseError(f"The image exceeds the {EMO_MOST} byte EMO-Dot slot.")
    if not re.fullmatch(r"[0-9A-Za-z.+-]{1,15}", version):
        raise ReleaseError(f"The image's version, {version!r}, cannot be put in a release.")
    return {"version": version, "build": image[0xB0:0xB4].hex()}


def unsigned_text(info: dict, serial: int, image: bytes, where: str) -> str:
    return (f"daylight-update 1\nversion {info['version']}\nbuild {info['build']}\nserial {serial}\n"
            f"size {len(image)}\nsha256 {hashlib.sha256(image).hexdigest()}\nimage {where}\n")


def sign(text: str, key: Path) -> str:
    return openssl("dgst", "-sha256", "-sign", str(key), data=text.encode()).hex()


def public_point(key: Path) -> bytes:
    """The public half as 65 bytes: 04, X, Y."""
    point = openssl("ec", "-in", str(key), "-pubout", "-outform", "DER")[-65:]
    if len(point) != 65 or point[0] != 4:
        raise ReleaseError("The key is not a P-256 key.")
    return point


def new_key(path: Path) -> None:
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", str(path))
    path.chmod(0o600)


def c_bytes(data: bytes) -> str:
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 13]) for i in range(0, len(data), 13)]
    return "    " + ",\n    ".join(rows)


def header_key() -> bytes:
    """The public key the firmware is built with."""
    if not KEY_HEADER.exists():
        raise ReleaseError("There is no main/update_key.h yet: run release.py keygen.")
    found = re.findall(r"0x([0-9a-f]{2})", KEY_HEADER.read_text())
    return bytes(int(b, 16) for b in found)


def check_target(where: str, emodot: bool) -> None:
    if (where == EMO_IMAGE) != emodot:
        raise ReleaseError("The image name is for a different device.")


def manifest(image: bytes, where: str, key: Path, serial: int | None = None, *, emodot=False) -> str:
    check_target(where, emodot)
    serial = int(time.time()) if serial is None else serial
    if emodot and not 0 < serial <= 0xFFFFFFFF:
        raise ReleaseError("The EMO-Dot serial must fit in a positive 32-bit unsigned integer.")
    text = unsigned_text(image_info(image, emodot=emodot), serial, image, where)
    return text + "signature " + sign(text, key) + "\n"


def parse(text: str) -> dict:
    lines = text.split("\n")
    names = ["daylight-update", "version", "build", "serial", "size", "sha256", "image", "signature"]
    if len(lines) != 9 or lines[8] or any(" " not in line for line in lines[:8]):
        raise ReleaseError("That is not a release description.")
    fields = dict(line.split(" ", 1) for line in lines[:8])
    if list(fields) != names or fields["daylight-update"] != "1":
        raise ReleaseError("That is not a release description.")
    fields["signed"] = text[:text.index("signature ")]
    return fields


def verify(text: str, image: bytes, point: bytes, *, emodot=False) -> dict:
    fields = parse(text)
    check_target(fields["image"], emodot)
    info = image_info(image, emodot=emodot)
    if emodot:
        if (not re.fullmatch(r"[1-9][0-9]{0,9}", fields["serial"]) or int(fields["serial"]) > 0xFFFFFFFF or
                fields["signed"] != unsigned_text(info, int(fields["serial"]), image, EMO_IMAGE)):
            raise ReleaseError("The EMO-Dot description does not match the image or serial.")
    if not re.fullmatch(r"(?:[a-fA-F0-9]{2}){8,72}", fields["signature"]):
        raise ReleaseError("That is not a release signature.")
    spki = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200") + point
    with tempfile.TemporaryDirectory() as scratch:
        key, sig = Path(scratch) / "key.der", Path(scratch) / "sig"
        key.write_bytes(spki)
        sig.write_bytes(bytes.fromhex(fields["signature"]))
        try:
            openssl("dgst", "-sha256", "-verify", str(key), "-keyform", "DER", "-signature", str(sig), data=fields["signed"].encode())
        except ReleaseError:
            raise ReleaseError("The signature does not fit this firmware's key.") from None
    if not re.fullmatch(r"[0-9]{1,8}", fields["size"]) or len(image) != int(fields["size"]) or hashlib.sha256(image).hexdigest() != fields["sha256"]:
        raise ReleaseError("The image is not the one the description names.")
    return fields


def make(image_path: Path, out: Path, key: Path, *, emodot=False) -> dict:
    image = image_path.read_bytes()
    name = EMO_IMAGE if emodot else IMAGE
    text = manifest(image, name, key, emodot=emodot)
    fields = verify(text, image, header_key(), emodot=emodot)
    out.mkdir(parents=True, exist_ok=True)
    (out / name).write_bytes(image)
    (out / MANIFEST).write_bytes(text.encode("ascii"))
    return fields


def git(*words, cwd=None) -> str:
    done = subprocess.run(["git", *words], cwd=cwd, capture_output=True, text=True)
    if done.returncode:
        raise ReleaseError("git " + words[0] + ": " + done.stderr.strip())
    return done.stdout.strip()


def raw_url(remote: str, branch: str = BRANCH) -> str | None:
    found = re.fullmatch(r"(?:https://github\.com/|git@github\.com:)([\w.-]+)/([\w.-]+?)(?:\.git)?/?", remote)
    return f"https://raw.githubusercontent.com/{found[1]}/{found[2]}/{branch}/{MANIFEST}" if found else None


def publish(image_path: Path, key: Path) -> None:
    remote = git("remote", "get-url", "origin", cwd=ROOT)
    with tempfile.TemporaryDirectory() as scratch:
        tree = Path(scratch)
        fields = make(image_path, tree, key)
        (tree / "README.md").write_text("Daylight firmware releases. Made by tools/release.py; this branch holds only the newest one.\n")
        # One commit with no parents, replaced each time: the branch never grows.
        git("init", "--quiet", "--initial-branch", BRANCH, cwd=tree)
        who = ["-c", "user.name=" + git("config", "user.name", cwd=ROOT), "-c", "user.email=" + git("config", "user.email", cwd=ROOT)]
        git("add", ".", cwd=tree)
        git(*who, "commit", "--quiet", "-m", f"Daylight {fields['version']} build {fields['build']}", cwd=tree)
        helper = ["-c", "credential.helper=!gh auth git-credential"] if shutil.which("gh") and remote.startswith("https://") else []
        git(*helper, "push", "--quiet", "--force", remote, f"HEAD:refs/heads/{BRANCH}", cwd=tree)
    print(f"Published Daylight {fields['version']} build {fields['build']} ({fields['size']} bytes) to the {BRANCH} branch.")
    if raw_url(remote):
        print("Devices look here: " + raw_url(remote))


def emodot_pair(folder: Path, point: bytes) -> tuple[bytes, bytes, dict]:
    """Keep the exact bytes so publishing a prepared pair never re-signs it."""
    image = (folder / EMO_IMAGE).read_bytes()
    text = (folder / MANIFEST).read_bytes()
    fields = verify(text.decode("ascii", "replace"), image, point, emodot=True)
    return image, text, fields


def publish_emodot(source: Path, key: Path) -> None:
    point = header_key()
    if source.is_dir():
        image, text, fields = emodot_pair(source, point)
    else:
        image = source.read_bytes()
        image_info(image, emodot=True)
        text = None

    remote = git("remote", "get-url", "origin", cwd=ROOT)
    ref = f"refs/heads/{EMO_BRANCH}"
    with tempfile.TemporaryDirectory() as scratch:
        tree = Path(scratch)
        git("init", "--quiet", "--initial-branch", EMO_BRANCH, cwd=tree)
        git("config", "core.autocrlf", "false", cwd=tree)
        previous = 0
        if git("ls-remote", "--refs", remote, ref, cwd=tree):
            # Only append to a branch that already holds a valid two-file feed.
            git("fetch", "--quiet", "--no-tags", "--depth=1", remote, ref, cwd=tree)
            entries = git("ls-tree", "FETCH_HEAD", cwd=tree).splitlines()
            if (len(entries) != 2 or not all(line.startswith("100644 blob ") for line in entries) or
                    {line.partition("\t")[2] for line in entries} != {EMO_IMAGE, MANIFEST}):
                raise ReleaseError(f"Refusing to change an unrelated {EMO_BRANCH} branch.")
            git("checkout", "--quiet", "--detach", "FETCH_HEAD", cwd=tree)
            old_image, old_text, old = emodot_pair(tree, point)
            if image == old_image:
                if text is not None and text != old_text:
                    raise ReleaseError("This image is already live with a different signed manifest. Keep the existing pair.")
                print(f"Daylight EMO-Dot build {old['build']} is already published.")
                return
            if image_info(image, emodot=True)["build"] == old["build"]:
                raise ReleaseError("The EMO-Dot build ID did not change.")
            previous = int(old["serial"])
        if text is None:
            signed = manifest(image, EMO_IMAGE, key, max(int(time.time()), previous + 1), emodot=True)
            fields = verify(signed, image, point, emodot=True)
            text = signed.encode("ascii")
        if int(fields["serial"]) <= previous:
            raise ReleaseError(f"The signed EMO-Dot serial must be newer than {previous}.")
        (tree / EMO_IMAGE).write_bytes(image)
        (tree / MANIFEST).write_bytes(text)
        who = ["-c", "user.name=" + git("config", "user.name", cwd=ROOT), "-c", "user.email=" + git("config", "user.email", cwd=ROOT)]
        git("add", "--", EMO_IMAGE, MANIFEST, cwd=tree)
        git(*who, "commit", "--quiet", "-m", f"Daylight EMO-Dot {fields['version']} build {fields['build']}", cwd=tree)
        # A concurrent release must fail the push rather than overwrite its files.
        git("push", "--quiet", remote, f"HEAD:{ref}", cwd=tree)
    print(f"Published Daylight EMO-Dot {fields['version']} build {fields['build']}, serial {fields['serial']} to {EMO_BRANCH}.")
    if raw_url(remote, EMO_BRANCH):
        print("Devices look here: " + raw_url(remote, EMO_BRANCH))


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_):
        return None


def get(url: str, token: str | None, most: int, source: str, *, emodot=False) -> bytes:
    """As the device does it: the token goes only to the source's own host, and only over HTTPS."""
    first = urllib.parse.urlsplit(source)
    opener = urllib.request.build_opener(NoRedirect)
    for _ in range(4):
        now = urllib.parse.urlsplit(url)
        if emodot and (token is not None or now.scheme != "https" or not now.hostname or
                       now.username is not None or now.query or now.fragment):
            raise ReleaseError("EMO-Dot updates use a public HTTPS URL without credentials.")
        headers = {"Accept": "application/octet-stream", "User-Agent": "daylight-update"}
        if token and now.scheme == "https" and now.netloc == first.netloc:
            headers["Authorization"] = "Bearer " + token
        try:
            with opener.open(urllib.request.Request(url, headers=headers), timeout=30) as reply:
                body = reply.read(most + 1)
                if len(body) > most:
                    raise ReleaseError("The answer is larger than a release.")
                return body
        except urllib.error.HTTPError as error:
            if error.code in (301, 302, 303, 307, 308) and error.headers.get("Location"):
                url = urllib.parse.urljoin(url, error.headers["Location"])
                continue
            raise ReleaseError(f"{now.netloc} answered {error.code}.") from None
        except urllib.error.URLError as error:
            raise ReleaseError(f"{now.netloc} did not answer: {error.reason}") from None
    raise ReleaseError("Too many redirections.")


def look(url: str, token: str | None, *, emodot=False) -> None:
    text = get(url, token, 700, url, emodot=emodot).decode("ascii", "replace")
    where = parse(text)["image"]
    check_target(where, emodot)
    image_url = where if "://" in where else urllib.parse.urljoin(url, where)
    image = get(image_url, token, EMO_MOST if emodot else MOST, url, emodot=emodot)
    fields = verify(text, image, header_key(), emodot=emodot)
    print(f"Daylight {fields['version']} build {fields['build']}, serial {fields['serial']}, {fields['size']} bytes: signed and whole.")


def fixtures() -> None:
    """Signed examples for the firmware's own tests, under a key made for them and thrown away."""
    with tempfile.TemporaryDirectory() as scratch:
        key = Path(scratch) / "test.pem"
        new_key(key)
        size = 70000
        body = bytes((i * 7 + 3) & 0xFF for i in range(size))
        image = bytearray(body)
        image[0] = 0xE9
        image[0x20:0x24] = bytes.fromhex("3254cdab")
        image[0x30:0x50] = b"0.9.1".ljust(32, b"\0")
        image[0x50:0x70] = b"daylight".ljust(32, b"\0")
        image[0xB0:0xB4] = bytes.fromhex("a1b2c3d4")
        image = bytes(image)
        older = bytearray(image)
        older[0x30:0x50] = b"0.8.9".ljust(32, b"\0")
        older[0xB0:0xB4] = bytes.fromhex("0ddba11f")
        older = bytes(older)
        texts = {
            "NU_FIXTURE_NEW": manifest(image, IMAGE, key, 1800000000),
            "NU_FIXTURE_OLD": manifest(older, IMAGE, key, 1700000000),
            "NU_FIXTURE_ELSEWHERE": manifest(image, "https://files.example.net/fw/daylight-app.bin", key, 1800000001),
        }
        quoted = lambda text: "\n".join('    "' + line + '\\n"' for line in text.split("\n")[:-1])
        FIXTURE.write_text(
            "/* Made by tools/release.py fixtures: releases signed with a key made for the\n"
            "   tests and thrown away. Not for editing. */\n"
            "#pragma once\n#include <stdint.h>\n\n"
            f"enum {{ NU_FIXTURE_SIZE = {size} }};\n"
            "/* The image the releases name: byte i is (i * 7 + 3) & 255, then a firmware\n"
            "   header written over it by nu_fixture_image(). */\n"
            "static const uint8_t nu_fixture_key[65] = {\n" + c_bytes(public_point(key)) + "\n};\n"
            + "".join(f"static const char {name}[] =\n{quoted(text)};\n" for name, text in texts.items()))
    print(f"Wrote {FIXTURE.relative_to(ROOT)}")


def keygen() -> None:
    if KEY.exists():
        print(f"The key is already there: {KEY}")
    else:
        new_key(KEY)
        print(f"Made the signing key: {KEY}\nKeep a copy somewhere safe. Without it, devices built with its public half take new firmware only over USB.")
    KEY_HEADER.write_text(
        "/* The public half of the key that signs releases (tools/release.py keygen).\n"
        "   Firmware built with it takes an update over Wi-Fi only when the private\n"
        "   half, kept on the release computer, signed it. */\n"
        "#pragma once\n#include <stdint.h>\n\n"
        "static const uint8_t update_key[65] = {\n" + c_bytes(public_point(KEY)) + "\n};\n")
    print(f"Wrote {KEY_HEADER.relative_to(ROOT)}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--key", type=Path, default=KEY, help="the signing key (default: .update-key.pem in the project folder, ignored by git)")
    parser.add_argument("--emodot", action="store_true", help="use the public EMO-Dot feed for make, publish or look")
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("keygen")
    making = actions.add_parser("make")
    making.add_argument("image", type=Path)
    making.add_argument("out", type=Path)
    actions.add_parser("publish").add_argument("image", type=Path, help="firmware image, or with --emodot a prepared pair directory")
    looking = actions.add_parser("look")
    looking.add_argument("url")
    looking.add_argument("--gh-token", action="store_true", help="send the token of the gh command, for a private repository")
    looking.add_argument("--token-file", type=Path, help="send the token kept in this file, as a device would")
    actions.add_parser("fixtures")
    args = parser.parse_args()
    try:
        if args.emodot and args.action not in ("make", "publish", "look"):
            raise ReleaseError("--emodot is only for make, publish and look.")
        if args.action == "keygen":
            keygen()
        elif args.action == "fixtures":
            fixtures()
        elif args.action == "look":
            if args.emodot and (args.gh_token or args.token_file):
                raise ReleaseError("EMO-Dot uses a public feed without credentials.")
            token = args.token_file.read_text().strip() if args.token_file else None
            if args.gh_token:
                token = subprocess.run(["gh", "auth", "token"], capture_output=True, text=True, check=True).stdout.strip()
            look(args.url, token, emodot=args.emodot)
        elif args.emodot and args.action == "publish":
            publish_emodot(args.image, args.key)
        else:
            if not args.key.exists():
                raise ReleaseError(f"There is no signing key at {args.key}: run release.py keygen.")
            if args.action == "make":
                fields = make(args.image, args.out, args.key, emodot=args.emodot)
                print(f"Wrote Daylight {fields['version']} build {fields['build']} to {args.out}")
            else:
                publish(args.image, args.key)
    except (OSError, ReleaseError) as error:
        raise SystemExit(str(error)) from None


if __name__ == "__main__":
    main()
