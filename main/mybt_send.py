#!/usr/bin/env python3
"""Send a local file to a C5 running MyBT via a BLE GATT connection.
Install bleak with python3 -m pip install bleak (prefer a virtual environment).
This is the MyBT protocol, not standard Bluetooth OBEX.
"""
import argparse
import asyncio
import pathlib
import re
import struct
import zlib

SERVICE = '74f10001-2e4a-4c10-a11b-59424c425431'
CHAR = '74f10002-2e4a-4c10-a11b-59424c425431'
MAX_BYTES = 16 * 1024 * 1024


def valid_name(name):
    return (1 <= len(name) <= 64 and
            re.fullmatch(r'[A-Za-z0-9_. -]+', name) is not None and
            name[0] not in '. ' and name[-1] not in '. ')


async def transfer(path, pin, address):
    from bleak import BleakClient, BleakScanner
    if not path.is_file():
        raise ValueError('Choose an existing regular file')
    if not valid_name(path.name):
        raise ValueError('Use a 1-64 character ASCII filename; letters, digits, space, dot, dash, underscore only')
    size = path.stat().st_size
    if size > MAX_BYTES:
        raise ValueError('MyBT file size limit is 16 MiB')
    if not 100000 <= pin <= 999999:
        raise ValueError('Enter the six-digit MyBT receive code')
    print('Searching for MyBT receivers...')
    devices = await BleakScanner.discover(timeout=8, return_adv=True)
    matches = [d for d, adv in devices.values()
               if SERVICE in {x.lower() for x in adv.service_uuids}
               and (not address or d.address.lower() == address.lower())]
    if not matches:
        raise RuntimeError('No receiver found. Open MyBT and tap Receive file.')
    if len(matches) > 1:
        for d in matches:
            print(d.name or 'MyBT', d.address)
        raise RuntimeError('Multiple receivers; rerun with --address ADDRESS')
    async with BleakClient(matches[0], timeout=20) as client:
        # 20 bytes total always fits the default ATT MTU of 23, including BlueZ
        # versions that report the default MTU even after a larger negotiation.
        # Use a reported larger MTU only if available. C5 caps packets at 244.
        cap = min(244, max(20, client.mtu_size - 3))
        async def write(data):
            await client.write_gatt_char(CHAR, data, response=True)
        await write(bytes([1]) + struct.pack('<II', pin, size))
        name = path.name.encode('ascii')
        for off in range(0, len(name), cap - 1):
            await write(bytes([2]) + name[off:off + cap - 1])
        await write(bytes([3]))
        crc = 0
        sent = 0
        with path.open('rb') as source:
            while sent < size:
                data = source.read(min(cap - 1, size - sent))
                if not data:
                    raise IOError('Source file changed during transfer')
                await write(bytes([4]) + data)
                crc = zlib.crc32(data, crc)
                sent += len(data)
                if sent == size or sent // 4096 != (sent - len(data)) // 4096:
                    print(f'\r{sent}/{size} bytes', end='', flush=True)
        await write(bytes([5]) + struct.pack('<I', crc & 0xffffffff))
        print('\nReceiver acknowledged size and CRC. Saved to SD /btshare.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=pathlib.Path)
    parser.add_argument('pin', type=int, help='Code on receiving C5')
    parser.add_argument('--address', help='BLE address or macOS peripheral UUID')
    args = parser.parse_args()
    try:
        asyncio.run(transfer(args.file, args.pin, args.address))
    except (Exception, KeyboardInterrupt) as exc:
        print(f'\nTransfer failed: {exc}')
        raise SystemExit(1)


if __name__ == '__main__':
    main()
