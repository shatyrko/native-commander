#!/bin/bash
# One command that builds everything, runs the tests, measures with 100,000 files and prints one block
# of results:
#   linux/test.sh [number of files]
# The files are made in the folder for temporary files (TMPDIR) and removed at the end. On a desktop a
# window opens for a few seconds; QT_QPA_PLATFORM=offscreen measures without one.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
count="${1:-100000}"
export PATH="$PATH:$HOME/.cargo/bin"

if [ "$(uname -s)" != Linux ]; then
    echo "This script is for Linux. On macOS run macos/test.sh." >&2
    exit 1
fi
missing=""
for tool in cargo cmake ninja c++; do
    command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
if [ -n "$missing" ]; then
    cat >&2 <<HELP
Not found:$missing. Please install a C++ compiler, CMake, Ninja, Rust 1.85, libarchive and Qt 6.8 or newer:
  Debian 13, Ubuntu 25.04  sudo apt install g++ cmake ninja-build cargo libarchive-dev qt6-base-dev qt6-pdf-dev qt6-multimedia-dev qt6-wayland
  Fedora                   sudo dnf install gcc-c++ cmake ninja-build cargo libarchive-devel qt6-qtbase-devel qt6-qtpdf-devel qt6-qtmultimedia-devel qt6-qtwayland
  Arch                     sudo pacman -S --needed gcc cmake ninja rust libarchive qt6-base qt6-webengine qt6-multimedia qt6-wayland
HELP
    exit 1
fi
if [ -z "${QT_QPA_PLATFORM:-}${WAYLAND_DISPLAY:-}${DISPLAY:-}" ]; then
    echo "There is no screen, so the window is drawn in memory only." >&2
    export QT_QPA_PLATFORM=offscreen
fi

echo "Building ..." >&2
(cd "$root" && cargo build --release --locked --package nc-bench) >&2
cmake -S "$here" -B "$here/build" -G Ninja -DCMAKE_BUILD_TYPE=Release >&2
cmake --build "$here/build" >&2
echo "Testing ..." >&2
(cd "$root" && cargo test --quiet --locked --workspace) >&2
ctest --test-dir "$here/build" --output-on-failure >&2

system="$(sed -n 's/^PRETTY_NAME="\(.*\)"/\1/p' /etc/os-release)"
processor="$(sed -n 's/^model name.*: //p' /proc/cpuinfo | head -n 1)"
"$root/scripts/measure.sh" linux "$count" "$here/build/native-commander" \
    "$system, ${processor:-unknown processor}, $(nproc) cores
$(rustc --version | cut -d ' ' -f 1,2), test folder on $(stat -f -c %T "${TMPDIR:-/tmp}")"
