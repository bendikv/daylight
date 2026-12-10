"""Opt-in HTTPS certificate-date check through the CoreS3 browser's USB CLI."""

import argparse
import math
import re
import subprocess
import sys
import time
from pathlib import Path


COMPANION = Path(__file__).resolve().parents[1] / "tools" / "daylightctl.py"
# Google's paired GTS Root R4 test hosts from CCADB case 00000666.
VALID_URL = "https://good.gtsr4.demosite.pki.goog/"
EXPIRED_URL = "https://expired.gtsr4.demosite.pki.goog/"


class CheckFailure(RuntimeError):
    pass


def cli(port, *words):
    result = subprocess.run(
        [sys.executable, "-B", str(COMPANION), "--port", port, *words],
        capture_output=True,
        text=True,
        timeout=12,
        check=False,
    )
    if result.returncode:
        raise CheckFailure(result.stderr.strip() or result.stdout.strip())
    return result.stdout.strip()


def fields(reply):
    # The browser message can contain arbitrary text. Only read metadata.
    header = reply.partition(" message=")[0]
    return dict(re.findall(r"(?:^| )([a-z_]+)=([^ ]+)", header))


def check_clock(port, timeout):
    deadline = time.monotonic() + timeout
    while True:
        reply = cli(port, "tls-clock")
        result = fields(reply)
        if result.get("state") == "synced":
            if not result.get("utc", "").isdigit():
                raise CheckFailure(f"The synchronized clock did not report a numeric UTC epoch. {reply}")
            difference = int(result["utc"]) - int(time.time())
            if abs(difference) > 30:
                raise CheckFailure(f"CoreS3 UTC differs from the host by {difference} seconds. {reply}")
            print(f"CoreS3 UTC differs from the host by {difference} seconds. {reply}", flush=True)
            return
        if time.monotonic() >= deadline:
            raise CheckFailure(f"No synchronized UTC clock. {reply}")
        time.sleep(0.5)


def browser_result(port, url, timeout):
    deadline = time.monotonic() + timeout
    reply = cli(port, "browser", "open", url)
    while fields(reply).get("state") == "working" and time.monotonic() < deadline:
        time.sleep(0.35)
        reply = cli(port, "browser")
    return reply


def check_valid(port, url, timeout):
    reply = browser_result(port, url, timeout)
    result = fields(reply)
    if result.get("state") != "page" or result.get("tls") != "verified" or int(result.get("lines", "0")) < 1:
        raise CheckFailure(f"The valid HTTPS page did not load with verification. {reply}")
    print(f"Accepted {url}. {reply}", flush=True)


def check_expired(port, url, timeout):
    reply = browser_result(port, url, timeout)
    result = fields(reply)
    if result.get("state") != "failed" or result.get("tls") != "expired":
        raise CheckFailure(f"The browser did not report an expired-certificate rejection. {reply}")
    print(f"Rejected the expired certificate at {url}. {reply}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="USB serial port for the CoreS3")
    parser.add_argument("--valid-url", default=VALID_URL)
    parser.add_argument("--expired-url", default=EXPIRED_URL)
    parser.add_argument("--timeout", type=float, default=45, help="Seconds allowed for each check")
    args = parser.parse_args()
    if not args.valid_url.startswith("https://") or not args.expired_url.startswith("https://"):
        parser.error("Both test URLs must use HTTPS.")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("Set a finite positive timeout.")

    try:
        check_clock(args.port, args.timeout)
        check_valid(args.port, args.valid_url, args.timeout)
        check_expired(args.port, args.expired_url, args.timeout)
        check_valid(args.port, args.valid_url, args.timeout)
    except (CheckFailure, subprocess.SubprocessError, ValueError) as error:
        parser.exit(1, f"HTTPS check failed. {error}\n")


if __name__ == "__main__":
    main()
