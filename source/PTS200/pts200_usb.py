#!/usr/bin/env python3
"""Control the PTS200 firmware over its USB CDC port."""

import argparse
import json
import os
import secrets
import struct
import sys
import time
import zlib
from pathlib import Path

import serial
from serial.tools import list_ports


class ProtocolError(RuntimeError):
    pass


def find_port():
    ports = [
        port.device
        for port in list_ports.comports()
        if (port.vid, port.pid) == (0xCAFE, 0x4001) and port.product in ("PTS200 Control", "PTS200 Diagnostics", "PTS200 Heat Logger")
    ]
    if len(ports) != 1:
        raise ProtocolError("Expected one PTS200 USB port. Select a port with --port.")
    return ports[0]


class PTS200:
    def __init__(self, port=None, timeout=4.0):
        self.timeout = timeout
        self.request_id = secrets.randbelow(0xFFFFFFFF)
        self.connection = serial.Serial(
            baudrate=115200, timeout=0.1, write_timeout=1, exclusive=True if os.name == "posix" else None
        )
        self.connection.port = port or find_port()
        self.connection.rts = False
        self.connection.dtr = True

    def __enter__(self):
        self.connection.open()
        return self

    def __exit__(self, *_):
        self.connection.close()

    def _exchange(self, method, params=None):
        self.request_id = self.request_id % 0xFFFFFFFF + 1
        request = {"jsonrpc": "2.0", "id": self.request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.connection.write(json.dumps(request).encode("ascii") + b"\n")
        deadline = time.monotonic() + self.timeout
        line = bytearray()
        while time.monotonic() < deadline:
            fragment = self.connection.read_until(b"\n", 512)
            line.extend(fragment)
            if len(line) > 16384:
                raise ProtocolError("Oversized JSON-RPC response")
            if not fragment.endswith(b"\n"):
                continue
            response = json.loads(line) if line.startswith(b"{") else None
            line.clear()
            if response and response.get("id") == self.request_id and response.get("jsonrpc") == "2.0":
                if "error" in response:
                    raise ProtocolError(response["error"]["message"])
                return response["result"]
        raise ProtocolError("No matching JSON-RPC response")

    def info(self):
        return self._exchange("info")

    def status(self):
        return self._exchange("status")

    def settings(self):
        return self._exchange("settings")

    def set(self, name, value):
        return self._exchange("set", {"name": name, "value": value})

    def setting(self, index, value=None):
        if value is None:
            return self._exchange("settings.get", {"index": index})
        return self._exchange("settings.set", {"index": index, "value": value})

    def heat_trace(self, run=None):
        samples = []
        while True:
            params = {"offset": len(samples)}
            if run is not None:
                params["run"] = run
            page = self._exchange("heat-trace", params)
            samples.extend(page["samples"])
            if len(samples) >= page["total"]:
                return samples
            if page["next"] != len(samples) or not page["samples"]:
                raise ProtocolError("Incomplete heater trace")

    def heat_runs(self):
        return self._exchange("heat-runs")["runs"]

    def motion(self):
        return self._exchange("motion")

    def press(self, button, hold=False):
        if button not in {"plus", "minus", "center"}:
            raise ValueError("button must be plus, minus or center")
        return self._exchange("press", {"button": button, "hold": hold})

    def screen(self):
        metadata = self._exchange("screen")
        pixels = bytearray()
        for chunk in metadata.pop("chunks", []):
            offset, data = chunk.split()
            if int(offset) != len(pixels):
                raise ProtocolError("Missing or out-of-order display chunk")
            pixels.extend(bytes.fromhex(data))
        width, height = metadata.get("width"), metadata.get("height")
        if metadata.get("format") != "mono-page-lsb" or (width, height) != (128, 64) or len(pixels) != width * height // 8:
            raise ProtocolError("Incomplete or unsupported display frame")
        return metadata, bytes(pixels)

    def reboot(self):
        return self._exchange("reboot")

    def bootloader(self):
        return self._exchange("bootloader")


def screen_png(metadata, pixels, scale=1):
    """Render the last logical OLED frame, upright even in left-handed mode."""
    width, height = metadata["width"], metadata["height"]
    inverted = metadata["inverted"]
    rows = bytearray()
    for y in range(height):
        row = b"\0" + b"".join(
            (b"\xff" if bool(pixels[(y // 8) * width + x] & (1 << (y % 8))) != inverted else b"\0") * scale
            for x in range(width)
        )
        rows.extend(row * scale)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", width * scale, height * scale, 8, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="USB CDC port, autodetected when only one is present")
    parser.add_argument("--timeout", type=float, default=4.0, help="reply timeout in seconds")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("info", help="identify the device and protocol version")
    commands.add_parser("status", help="read tip, handle, voltage and heater status")
    indexed = commands.add_parser("setting", help="read or write an IronOS setting by index")
    indexed.add_argument("index", type=int)
    indexed.add_argument("value", nargs="?", type=int)
    commands.add_parser("settings", help="read supported settings")
    setting = commands.add_parser("set", help="save a setting")
    setting.add_argument("name", choices=("pd_volts", "power_limit_w", "heat_logging"))
    setting.add_argument("value", type=int)
    trace = commands.add_parser("heat-trace", help="read the saved warm-up samples")
    trace.add_argument("--run", type=int)
    commands.add_parser("heat-runs", help="list saved heating attempts")
    commands.add_parser("motion", help="read the accelerometer axes")
    commands.add_parser("reboot", help="restart IronOS")
    commands.add_parser("bootloader", help="restart into ESP32-S2 ROM download mode")
    press = commands.add_parser("press", help="press an IronOS button")
    press.add_argument("button", choices=("plus", "minus", "center"))
    press.add_argument("--hold", action="store_true", help="send a long press")
    screen = commands.add_parser("screen", help="save an OLED screenshot as PNG")
    screen.add_argument("output", type=Path)
    screen.add_argument("--scale", type=int, choices=range(1, 9), default=1)
    args = parser.parse_args()

    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    try:
        with PTS200(args.port, args.timeout) as device:
            if args.command == "press":
                result = device.press(args.button, args.hold)
            elif args.command == "heat-trace":
                result = device.heat_trace(args.run)
            elif args.command == "setting":
                result = device.setting(args.index, args.value)
            elif args.command == "set":
                result = device.set(args.name, args.value)
            elif args.command == "screen":
                result, pixels = device.screen()
                args.output.write_bytes(screen_png(result, pixels, args.scale))
                result["file"] = str(args.output)
            else:
                result = getattr(device, args.command.replace("-", "_"))()
        print(json.dumps(result, indent=2))
    except (ProtocolError, OSError, ValueError) as exc:
        print(f"PTS200: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
