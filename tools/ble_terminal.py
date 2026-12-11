#!/usr/bin/env python3
"""Terminal for the espnow-bridge over Bluetooth LE (Nordic UART Service).

    pip3 install bleak
    python3 tools/ble_terminal.py        # quit: Ctrl-C

Keystrokes go straight to the bridge, which handles echo, line editing and
history, so this behaves like `screen` on a serial port.
"""

import asyncio
import os
import sys
import termios
import tty

from bleak import BleakClient, BleakScanner

NAME = "espnow-bridge"
NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # we write here
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # bridge notifies here
CTRL_C = b"\x03"


async def main():
    print(f"Scanning for {NAME}...")
    device = await BleakScanner.find_device_by_name(NAME, timeout=10)
    if device is None:
        sys.exit(f"{NAME} not found. Is the bridge powered and running the terminal firmware?")

    loop = asyncio.get_running_loop()
    done = asyncio.Event()
    outgoing = asyncio.Queue()

    def on_disconnect(_client):
        loop.call_soon_threadsafe(done.set)

    def on_notify(_char, data):
        sys.stdout.buffer.write(data)
        sys.stdout.flush()

    def on_stdin():
        data = os.read(fd, 1024)
        if not data or CTRL_C in data:
            done.set()
        else:
            outgoing.put_nowait(data)

    async def writer():
        while True:
            data = await outgoing.get()
            chunk = client.mtu_size - 3
            for i in range(0, len(data), chunk):
                await client.write_gatt_char(NUS_RX, data[i : i + chunk], response=False)

    async with BleakClient(device, disconnected_callback=on_disconnect) as client:
        print(f"Connected to {NAME}. Ctrl-C to quit.\r")
        await client.start_notify(NUS_TX, on_notify)

        fd = sys.stdin.fileno()
        saved = termios.tcgetattr(fd)
        tty.setraw(fd)
        loop.add_reader(fd, on_stdin)
        write_task = asyncio.create_task(writer())
        try:
            await done.wait()
        finally:
            loop.remove_reader(fd)
            write_task.cancel()
            termios.tcsetattr(fd, termios.TCSADRAIN, saved)

        if not client.is_connected:
            print("\nDisconnected by the bridge.")


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
