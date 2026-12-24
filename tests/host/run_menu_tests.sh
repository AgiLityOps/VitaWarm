#!/usr/bin/env bash
# Builds the real menu source for this computer and runs the menu tests.
# Usage: tests/host/run_menu_tests.sh [menu-source-folder]   (set CXX to choose a compiler)
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$(cd "${1:-$here/../../menu/src}" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Every SDK header becomes an empty file; menu_shim.h has the declarations.
sed -n 's/^#include <\(psp2.*\|paf\.h\|taihen\.h\)>$/\1/p' "$src"/*.cpp "$src"/*.h | sort -u | while read -r header; do
    mkdir -p "$work/$(dirname "$header")"
    : > "$work/$header"
done

"${CXX:-c++}" -std=gnu++11 -O1 -g -Wall -Wextra -Wno-unused-function -I"$here" -I"$work" -I"$src" \
    "$here/test_menu.cpp" -o "$work/test_menu" -pthread
"$work/test_menu"
