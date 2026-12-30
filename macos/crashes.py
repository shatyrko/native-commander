#!/usr/bin/env python3
"""Prints where programs of this project have crashed on this Mac, from the reports that macOS writes."""

import json
import pathlib
import time

FOLDER = pathlib.Path.home() / "Library/Logs/DiagnosticReports"
NAMES = ("xctest", "NativeCommander", "swiftpm")


def reports():
    return sorted(path for path in FOLDER.glob("*.ips") if path.name.startswith(NAMES))


def show(path):
    # The first line is a summary, and the report itself follows.
    report = json.loads(path.read_text().split("\n", 1)[1])
    images = report["usedImages"]
    print(f"{path.name}: {report.get('exception', {}).get('type')}, {report.get('asi', '')}")
    for frame in report["threads"][report.get("faultingThread", 0)]["frames"][:40]:
        image = images[frame["imageIndex"]].get("name", "?")
        place = f"{frame.get('sourceFile', '')}:{frame.get('sourceLine', '')}".strip(":")
        print(f"  {image}  {frame.get('symbol', hex(frame['imageOffset']))}  {place}")


# macOS writes a report some seconds after the crash.
for _ in range(20):
    if reports():
        break
    time.sleep(1)
for report in reports():
    show(report)
