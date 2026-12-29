#!/bin/bash
# The part of linux/test.sh and macos/test.sh that is the same: makes the test folder, measures the core
# and the window with it, prints one block of results, and removes the folder.
#   scripts/measure.sh NAME COUNT WINDOW_PROGRAM DESCRIPTION
# This runs with the bash 3.2 of macOS too.
set -euo pipefail

name="$1"
count="$2"
window_program="$3"
description="$4"
root="$(cd "$(dirname "$0")/.." && pwd)"
bench="$root/target/release/nc-bench"

work="$(mktemp -d "${TMPDIR:-/tmp}/native-commander.XXXXXX")"
# shellcheck disable=SC2317 # The trap calls it.
clean_up() {
    # nc-bench removes only what it made, also when it was stopped halfway.
    local made
    for made in "$work"/nc-bench-*/files; do
        if [ -d "$made" ]; then
            "$bench" --remove "$made" || true
        fi
    done
    rmdir "$work" || echo "Please look at this folder and remove it yourself: $work" >&2
}
trap clean_up EXIT

folder="$("$bench" --dir "$work" --files "$count" --make-only)"
echo "Measuring the core ..." >&2
core="$("$bench" --use "$folder")"
echo "Measuring the window. This takes about 10 seconds; please leave it alone ..." >&2
failed=0
window="$("$window_program" --bench "$folder")" || failed=1

mkdir -p "$root/results"
result="$root/results/$name-$(date +%Y%m%d-%H%M%S).txt"
{
    echo "========== copy from here =========="
    echo "Native Commander $(git -C "$root" rev-parse --short HEAD 2>/dev/null || echo "(no commit)")"
    echo "$description"
    echo
    echo "$core"
    echo
    echo "$window"
    if [ "$failed" = 1 ]; then
        echo "The window benchmark failed; the reason is above this block."
    fi
    echo "========== to here =========="
} | tee "$result"
echo "Also saved in results/$(basename "$result")" >&2
exit "$failed"
