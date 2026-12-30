#!/bin/bash
# Proves that the AppImage runs on a system without Qt. Runs as root in a fresh container of Ubuntu,
# Debian or Fedora, from the root of the repository, for example:
#   docker run --rm -v "$PWD:/src:ro" fedora:latest /src/linux/packaging/check-appimage.sh
#
# A container has not even the libraries that every desktop has. The lists below are all that is added;
# an AppImage must not contain them, because they belong to the graphics driver, the fonts and the
# services of the system.
set -euo pipefail

appimage="${1:-$(cd "$(dirname "$0")/../.." && pwd)/NativeCommander-x86_64.AppImage}"
if [ ! -f /.dockerenv ] && [ -z "${CI:-}" ]; then
    echo "This installs packages, so run it only in a container; see the top of the file." >&2
    exit 1
fi

if command -v apt-get >/dev/null; then
    export DEBIAN_FRONTEND=noninteractive
    libraries=(libegl1 libgl1 libopengl0 libfontconfig1 libfreetype6 libx11-6 libx11-xcb1 libxcb1
        libwayland-client0 libdbus-1-3 libglib2.0-0)
    screens=(xvfb xauth weston)
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends "${libraries[@]}" fonts-dejavu-core >/dev/null
else
    libraries=(libglvnd-egl libglvnd-glx libglvnd-opengl fontconfig freetype libX11 libX11-xcb libxcb
        libwayland-client dbus-libs glib2)
    screens=(xorg-x11-server-Xvfb xorg-x11-xauth weston)
    dnf install -y -q --setopt=install_weak_deps=False "${libraries[@]}" dejavu-sans-fonts >/dev/null
fi

sed -n 's/^PRETTY_NAME="\(.*\)"/System: \1/p' /etc/os-release
echo "C library: $(ldd --version 2>&1 | head -n 1)"
echo "Added: ${libraries[*]}, a font"
if ldconfig -p | grep -q libQt6Core; then
    echo "This system has a Qt of its own, so the test would prove nothing." >&2
    exit 1
fi

# Everything that is loaded must be found, also what only the X11 and Wayland parts of Qt need.
export APPIMAGE_EXTRACT_AND_RUN=1 LANG=C.UTF-8
unpacked="$(mktemp -d)"
(cd "$unpacked" && "$appimage" --appimage-extract >/dev/null)
echo "Libraries that are not found:"
if find "$unpacked/squashfs-root/usr" -type f \( -name '*.so*' -o -name native-commander \) \
    -exec ldd {} \; 2>/dev/null | grep 'not found' | sort -u; then
    exit 1
fi
echo "  none"

folder="$(mktemp -d)"
for number in $(seq 1 3000); do
    : >"$folder/file $number.txt"
done
bench=("$appimage" --bench "$folder" --seconds 1)
echo "== Drawn in memory only"
QT_QPA_PLATFORM=offscreen "${bench[@]}"

# From here on the system is not bare any more: virtual screens for the X11 and Wayland parts of Qt.
if command -v apt-get >/dev/null; then
    apt-get install -y -qq --no-install-recommends "${screens[@]}" >/dev/null
else
    dnf install -y -q --setopt=install_weak_deps=False "${screens[@]}" >/dev/null
fi
echo "== A window on X11"
QT_QPA_PLATFORM=xcb xvfb-run -a -s '-screen 0 1280x900x24' "${bench[@]}"

echo "== A window on Wayland"
XDG_RUNTIME_DIR="$(mktemp -d)"
export XDG_RUNTIME_DIR
weston --backend=headless-backend.so --socket=test --idle-time=0 >"$XDG_RUNTIME_DIR/log" 2>&1 &
weston=$!
for _ in $(seq 50); do
    [ -S "$XDG_RUNTIME_DIR/test" ] && break
    sleep 0.1
done
status=0
WAYLAND_DISPLAY=test QT_QPA_PLATFORM=wayland "${bench[@]}" || status=$?
kill "$weston"
exit "$status"
