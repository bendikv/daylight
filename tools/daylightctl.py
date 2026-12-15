#!/usr/bin/env python3
"""Read Daylight status, set its clock, and retrieve recordings over USB."""

import argparse
import base64
import binascii
from datetime import datetime
import os
from pathlib import Path
import re
import sys
import tempfile
import time
import zlib

MEMO = re.compile(r"N[0-9]{7}\.WAV")
DEVICE_FLASH_BYTES = 16 * 1024 * 1024
OFFICIAL_UPDATE = "https://raw.githubusercontent.com/bendikv/daylight/updates/daylight-update.txt"
EMODOT_UPDATE = "https://raw.githubusercontent.com/bendikv/daylight/emodot-updates/daylight-update.txt"


class DeviceError(Exception):
    pass


def responses(port, idle_timeout=5.0):
    """Yield protocol lines while ignoring ESP-IDF logs on the same USB console."""
    buf = bytearray()
    deadline = time.monotonic() + idle_timeout
    while True:
        if time.monotonic() >= deadline:
            raise DeviceError("No complete reply from Daylight. Check the USB port and installed firmware.")
        line_end = buf.find(b"\n")
        if line_end < 0:
            if len(buf) > 8192:
                raise DeviceError("Unterminated USB response. Reconnect and try again.")
            buf.extend(port.read(min(4096, max(1, port.in_waiting))))
            continue
        line = bytes(buf[:line_end]).rstrip(b"\r")
        del buf[:line_end + 1]
        if not line.startswith(b"DL "):
            continue
        try:
            message = line[3:].decode("ascii")
        except UnicodeDecodeError as exc:
            raise DeviceError("Corrupt USB response.") from exc
        if message.startswith("ERR "):
            raise DeviceError(f"Daylight reported: {message[4:]}")
        deadline = time.monotonic() + idle_timeout
        yield message


def request(port, command):
    port.reset_input_buffer()
    port.write((command + "\n").encode("utf-8"))
    return responses(port)


def netupdate(port, words, token_file=None, wait=time.sleep):
    """Updates over Wi-Fi. Returns the device's last word on how it stands."""
    def ask(command):
        reply = next(request(port, command))
        if not reply.startswith("NETUPDATE "):
            raise DeviceError("Unexpected netupdate reply.")
        return reply

    command = " ".join(["netupdate"] + words)
    source = command.removeprefix("netupdate source ")
    if source in ("official", OFFICIAL_UPDATE, EMODOT_UPDATE):
        # Confirm both the layout and the board before clearing any saved token.
        layout = next(request(port, "update"))
        slots = re.match(r"UPDATE running=(ota_[01]) .*?\bother=(ota_[01]):", layout)
        if not slots or slots[1] == slots[2]:
            raise DeviceError("The official Wi-Fi feed requires two OTA slots. A single-slot EMO-Dot needs a USB upgrade first.")
        boards = [part for part in layout.split() if part.startswith("board=")]
        if boards and boards != ["board=emodot"]:
            raise DeviceError("Unrecognized update board. Source and token unchanged.")
        feed = EMODOT_UPDATE if boards else OFFICIAL_UPDATE
        if source not in ("official", feed):
            raise DeviceError("That feed is for a different board. Use 'netupdate source official'. Source and token unchanged.")
        # A source change on the same host normally retains the private token.
        if "token=none" not in ask("netupdate token none").split():
            raise DeviceError("Could not confirm the old update token was cleared. Source unchanged.")
        return ask("netupdate source " + feed)

    if words[:1] == ["token"] and len(words) == 1:
        # The token is typed or read here, never given on the command line, where it would be kept in the shell's history.
        if token_file:
            token = token_file.read_text().strip()
        else:
            import getpass
            token = getpass.getpass("Token (not shown): ").strip()
        if not re.fullmatch(r"[!-~]{1,255}", token):
            raise DeviceError("A token is up to 255 letters, digits and signs, without spaces.")
        return ask("netupdate token " + token)
    if not re.fullmatch(r"netupdate( check| install| reinstall| cancel| token none| source (none|https?://[!-~]{4,193}))?", command):
        raise DeviceError("Use: netupdate, netupdate source official, netupdate source URL, netupdate source none, netupdate token, netupdate token none, "
                          "netupdate check, netupdate install, netupdate reinstall or netupdate cancel.")
    reply = ask(command)
    busy = {"check": "state=checking", "install": "state=downloading", "reinstall": "state=downloading"}.get(words[0] if words else "")
    for _ in range(1200):  # at most ten minutes
        if not busy or not reply.startswith("NETUPDATE " + busy):
            break
        wait(0.5)
        reply = ask("netupdate")
    return reply


def send_update(port, image, progress=None):
    """Send firmware to the copy that is not running. Returns the device's last line."""
    if len(image) < 65536 or image[0] != 0xE9:
        raise DeviceError("That is not a firmware image.")
    port.reset_input_buffer()
    port.write(f"update begin {len(image)}\n".encode("ascii"))
    replies = responses(port, idle_timeout=20)
    ready = re.fullmatch(r"UPDATE ready frame=([0-9]{2,4})", next(replies))
    if not ready:
        raise DeviceError("Unexpected reply to the update.")
    frame, sent, again = int(ready.group(1)), 0, 0
    while sent < len(image):
        piece = image[sent:sent + frame]
        port.write(piece + zlib.crc32(piece).to_bytes(4, "little"))
        reply = next(replies)
        if reply == f"UPDATE got {sent + len(piece)}":
            sent += len(piece)
            if progress:
                progress(sent, len(image))
        elif reply == f"UPDATE again {sent}" and again < 20:
            again += 1
        else:
            raise DeviceError(f"Unexpected reply during the update: {reply[:100]}")
    done = next(replies)
    if not done.startswith("UPDATE done "):
        raise DeviceError(f"Unexpected end of the update: {done[:100]}")
    return done


def recordings(port):
    files = []
    for line in request(port, "files"):
        if line == "END files":
            return sorted(files)
        if line.startswith("FILE ") and MEMO.fullmatch(line[5:]):
            files.append(line[5:])
        else:
            raise DeviceError(f"Unexpected file list reply: {line[:100]}")


def export(port, name, dest):
    if os.path.lexists(dest):
        raise FileExistsError(f"Destination already exists: {dest}")
    size = checksum = 0
    # Keep the temporary file on the same filesystem as the destination.
    temp_path = None
    try:
        with tempfile.NamedTemporaryFile(dir=dest.parent, prefix=".daylight-", delete=False) as output:
            temp_path = Path(output.name)
            replies = request(port, f"get {name}")
            if next(replies) != f"BEGIN {name}":
                raise DeviceError("The device did not start the requested recording.")
            for line in replies:
                if line.startswith("END "):
                    match = re.fullmatch(r"END ([0-9]{1,10}) ([0-9A-Fa-f]{8})", line)
                    if not match or (int(match[1]), int(match[2], 16)) != (size, checksum):
                        raise DeviceError("Transfer length or CRC32 mismatch. Retry the export.")
                    break
                if not line.startswith("DATA "):
                    raise DeviceError("Invalid recording transfer. Retry the export.")
                try:
                    chunk = base64.b64decode(line[5:], validate=True)
                except binascii.Error as exc:
                    raise DeviceError("Corrupt recording data. Retry the export.") from exc
                if not 1 <= len(chunk) <= 384 or size + len(chunk) > DEVICE_FLASH_BYTES:
                    raise DeviceError("Invalid recording data length.")
                output.write(chunk)
                size += len(chunk)
                checksum = zlib.crc32(chunk, checksum)
            else:
                raise DeviceError("The device stopped before sending the transfer checksum.")
            output.flush()
            os.fsync(output.fileno())
        # Publishing via a hard link is atomic and also rejects a destination
        # created by another process between the existence check and this call.
        if os.name == "nt":
            os.rename(temp_path, dest)  # Windows rename rejects existing targets.
        else:
            os.link(temp_path, dest)
    finally:
        if temp_path is not None:
            temp_path.unlink(missing_ok=True)
    return size, checksum


def screen(port):
    """Return the dimensions and RGB888 pixels the device is showing."""
    replies = request(port, "screen")
    match = re.fullmatch(r"SCREEN ([0-9]{1,4}) ([0-9]{1,4}) rle565", next(replies))
    if not match:
        raise DeviceError("The device did not start a screen transfer.")
    width, height = int(match[1]), int(match[2])
    packed = bytearray()
    checksum = 0
    for line in replies:
        if line.startswith("END "):
            done = re.fullmatch(r"END ([0-9]{1,10}) ([0-9A-Fa-f]{8})", line)
            if not done or (int(done[1]), int(done[2], 16)) != (len(packed), checksum):
                raise DeviceError("Screen length or CRC32 mismatch. Retry.")
            break
        if not line.startswith("DATA "):
            raise DeviceError("Invalid screen transfer. Retry.")
        chunk = base64.b64decode(line[5:], validate=True)
        packed += chunk
        checksum = zlib.crc32(chunk, checksum)
    else:
        raise DeviceError("The device stopped before sending the screen checksum.")
    rgb = bytearray()
    for i in range(0, len(packed) - 2, 3):
        value = packed[i + 1] | packed[i + 2] << 8
        red, green, blue = value >> 11, value >> 5 & 63, value & 31
        rgb += bytes((red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2)) * packed[i]
    if len(rgb) != width * height * 3:
        raise DeviceError("Screen data does not fill the display.")
    return width, height, bytes(rgb)


def write_png(path, width, height, rgb):
    def chunk(kind, data):
        body = kind + data
        return len(data).to_bytes(4, "big") + body + zlib.crc32(body).to_bytes(4, "big")
    rows = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    header = width.to_bytes(4, "big") + height.to_bytes(4, "big") + bytes((8, 2, 0, 0, 0))
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def read_png(path):
    """Read an 8-bit RGB or RGBA PNG without interlacing, as the simulator writes."""
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise DeviceError(f"{path} is not a PNG file.")
    at, packed, width, height, channels = 8, b"", 0, 0, 0
    while at < len(data):
        size = int.from_bytes(data[at:at + 4], "big")
        kind, body = data[at + 4:at + 8], data[at + 8:at + 8 + size]
        at += size + 12
        if kind == b"IHDR":
            width, height = int.from_bytes(body[:4], "big"), int.from_bytes(body[4:8], "big")
            if body[8] != 8 or body[9] not in (2, 6) or body[12]:
                raise DeviceError(f"{path}: only 8-bit RGB or RGBA PNG files can be compared.")
            channels = 3 if body[9] == 2 else 4
        elif kind == b"IDAT":
            packed += body
    raw = zlib.decompress(packed)
    stride = width * channels
    rows, previous = [], bytes(stride)
    for y in range(height):
        kind, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            left = line[i - channels] if i >= channels else 0
            up = previous[i]
            corner = previous[i - channels] if i >= channels else 0
            if kind == 1:
                line[i] = (line[i] + left) & 255
            elif kind == 2:
                line[i] = (line[i] + up) & 255
            elif kind == 3:
                line[i] = (line[i] + (left + up) // 2) & 255
            elif kind == 4:
                guess = left + up - corner
                nearest = min((abs(guess - left), 0, left), (abs(guess - up), 1, up), (abs(guess - corner), 2, corner))[2]
                line[i] = (line[i] + nearest) & 255
        previous = bytes(line)
        rows.append(b"".join(previous[x * channels:x * channels + 3] for x in range(width)))
    return width, height, b"".join(rows)


def differing_pixels(width, height, shown, expected, ignored):
    """Count pixels whose colours differ after both are reduced to the panel's RGB565."""
    def panel(rgb, i):
        return rgb[i] >> 3, rgb[i + 1] >> 2, rgb[i + 2] >> 3
    count, first = 0, None
    for y in range(height):
        for x in range(width):
            if any(left <= x < left + wide and top <= y < top + tall for left, top, wide, tall in ignored):
                continue
            i = (y * width + x) * 3
            if panel(shown, i) != panel(expected, i):
                count += 1
                first = first or (x, y)
    return count, first


def area_arg(value):
    if not re.fullmatch(r"[0-9]{1,3}(,[0-9]{1,3}){3}", value):
        raise argparse.ArgumentTypeError("Use X,Y,WIDTH,HEIGHT.")
    return tuple(int(part) for part in value.split(","))


def time_arg(value):
    if not re.fullmatch(r"(?:[01][0-9]|2[0-3]):[0-5][0-9]", value):
        raise argparse.ArgumentTypeError("Use 24-hour time in HH:MM format.")
    return value


def name_arg(value):
    name = value.upper()
    if not MEMO.fullmatch(name):
        raise argparse.ArgumentTypeError("Use a recording name such as N0000001.WAV.")
    return name


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="USB serial port, e.g. /dev/cu.usbmodem101")
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("status", help="Show live device status")
    actions.add_parser("audio-test", help="Check the speaker acoustically using two tones and the onboard mic")
    checks = actions.add_parser("check", help="Run a device qualification check")
    checks.add_argument("stage", choices=("card","sd","sd-index","memo-mix","sd-rate","sd-files","files","wifi","radio","guest","programs","launcher","network","core","journeys","home","sd-pin","ble","keyboard","statusbar","system","lock","cat","netupdate","lang","browser-scroll","browser-viewer","browser-slide"))
    checks.add_argument("hold", nargs="?", choices=("hold",), help="With lock: leave the device locked with the check's PIN, 2580, until unlock or restart")
    bluetooth=actions.add_parser("ble",help="Drive Bluetooth: on, off, scan, near, connect N, tree, read N, show, status ...")
    bluetooth.add_argument("words",nargs="+")
    browser = actions.add_parser("browser", help="Show browser status or open, save, or reopen a page")
    browser.add_argument("words", nargs="*")
    actions.add_parser("install-counter",help="Add Pocket Counter to an unused SD package directory")
    phone=actions.add_parser("phone",help="Run the over-the-air file transfer fixture with a phone")
    phone.add_argument("operation",choices=("start","status","stop"))
    levels = actions.add_parser("memo-level", help="Measure a saved WAV on the device and return only signal statistics")
    levels.add_argument("name", type=name_arg)
    clock = actions.add_parser("sync-clock", help="Set the device clock to this computer's local date and time")
    clock.add_argument("--time", type=time_arg, metavar="HH:MM", help="Set this time and leave the date as it is")
    utc = actions.add_parser("tls-clock", help="Read the UTC clock used to check HTTPS certificates")
    utc.add_argument("--set-from-host", action="store_true", help="Set UTC from this computer when Internet time is unavailable")
    shot = actions.add_parser("screenshot", help="Save what the display shows as a PNG, and optionally compare it")
    shot.add_argument("destination", type=Path, help="Output PNG path")
    shot.add_argument("--open", type=int, metavar="ID", help="Open this app first")
    shot.add_argument("--expect", type=Path, metavar="PNG", help="A matching-size PNG, such as a simulator screenshot, to compare with")
    shot.add_argument("--ignore", type=area_arg, action="append", default=[], metavar="X,Y,W,H",
                      help="An area left out of the comparison, such as the clock; repeatable")
    many = actions.add_parser("screens", help="Open each app that has an app-NNN.png in a folder and compare the display with it")
    many.add_argument("expected", type=Path, help="Folder of simulator screenshots named app-NNN.png")
    many.add_argument("--save", type=Path, metavar="DIR", help="Keep what the display showed, under the same names")
    many.add_argument("--ignore", type=area_arg, action="append", default=None, metavar="X,Y,W,H",
                      help="An area left out; by default the right of the header with the status icons, 208,0,112,42")
    many.add_argument("--strict", action="store_true", help="Fail when any screen differs")
    new = actions.add_parser("update", help="Show which copy of the firmware runs; with a file, install it in the other copy and restart into it on trial; --back returns to the other copy")
    new.add_argument("image", nargs="?")
    new.add_argument("--back", action="store_true", help="Choose the other copy for the next start and restart")
    new.add_argument("--stay", action="store_true", help="Do not restart after installing")
    faults = actions.add_parser("crashes", help="List the restarts that ended in a fault, newest first; 'clear' forgets them")
    faults.add_argument("words", nargs="*")
    fault = actions.add_parser("crash-test", help="End this start in a fault on purpose, to see it recorded: null, assert or hang")
    fault.add_argument("kind", choices=["null", "assert", "hang"])
    pin = actions.add_parser("lock", help="Say whether a PIN is set and whether the device is locked; 'now' locks it")
    pin.add_argument("words", nargs="*")
    opener = actions.add_parser("unlock", help="Open a locked device with its PIN; a wrong PIN counts as one on the screen does")
    opener.add_argument("pin")
    pet = actions.add_parser("cat", help="Show the cat's state. 'do NAME' starts an activity (swish wash tummy eat poop claws peek sneeze rub sleep yarn down, plus butterfly star knead box leaf brush on EMO-Dot) or a request (hungry bored lonely). 'say NAME' plays a sound (meow trill purr sneeze crunch scratch)")
    pet.add_argument("words", nargs="*")
    news = actions.add_parser("notice", help="Show a line of news at the foot of the display; start it with ! for a warning")
    news.add_argument("text")
    wifi_update = actions.add_parser("netupdate", help="Manage Wi-Fi updates for CoreS3 and dual-slot EMO-Dot.",
                                     description="Use 'source official' to clear the saved update token and select Daylight's "
                                                 "public feed for this device. Use 'source URL' for a custom feed or 'source none' to remove it.")
    wifi_update.add_argument("words", nargs="*", help="source official|URL|none, token [none], check, install, reinstall or cancel")
    wifi_update.add_argument("--token-file", type=Path, help="With token: read it from this file instead of asking")
    home_style = actions.add_parser("home-style", help="Show or choose the Home: scenic (landscape, then shelves of apps) or cards (clock card and pages of tiles)")
    home_style.add_argument("style", nargs="?", choices=["scenic", "cards"])
    language = actions.add_parser("lang", help="Show or set Settings > Language: en (English) or ru (Russian)")
    language.add_argument("language", nargs="?", choices=["en", "ru"])
    awake = actions.add_parser("awake", help="Show or set Settings > Stay awake (the display stays lit while USB is connected)")
    awake.add_argument("state", nargs="?", choices=["on", "off"])
    actions.add_parser("pmu", help="Read the power chip's status registers and what pin 0 (audio clock, green light) is doing")
    idle = actions.add_parser("standby", help="Report display and sleep counters, or turn the display off for N seconds ('N sleep' also lets the processor sleep, dropping USB meanwhile)")
    idle.add_argument("words", nargs="*")
    perf = actions.add_parser("perf", help="Report drawing times and memory: no words, 'bench', 'swipe', or 'open ID'")
    perf.add_argument("words", nargs="*")
    actions.add_parser("list", help="List saved recordings")
    get = actions.add_parser("export", help="Save a recording and verify its byte count and CRC32")
    get.add_argument("name", type=name_arg)
    get.add_argument("destination", type=Path, help="New output file path")
    args = parser.parse_args(argv)
    try:
        import serial
    except ImportError:
        parser.exit(1, "PySerial is required. Install it with python3 -m pip install pyserial.\n")
    try:
        port = serial.Serial(port=None, baudrate=115200, timeout=0.15, write_timeout=3)
        # Deasserting DTR while macOS asserts RTS on open resets the native ESP USB bridge.
        port.dtr = True
        port.rts = False
        port.port = args.port
        with port:
            if args.action == "status":
                reply = next(request(port, "status"))
                if not reply.startswith("STATUS "):
                    raise DeviceError(f"Unexpected status reply: {reply[:100]}")
                print(reply[7:])
            elif args.action == "install-counter":
                port.reset_input_buffer()
                port.write(b"install counter\n")
                reply=next(responses(port,idle_timeout=45))
                print(reply)
                if not reply.startswith("INSTALL ok "):
                    raise DeviceError("Sample installation did not complete.")
            elif args.action == "phone":
                reply=next(request(port,f"phone {args.operation}"))
                print(reply)
                if not reply.startswith("PHONE ok "):
                    raise DeviceError("Phone qualification request failed.")
            elif args.action == "ble":
                command="ble "+" ".join(args.words)
                if len(command)>47 or not command.isascii() or "\n" in command or "\r" in command:
                    raise DeviceError("Bluetooth command is too long for the console.")
                reply=next(request(port,command))
                print(reply)
                if not reply.startswith("BLE "):
                    raise DeviceError("Unexpected Bluetooth reply.")
            elif args.action == "browser":
                command = " ".join(["browser"] + args.words)
                query = " ".join(args.words[1:])
                is_query = (args.words[:1] == ["query"] and query and query.isprintable()
                            and len(query.encode("utf-8")) <= 383)
                if not is_query and not re.fullmatch(
                    r"browser( sample| mark| save| open [!-~]{1,383}| saved P[0-9A-F]{7}\.DLW| reveal [0-9]{1,2}"
                    r"| view (?:[0-9]{1,2}|back)| swipe (?:left|right))?", command
                ):
                    raise DeviceError("Use: browser, browser open URL, browser query WORDS, browser sample, browser mark, "
                                      "browser save, browser saved KEY, browser reveal N, browser view N/back or browser swipe left/right.")
                reply = next(request(port, command))
                if not reply.startswith("BROWSER "):
                    raise DeviceError("Unexpected browser reply.")
                print(reply)
            elif args.action == "screenshot":
                if args.open is not None:
                    reply = next(request(port, f"open {args.open}"))
                    if not reply.startswith("OPEN ok "):
                        raise DeviceError("The app did not open.")
                    time.sleep(0.6)
                width, height, rgb = screen(port)
                write_png(args.destination, width, height, rgb)
                print(f"Saved {args.destination} ({width}x{height})")
                if args.expect:
                    wide, tall, wanted = read_png(args.expect)
                    if (wide, tall) != (width, height):
                        raise DeviceError(f"{args.expect} is {wide}x{tall}, not {width}x{height}.")
                    count, first = differing_pixels(width, height, rgb, wanted, args.ignore)
                    print(f"SCREEN {'same' if not count else 'differs'} pixels={count}" + (f" first={first[0]},{first[1]}" if count else ""))
                    if count:
                        raise DeviceError("The display does not match the expected picture.")
            elif args.action == "screens":
                pictures = sorted(path for path in args.expected.glob("app-[0-9][0-9][0-9].png"))
                if not pictures:
                    raise DeviceError(f"No app-NNN.png pictures in {args.expected}.")
                ignored = [(208, 0, 112, 42)] if args.ignore is None else args.ignore
                if args.save:
                    args.save.mkdir(parents=True, exist_ok=True)
                same = 0
                for picture in pictures:
                    number = int(picture.stem[4:])
                    try:
                        opened = next(request(port, f"open {number}")).startswith("OPEN ok ")
                    except DeviceError:
                        opened = False
                    if not opened:
                        print(f"SCREEN app={number} did not open")
                        continue
                    time.sleep(0.6)
                    width, height, rgb = screen(port)
                    if args.save:
                        write_png(args.save / picture.name, width, height, rgb)
                    wide, tall, wanted = read_png(picture)
                    if (wide, tall) != (width, height):
                        raise DeviceError(f"{picture} is {wide}x{tall}, not {width}x{height}.")
                    count, first = differing_pixels(width, height, rgb, wanted, ignored)
                    same += not count
                    print(f"SCREEN app={number} {'same' if not count else 'differs'} pixels={count}" +
                          (f" first={first[0]},{first[1]}" if count else ""))
                next(request(port, "open 1"))
                print(f"SCREENS same={same} of={len(pictures)}")
                if args.strict and same != len(pictures):
                    raise DeviceError("Some screens do not match the expected pictures.")
            elif args.action == "update":
                if args.back and args.image:
                    raise DeviceError("Use: update, update FILE, or update --back.")
                if args.back:
                    print(next(request(port, "update back")))
                elif args.image:
                    with open(args.image, "rb") as source:
                        image = source.read()
                    shown = [-1]

                    def progress(sent, total):
                        tenth = sent * 10 // total
                        if tenth != shown[0]:
                            shown[0] = tenth
                            print(f"{tenth * 10}%", flush=True)
                    print(send_update(port, image, progress))
                if (args.back or args.image) and not args.stay:
                    print(next(request(port, "update restart")))
                elif not args.image:
                    reply = next(request(port, "update"))
                    if not reply.startswith("UPDATE "):
                        raise DeviceError("Unexpected update reply.")
                    print(reply)
            elif args.action == "crashes":
                if args.words not in ([], ["clear"]):
                    raise DeviceError("Use: crashes, or crashes clear.")
                for line in request(port, " ".join(["crashes"] + args.words)):
                    if line == "END crashes":
                        break
                    if not line.startswith(("CRASHES ", "CRASH ")):
                        raise DeviceError(f"Unexpected crash list reply: {line[:100]}")
                    print(line)
            elif args.action == "crash-test":
                if next(request(port, "crash test " + args.kind)) != "CRASH test":
                    raise DeviceError("Unexpected crash test reply.")
                print("The device is restarting. Read the record with: crashes")
            elif args.action == "lock":
                if args.words not in ([], ["now"]):
                    raise DeviceError("Use: lock, or lock now.")
                reply = next(request(port, " ".join(["lock"] + args.words)))
                if not reply.startswith("LOCK "):
                    raise DeviceError("Unexpected lock reply.")
                print(reply)
            elif args.action == "unlock":
                if not re.fullmatch(r"[0-9]{4,8}", args.pin):
                    raise DeviceError("A PIN is 4 to 8 digits.")
                print(next(request(port, "unlock " + args.pin)))
            elif args.action == "cat":
                command = " ".join(["cat"] + args.words)
                if not re.fullmatch(r"cat( (do|say) [a-z]{2,9})?", command):
                    raise DeviceError("Use: cat, cat do NAME, or cat say NAME.")
                reply = next(request(port, command))
                if not reply.startswith("CAT "):
                    raise DeviceError("Unexpected cat reply.")
                print(reply)
            elif args.action == "notice":
                text = args.text.strip()
                if not text or len(text.encode("utf-8")) > 60 or any(ord(c) < 32 or ord(c) == 127 for c in text):
                    raise DeviceError("A notice is one line of at most 60 bytes.")
                print(next(request(port, "notice " + text)))
            elif args.action == "netupdate":
                print(netupdate(port, args.words, args.token_file))
            elif args.action == "home-style":
                reply = next(request(port, "home style " + args.style if args.style else "home style"))
                if reply not in ("HOME style=scenic", "HOME style=cards"):
                    raise DeviceError("Unexpected home style reply.")
                print(reply)
            elif args.action == "lang":
                reply = next(request(port, "lang " + args.language if args.language else "lang"))
                if reply not in ("LANG en", "LANG ru"):
                    raise DeviceError("Unexpected lang reply.")
                print(reply)
            elif args.action == "awake":
                reply = next(request(port, "awake " + args.state if args.state else "awake"))
                if not reply.startswith("AWAKE "):
                    raise DeviceError("Unexpected awake reply.")
                print(reply)
            elif args.action == "pmu":
                reply = next(request(port, "pmu"))
                if not reply.startswith("PMU "):
                    raise DeviceError("Unexpected pmu reply.")
                print(reply)
            elif args.action == "standby":
                command = " ".join(["standby"] + args.words)
                if not re.fullmatch(r"standby( [0-9]{1,3}( sleep)?)?", command):
                    raise DeviceError("Use: standby, standby N, or standby N sleep.")
                reply = next(request(port, command))
                if not reply.startswith("STANDBY "):
                    raise DeviceError("Unexpected standby reply.")
                print(reply)
            elif args.action == "perf":
                command = " ".join(["perf"] + args.words)
                if not re.fullmatch(r"perf( bench| swipe| open [0-9]{1,3})?", command):
                    raise DeviceError("Use: perf, perf bench, perf swipe, or perf open ID.")
                reply = next(request(port, command))
                print(reply)
                if not reply.startswith("PERF "):
                    raise DeviceError("Unexpected perf reply.")
            elif args.action == "check":
                port.reset_input_buffer()
                if args.hold and args.stage != "lock":
                    raise DeviceError("Only the lock check can hold.")
                port.write(f"check {args.stage}{' hold' if args.hold else ''}\n".encode("ascii"))
                replies=responses(port,idle_timeout=60)
                reply=next(replies)
                while reply.startswith("PROGRESS "):
                    print(reply,flush=True)
                    reply=next(replies)
                print(reply)
                if not reply.startswith("CHECK ok "):
                    raise DeviceError("Device check did not pass.")
            elif args.action == "audio-test":
                reply = next(request(port, "audio-test"))
                if not reply.startswith("AUDIO "):
                    raise DeviceError(f"Unexpected audio-test reply: {reply[:100]}")
                print(reply)
                fields = set(reply.split())
                if not {"mic=ok", "speaker=ok"}.issubset(fields):
                    raise DeviceError("Audio path test did not complete successfully.")
                if not any(field.startswith("acoustic=") for field in fields):
                    raise DeviceError("This firmware reports audio transfers only. Acoustic checks require Daylight 0.2.0 or later.")
                if "acoustic=ok" not in fields:
                    raise DeviceError("The onboard microphone did not confirm both speaker tones.")
            elif args.action == "memo-level":
                reply = next(request(port, f"level {args.name}"))
                if not reply.startswith("LEVEL "):
                    raise DeviceError(f"Unexpected signal-level reply: {reply[:100]}")
                print(reply[6:])
            elif args.action == "sync-clock":
                # Without --time the date goes too: Home shows it. Firmware from before that takes the time alone.
                stamp = args.time or datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                try:
                    reply = next(request(port, f"clock {stamp}"))
                except DeviceError as exc:
                    if args.time or "commands:" not in str(exc):
                        raise
                    stamp = stamp[11:16]
                    reply = next(request(port, f"clock {stamp}"))
                if reply != "OK clock":
                    raise DeviceError("Clock update was not acknowledged.")
                print(f"Device clock set to {stamp}.")
            elif args.action == "tls-clock":
                command = f"tls-clock set {int(time.time())}" if args.set_from_host else "tls-clock"
                reply = next(request(port, command))
                if not reply.startswith("TLS CLOCK "):
                    raise DeviceError("Unexpected UTC clock reply.")
                print(reply)
            elif args.action == "list":
                print("\n".join(recordings(port)) or "No recordings.")
            else:
                size, checksum = export(port, args.name, args.destination)
                print(f"Saved {args.destination} ({size} bytes, CRC32 {checksum:08x}).")
    except (OSError, DeviceError) as exc:
        parser.exit(1, f"daylightctl: {exc}\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
