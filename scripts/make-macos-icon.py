#!/usr/bin/env python3
"""Draws macos/AppIcon.icns from the icon of the Linux package. Needs rsvg-convert (librsvg).

The result is in the repository, so this is only for a change of the icon. On macOS the rounded square
takes 824 of 1024 points and has rounder corners; macOS 26 puts a gray box around other shapes.
"""

import struct
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parent.parent
pictures = root / "linux" / "packaging"
BODY = 112  # The rounded square in the drawing, which begins at 8, 8.
SIDE = BODY * 1024 / 824
START = 8 - (SIDE - BODY) / 2

# The kinds of an icns file that hold a PNG: the size in pixels, and whether it is shown small.
KINDS = [
    (b"icp4", 16, True), (b"ic11", 32, True), (b"icp5", 32, True), (b"ic12", 64, True),
    (b"ic07", 128, False), (b"ic13", 256, False), (b"ic08", 256, False), (b"ic14", 512, False),
    (b"ic09", 512, False), (b"ic10", 1024, False),
]


def draw(size, small):
    drawing = pictures / ("native-commander-small.svg" if small else "native-commander.svg")
    text = drawing.read_text()
    for old, new in [
        ('viewBox="0 0 128 128"', f'viewBox="{START:.3f} {START:.3f} {SIDE:.3f} {SIDE:.3f}"'),
        ('height="112" rx="24"', 'height="112" rx="25.2"'),
        ('height="110.5" rx="23.25"', 'height="110.5" rx="24.45"'),
        ("V96a24 24 0 0 1-24 24H32a24 24 0 0 1-24-24Z",
         "V94.8a25.2 25.2 0 0 1-25.2 25.2H33.2a25.2 25.2 0 0 1-25.2-25.2Z"),
    ]:
        assert text.count(old) == 1, f"{drawing.name} has changed: {old}"
        text = text.replace(old, new)
    command = ["rsvg-convert", "--width", str(size), "--height", str(size)]
    return subprocess.run(command, input=text.encode(), capture_output=True, check=True).stdout


def main():
    parts = b""
    for kind, size, small in KINDS:
        picture = draw(size, small)
        parts += kind + struct.pack(">I", len(picture) + 8) + picture
    result = root / "macos" / "AppIcon.icns"
    result.write_bytes(b"icns" + struct.pack(">I", len(parts) + 8) + parts)
    print(f"{result.relative_to(root)}: {result.stat().st_size // 1024} KiB")


main()
