#!/bin/bash
# Builds the core and the app: macos/build/NativeCommander.app and target/release/nc-bench.
#   macos/build.sh              for the processor of this Mac
#   macos/build.sh --universal  one app for Apple silicon and Intel, to give to others
#   macos/build.sh --core       only the part in Rust, for the processor of this Mac
# Installs nothing. If a tool is missing, it says which one and how to get it.
set -euo pipefail

only_core=""
case "$*" in
"") architectures="$(uname -m)" ;;
--core)
    architectures="$(uname -m)"
    only_core=yes
    ;;
--universal) architectures="arm64 x86_64" ;;
*)
    echo "Usage: macos/build.sh [--universal | --core]" >&2
    exit 2
    ;;
esac

here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
app="$here/build/NativeCommander.app"
core="$here/build/core/libnative_commander.a"
# rustup puts cargo here, also when the shell was started before that.
export PATH="$PATH:$HOME/.cargo/bin"
# The oldest macOS that the app supports, for the Rust part too.
export MACOSX_DEPLOYMENT_TARGET=14.0

missing=""
need() {
    missing="$missing
  - $1
      $2"
}

# The name that Rust gives to a Mac with this processor.
rust_target() {
    case "$1" in
    arm64) echo aarch64-apple-darwin ;;
    *) echo "$1-apple-darwin" ;;
    esac
}

# Is version $1 at least version $2? Compares the first two numbers.
at_least() {
    local have_major have_minor want_major want_minor
    IFS=. read -r have_major have_minor _ <<<"$1.0"
    IFS=. read -r want_major want_minor _ <<<"$2.0"
    [ "$have_major" -gt "$want_major" ] ||
        { [ "$have_major" -eq "$want_major" ] && [ "$have_minor" -ge "$want_minor" ]; }
}

check_tools() {
    if [ "$(uname -s)" != Darwin ]; then
        echo "This script is for macOS. On Linux run linux/test.sh." >&2
        exit 1
    fi
    if ! at_least "$(sw_vers -productVersion)" 14.0; then
        need "macOS 14 or newer (this is $(sw_vers -productVersion))" "System Settings > General > Software Update"
    fi

    # Without the tools, `swift` is a stand-in that opens an install window, so ask xcode-select first.
    if ! xcode-select -p >/dev/null 2>&1; then
        need "Xcode command line tools" "xcode-select --install"
    else
        local swift_version
        swift_version="$(swift --version 2>/dev/null | sed -n 's/.*Swift version \([0-9.]*\).*/\1/p' | head -n 1)"
        if ! at_least "${swift_version:-0.0}" 6.0; then
            need "Swift 6 or newer (found: ${swift_version:-none})" "update Xcode or its command line tools in System Settings > General > Software Update"
        fi
    fi

    local wanted rust host architecture target
    wanted="$(sed -n 's/^rust-version = "\(.*\)"/\1/p' "$root/Cargo.toml")"
    if ! command -v cargo >/dev/null 2>&1; then
        need "Rust $wanted or newer" "see https://rustup.rs, or: brew install rust"
    else
        rust="$(rustc --version | cut -d ' ' -f 2)"
        if ! at_least "$rust" "$wanted"; then
            need "Rust $wanted or newer (found: $rust)" "rustup update stable, or: brew upgrade rust"
        fi
        host="$(rustc -vV | sed -n 's/^host: //p')"
        if [ "$host" != "$(rust_target "$(uname -m)")" ]; then
            need "Rust for this processor (found: $host on $(uname -m))" "use a terminal that does not run under Rosetta, and install Rust there"
        fi
        for architecture in $architectures; do
            target="$(rust_target "$architecture")"
            if [ "$target" = "$host" ] || [ -d "$(rustc --print target-libdir --target "$target")" ]; then
                continue
            fi
            need "Rust for $target" "rustup target add $target   (Rust from Homebrew cannot do this; use https://rustup.rs)"
        done
    fi

    if [ -n "$missing" ]; then
        echo "Please install first:$missing" >&2
        exit 1
    fi
}

# Joins the files for every processor into one. $1 is the result.
join() {
    local result="$1"
    shift
    mkdir -p "$(dirname "$result")"
    if [ $# -eq 1 ]; then
        cp "$1" "$result"
    else
        lipo -create "$@" -output "$result"
    fi
}

build() {
    local architecture target programs built_for
    # The paths may contain spaces, so they are kept as the list of arguments.
    set --
    for architecture in $architectures; do
        target="$(rust_target "$architecture")"
        echo "Building the core (Rust, $architecture) ..." >&2
        (cd "$root" && cargo build --release --locked --package nc-ffi --target "$target") >&2
        set -- "$@" "$root/target/$target/release/libnative_commander.a"
    done
    join "$core.new" "$@"
    if cmp -s "$core.new" "$core"; then
        rm "$core.new"
    else
        mv "$core.new" "$core"
    fi
    (cd "$root" && cargo build --release --locked --package nc-bench) >&2
    if [ -n "$only_core" ]; then
        echo "$core"
        exit
    fi

    # One after the other: building both at once needs all of Xcode, not only the command line tools.
    set --
    for architecture in $architectures; do
        echo "Building the app (Swift, $architecture) ..." >&2
        programs="$(cd "$here" && swift build --configuration release --arch "$architecture" --show-bin-path)"
        # The Swift package does not notice a new core, so a program older than the core is linked again.
        if [ "$core" -nt "$programs/NativeCommander" ]; then
            rm -f "$programs/NativeCommander"
        fi
        (cd "$here" && swift build --configuration release --arch "$architecture") >&2
        set -- "$@" "$programs/NativeCommander"
    done

    rm -rf "$app"
    mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
    cp "$here/Info.plist" "$app/Contents/Info.plist"
    cp "$here/AppIcon.icns" "$app/Contents/Resources/AppIcon.icns"
    join "$app/Contents/MacOS/NativeCommander" "$@"
    built_for="$(lipo -archs "$app/Contents/MacOS/NativeCommander")"
    for architecture in $architectures; do
        case " $built_for " in
        *" $architecture "*) ;;
        *)
            echo "The app does not contain the part for $architecture, only: $built_for" >&2
            exit 1
            ;;
        esac
    done
    echo "Built for: $built_for" >&2
    # Signed for this Mac only, without a developer account.
    codesign --force --sign - "$app" >&2
}

check_tools
build
echo "$app"
