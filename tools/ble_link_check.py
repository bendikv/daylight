#!/usr/bin/env python3
"""Check the CoreS3 phone link from a computer that has Bluetooth LE.

On the CoreS3 open Bluetooth and choose "Let a phone connect" (or run
`daylightctl.py --port PORT ble show`), then start this script. It plays the
part of the phone: it connects, reads the Daylight message, sends one, waits
for it to come back as a live update, and reads the battery level, model and
firmware version. Needs the `bleak` package.
"""
import argparse
import asyncio
import os
import sys

SERVICE = "a8ff0001-6bb5-4ab4-bc17-8921e0745dc3"
MESSAGE = "a8ff0002-6bb5-4ab4-bc17-8921e0745dc3"
BATTERY = "00002a19-0000-1000-8000-00805f9b34fb"
MODEL = "00002a24-0000-1000-8000-00805f9b34fb"
FIRMWARE = "00002a26-0000-1000-8000-00805f9b34fb"


async def check(name, timeout, expected_model=None):
    from bleak import BleakClient, BleakScanner

    def wanted(device, advertisement):
        return (advertisement.local_name or device.name or "").startswith(name)

    device = await BleakScanner.find_device_by_filter(wanted, timeout=timeout)
    if device is None:
        print(f"No device advertising as {name}*. Is the phone link visible?")
        return False
    updates = asyncio.Queue()
    async with BleakClient(device, timeout=timeout) as client:
        offered = {service.uuid.lower() for service in client.services}
        model = bytes(await client.read_gatt_char(MODEL)).decode("ascii", "replace")
        if expected_model is not None and model != expected_model:
            print(f"Unexpected model {model!r}; expected {expected_model!r}.")
            return False
        before = bytes(await client.read_gatt_char(MESSAGE))
        await client.start_notify(MESSAGE, lambda _, data: updates.put_nowait(bytes(data)))
        sent = b"link " + os.urandom(3).hex().encode()
        await client.write_gatt_char(MESSAGE, sent, response=True)
        try:
            echoed = await asyncio.wait_for(updates.get(), 5)
        except asyncio.TimeoutError:
            echoed = b""
        after = bytes(await client.read_gatt_char(MESSAGE))
        battery = bytes(await client.read_gatt_char(BATTERY))
        firmware = bytes(await client.read_gatt_char(FIRMWARE)).decode("ascii", "replace")
        await client.stop_notify(MESSAGE)
    results = {
        "service": SERVICE in offered,
        "read": len(before) > 0,
        "write": after == sent,
        "live_update": echoed == sent,
        "battery": len(battery) == 1 and battery[0] <= 100,
        "identity": bool(model) and bool(firmware),
    }
    print(f"name={device.name} model={model} firmware={firmware} battery={battery[0] if battery else '?'}%")
    print(f"first_message={before.decode('ascii', 'replace')!r} sent={sent.decode()!r}")
    print(" ".join(f"{key}={'ok' if value else 'FAILED'}" for key, value in results.items()))
    return all(results.values())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--name", default="Daylight-", help="Start of the advertised name")
    parser.add_argument("--expect-model", help="Require this exact model before exchanging messages")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()
    try:
        import bleak  # noqa: F401
    except ImportError:
        sys.exit("Install bleak first: python3 -m pip install bleak")
    sys.exit(0 if asyncio.run(check(args.name, args.timeout, args.expect_model)) else 1)


if __name__ == "__main__":
    main()
