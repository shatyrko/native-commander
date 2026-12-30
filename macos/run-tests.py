#!/usr/bin/env python3
"""Runs the tests of the window on macOS. What is given to it goes on to `swift test`.

A test that stands still or takes the whole program down with it does not end the others: this prints where
it was, leaves it out, and goes on with the rest. Every line comes at once, not at the end.
"""

import os
import pty
import re
import select
import signal
import subprocess
import sys
import time

FOLDER = os.path.dirname(os.path.abspath(__file__))
PATIENCE = 60
ROUNDS = 15
LINE = re.compile(r"Test Case '-\[(\S+) (\S+)\]' (started|passed|failed)")


def descendants(process):
    listed = subprocess.run(["ps", "-axo", "pid=,ppid=,comm="], capture_output=True, text=True).stdout
    children = {}
    for line in listed.splitlines():
        pid, parent, name = line.split(None, 2)
        children.setdefault(int(parent), []).append((int(pid), name))
    found, open_ones = [], [process]
    while open_ones:
        for child in children.get(open_ones.pop(), []):
            found.append(child)
            open_ones.append(child[0])
    return found


def frames(thread):
    """The innermost calls of a thread, the last one at the end."""
    calls = [re.sub(r"^[ +!:|]*\d+ +", "", line) for line in thread.splitlines()[1:]]
    return "\n".join("    " + re.sub(r"  \[0x.*?\]", "", call)[:170] for call in calls[-40:])


def stop(process, test):
    """Shows what the main thread of the tests is doing, and every other one that this program has started. Ends
    them."""
    print(f"\n{test} stands still.", flush=True)
    for pid, name in descendants(process):
        if os.path.basename(name) != "xctest":
            continue
        told = subprocess.run(["sample", str(pid), "1"], capture_output=True, text=True).stdout
        graph = told.partition("Call graph:")[2].partition("Total number in stack")[0]
        for number, thread in enumerate(re.split(r"\n    (?=\d+ Thread_)", graph)[1:]):
            if number == 0 or "NativeCommander" in thread:
                print(f"  {thread.splitlines()[0][:150]}\n{frames(thread)}", flush=True)
        os.kill(pid, signal.SIGKILL)


def run(arguments, results):
    """One start of all tests that have no result yet. Returns its exit code."""
    known = "|".join(re.escape(test) + "$" for test in results)
    skipped = ["--skip-build", "--skip", known] if known else []
    ours, theirs = pty.openpty()
    process = subprocess.Popen(
        ["swift", "test", *arguments, *skipped], cwd=FOLDER, stdin=subprocess.DEVNULL, stdout=theirs, stderr=theirs
    )
    os.close(theirs)
    rest, test, since = "", None, 0.0
    while True:
        if select.select([ours], [], [], 1)[0]:
            try:
                data = os.read(ours, 1 << 16)
            except OSError:
                data = b""
            if not data:
                break
            *lines, rest = (rest + data.decode(errors="replace").replace("\r", "")).split("\n")
            for line in lines:
                print(line)
                told = LINE.search(line)
                if not told:
                    continue
                name = f"{told[1]}/{told[2]}"
                if told[3] == "started":
                    test, since = name, time.monotonic()
                else:
                    results[name] = told[3]
                    test = None
            sys.stdout.flush()
        if test and test not in results and time.monotonic() - since > PATIENCE:
            results[test] = "stood still"
            stop(process.pid, test)
            process.terminate()
    os.close(ours)
    code = process.wait()
    if test and test not in results:
        results[test] = "crashed"
        print(f"\n{test} has crashed.", flush=True)
    return code


results = {}
for _ in range(ROUNDS):
    before = len(results)
    code = run(sys.argv[1:], results)
    ended_early = any(results[test] in ("stood still", "crashed") for test in list(results)[before:])
    if not ended_early:
        break
wrong = {test: result for test, result in results.items() if result != "passed"}
print(f"\n{len(results)} tests, {len(wrong)} of them with a problem")
for test, result in wrong.items():
    print(f"  {test}: {result}")
sys.exit(1 if wrong else code)
