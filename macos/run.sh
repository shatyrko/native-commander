#!/bin/bash
# Builds the app if needed and opens it:   macos/run.sh [folder]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
folder="${1:-$HOME}"
if ! folder="$(cd "$folder" 2>/dev/null && pwd)"; then
    echo "This folder cannot be opened: $1" >&2
    exit 1
fi
app="$("$here/build.sh")"
open -n "$app" --args "$folder"
