#!/usr/bin/env python3
"""A Bluetooth LE device for the CoreS3 to connect to, played by a Mac.

It advertises as "Daylight peer" with one service that holds a text value
which can be read, written and watched. While it runs, open Bluetooth on the
CoreS3, choose "Find devices" and connect to it. Each change the CoreS3 makes
is printed here. Needs macOS with the `pyobjc-framework-CoreBluetooth`
package (installed together with `bleak`).
"""
import argparse
import sys
import time

SERVICE = "7d2e0001-52a1-4c8e-9b63-0f4a6e1c22d4"
VALUE = "7d2e0002-52a1-4c8e-9b63-0f4a6e1c22d4"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seconds", type=float, default=120.0, help="How long to stay available")
    parser.add_argument("--name", default="Daylight peer")
    parser.add_argument("--secure", action="store_true", help="Require an encrypted link for the fixture value")
    args = parser.parse_args()
    try:
        import CoreBluetooth as CB
        import Foundation
        import objc
    except ImportError:
        sys.exit("This fixture needs macOS and: python3 -m pip install pyobjc-framework-CoreBluetooth")

    def push(peer, manager):
        data = Foundation.NSData.dataWithBytes_length_(peer.value, len(peer.value))
        manager.updateValue_forCharacteristic_onSubscribedCentrals_(data, peer.characteristic, None)

    class Peer(Foundation.NSObject):
        def init(self):
            self = objc.super(Peer, self).init()
            self.value = b"peer ready"
            self.characteristic = None
            return self

        def peripheralManagerDidUpdateState_(self, manager):
            if manager.state() != CB.CBManagerStatePoweredOn:
                print(f"bluetooth state={manager.state()}", flush=True)
                return
            properties = (CB.CBCharacteristicPropertyRead | CB.CBCharacteristicPropertyWrite |
                          CB.CBCharacteristicPropertyNotify)
            permissions = CB.CBAttributePermissionsReadable | CB.CBAttributePermissionsWriteable
            if args.secure:
                permissions |= (CB.CBAttributePermissionsReadEncryptionRequired |
                                CB.CBAttributePermissionsWriteEncryptionRequired)
            self.characteristic = CB.CBMutableCharacteristic.alloc().initWithType_properties_value_permissions_(
                CB.CBUUID.UUIDWithString_(VALUE), properties, None, permissions)
            service = CB.CBMutableService.alloc().initWithType_primary_(CB.CBUUID.UUIDWithString_(SERVICE), True)
            service.setCharacteristics_([self.characteristic])
            manager.addService_(service)

        def peripheralManager_didAddService_error_(self, manager, service, error):
            if error is not None:
                print(f"service error={error}", flush=True)
                return
            manager.startAdvertising_({CB.CBAdvertisementDataLocalNameKey: args.name,
                                       CB.CBAdvertisementDataServiceUUIDsKey: [CB.CBUUID.UUIDWithString_(SERVICE)]})
            print(f"advertising name={args.name!r}", flush=True)

        def peripheralManager_didReceiveReadRequest_(self, manager, request):
            request.setValue_(Foundation.NSData.dataWithBytes_length_(self.value, len(self.value)))
            manager.respondToRequest_withResult_(request, CB.CBATTErrorSuccess)
            print(f"read value={self.value!r}", flush=True)

        def peripheralManager_didReceiveWriteRequests_(self, manager, requests):
            for request in requests:
                self.value = bytes(request.value())
                print(f"written value={self.value!r}", flush=True)
            manager.respondToRequest_withResult_(requests[0], CB.CBATTErrorSuccess)
            push(self, manager)

        def peripheralManager_central_didSubscribeToCharacteristic_(self, manager, central, characteristic):
            print("watching=1", flush=True)
            push(self, manager)

        def peripheralManager_central_didUnsubscribeFromCharacteristic_(self, manager, central, characteristic):
            print("watching=0", flush=True)

    peer = Peer.alloc().init()
    manager = CB.CBPeripheralManager.alloc().initWithDelegate_queue_(peer, None)
    deadline = time.monotonic() + args.seconds
    loop = Foundation.NSRunLoop.currentRunLoop()
    try:
        while time.monotonic() < deadline:
            loop.runUntilDate_(Foundation.NSDate.dateWithTimeIntervalSinceNow_(0.2))
    except KeyboardInterrupt:
        pass
    manager.stopAdvertising()
    print("stopped", flush=True)


if __name__ == "__main__":
    main()
