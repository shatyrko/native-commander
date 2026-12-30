#!/bin/bash
# Builds an AppImage that brings its own Qt, so that it runs on systems with an old Qt or none.
#
# Runs as root in a fresh Ubuntu 22.04 container, because a program runs only on systems whose C library
# is at least as new as the one it was built with. From the root of the repository:
#   docker run --rm -v "$PWD:/src" ubuntu:22.04 /src/linux/packaging/build-appimage.sh
# The result is NativeCommander-x86_64.AppImage in the root of the repository.
set -euo pipefail

qt_version=6.8.3
aqt_version=3.3.0
root="$(cd "$(dirname "$0")/../.." && pwd)"
work=/tmp/appimage
output="$root/NativeCommander-x86_64.AppImage"

if [ ! -f /.dockerenv ] && [ -z "${CI:-}" ]; then
    echo "This installs packages, so run it only in a container; see the top of the file." >&2
    exit 1
fi
mkdir -p "$work/tools"

echo "== Packages"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
packages=(
    # to build
    g++ cmake ninja-build cargo-1.85 rustc-1.85 python3-venv ca-certificates curl file patchelf
    libgl-dev libegl-dev libarchive-dev libglib2.0-dev
    # Qt loads these, and they are copied into the AppImage unless every desktop has them
    libfontconfig1 libfreetype6 libglib2.0-0 libdbus-1-3 libegl1 libgl1 libopengl0
    libxkbcommon0 libxkbcommon-x11-0 libx11-xcb1 libxcb-cursor0 libxcb-icccm4 libxcb-image0
    libxcb-keysyms1 libxcb-randr0 libxcb-render-util0 libxcb-shape0 libxcb-shm0 libxcb-sync1
    libxcb-xfixes0 libxcb-xinerama0 libxcb-xkb1
    libwayland-client0 libwayland-cursor0 libwayland-egl1
)
apt-get install -y -qq --no-install-recommends "${packages[@]}" >/dev/null

echo "== Qt $qt_version"
# The archives limit only Qt itself; the modules for PDF files and for WebP and TIFF come whole.
if [ ! -d "$work/qt" ]; then
    python3 -m venv "$work/venv"
    "$work/venv/bin/pip" install --quiet "aqtinstall==$aqt_version"
    (cd "$work" && venv/bin/aqt install-qt linux desktop "$qt_version" linux_gcc_64 \
        --archives qtbase qtsvg qtwayland icu --modules qtpdf qtimageformats --outputdir "$work/qt")
fi
qt="$work/qt/$qt_version/gcc_64"

echo "== Tools"
# Every tool has a fixed version and a fixed checksum.
fetch() {
    local file="$work/tools/$1" checksum="$2" url="https://github.com/$3"
    # A connection that hangs is given up and tried again.
    [ -f "$file" ] || curl -sSfL --connect-timeout 20 --max-time 180 --retry 4 --retry-all-errors \
        -o "$file" "$url"
    echo "$checksum  $file" | sha256sum --check --quiet
    chmod +x "$file"
}
fetch linuxdeploy-x86_64.AppImage \
    c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d \
    linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
fetch linuxdeploy-plugin-qt-x86_64.AppImage \
    15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724 \
    linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage
fetch appimagetool-x86_64.AppImage \
    ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0 \
    AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage
fetch runtime-x86_64 \
    2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d \
    AppImage/type2-runtime/releases/download/20251108/runtime-x86_64

echo "== Build"
export RUSTC=/usr/bin/rustc-1.85
cmake -S "$root/linux" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_PREFIX_PATH="$qt" -DCARGO=/usr/bin/cargo-1.85
cmake --build "$work/build"
rm -rf "$work/AppDir"
DESTDIR="$work/AppDir" cmake --install "$work/build" --strip

echo "== Bundle"
# There is no FUSE in a container, so the tools unpack themselves instead.
export APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$work/tools:$PATH" QMAKE="$qt/bin/qmake" LD_LIBRARY_PATH="$qt/lib"
# X11 is included by itself. Offscreen is for the benchmark, SVG for the icons of the desktop's theme.
export EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqoffscreen.so"
export EXTRA_QT_MODULES="svg;waylandclient"
# The bundler does not know these two folders. Without the first, Qt cannot open a window on Wayland;
# without the second, the window has no title bar on GNOME.
wayland=(wayland-shell-integration wayland-decoration-client)
mkdir -p "$work/AppDir/usr/plugins"
extra=()
for folder in "${wayland[@]}"; do
    cp -r "$qt/plugins/$folder" "$work/AppDir/usr/plugins/"
    extra+=(--deploy-deps-only "$work/AppDir/usr/plugins/$folder")
done
linuxdeploy-x86_64.AppImage --appdir "$work/AppDir" --plugin qt "${extra[@]}"
unset LD_LIBRARY_PATH
# Every desktop has a D-Bus library that fits its own services. The one of Ubuntu would also need parts
# of systemd that other systems do not have. Only these two libraries use the others in this list.
for name in libdbus-1 libsystemd libgcrypt libcap; do
    rm -f "$work/AppDir/usr/lib/$name".so.*
done
# The same is true of GLib, which connects servers with the GVfs of the system. A part of that is loaded into
# the program, and it needs a GLib that is not older. The rest of the list is there only for GLib.
for name in libglib-2.0 libgobject-2.0 libgmodule-2.0 libgthread-2.0 libgio-2.0 libffi libpcre libmount \
    libblkid libselinux; do
    rm -f "$work/AppDir/usr/lib/$name".so.*
done
# The bundler takes the library of Kerberos, which Qt's network part needs, but leaves out this small one
# that belongs to it. A minimal Debian does not have it.
cp -L /lib/x86_64-linux-gnu/libcom_err.so.2 "$work/AppDir/usr/lib/"
# The AppImage itself shows the large icon, not one of the small ones.
for name in native-commander.svg .DirIcon; do
    ln -sf usr/share/icons/hicolor/scalable/apps/native-commander.svg "$work/AppDir/$name"
done
appimagetool-x86_64.AppImage --no-appstream --runtime-file "$work/tools/runtime-x86_64" \
    "$work/AppDir" "$output"

echo "== Result"
(cd "$work/AppDir" && find . -type f -name '*.so*' | sort)
ls -lh "$output"
