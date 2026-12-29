#!/bin/bash
# One command that builds everything, measures it with 100,000 files and prints one block of results:
#   macos/test.sh [number of files]
# The files are made in the folder for temporary files and removed at the end. A window opens for a few
# seconds.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
count="${1:-100000}"
export PATH="$PATH:$HOME/.cargo/bin"

app="$("$here/build.sh")"

memory="$(($(sysctl -n hw.memsize) / 1073741824))"
swift="$(swift --version 2>/dev/null | sed -n 's/.*Swift version \([0-9.]*\).*/\1/p' | head -n 1)"
"$root/scripts/measure.sh" macos "$count" "$app/Contents/MacOS/NativeCommander" \
    "macOS $(sw_vers -productVersion), $(sysctl -n machdep.cpu.brand_string), $(uname -m), $(sysctl -n hw.ncpu) cores, $memory GB
$(rustc --version | cut -d ' ' -f 1,2), Swift $swift"
