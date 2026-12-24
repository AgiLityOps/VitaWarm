#!/usr/bin/env bash
# Builds the real kernel source for this computer and runs the regression tests.
# Usage: tests/host/run_tests.sh [kernel-source.c]   (set CC to choose a compiler)
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src="${1:-$here/../../kernel/src/vitawarm_v1_5_0.c}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

barrier='^[[:space:]]*asm volatile("d[ms]b sy" ::: "memory");$'
count=$(grep -c "$barrier" "$src" || true)
if [[ "$count" -ne 10 ]]; then
    echo "expected 10 ARM barrier lines in $src, found $count" >&2
    exit 1
fi
grep -v "$barrier" "$src" > "$work/kernel_under_test.c"

# Every SDK header the source includes becomes an empty file; shim.h has the declarations.
sed -n 's/^#include <\(.*\)>$/\1/p' "$src" | while read -r header; do
    mkdir -p "$work/$(dirname "$header")"
    : > "$work/$header"
done

"${CC:-cc}" -std=gnu11 -O1 -Wall -I"$here" -I"$work" "$here/test_v1_5.c" -o "$work/test_v1_5"
"$work/test_v1_5"
