#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
tool="${PSP2CXML_TOOL:-}"
if [[ -z "$tool" ]]; then
    tool=$(command -v psp2cxml-tool || command -v psp2cxml || true)
fi
if [[ ! -x "$tool" ]]; then
    echo "psp2cxml-tool not found${tool:+ at $tool}. Install psp2cxml-tool on PATH or set PSP2CXML_TOOL to its full path." >&2
    exit 1
fi
cd "$root/resource"
"$tool" ./vitawarm.xml
ls -l vitawarm.rco
