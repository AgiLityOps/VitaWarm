#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
tool="${PSP2CXML_TOOL:-/tmp/vitawarm-v1.1-step2/build-tools/psp2cxml-tool-build/psp2cxml-tool}"
if [[ ! -x "$tool" ]]; then
    echo "psp2cxml-tool not found at $tool" >&2
    exit 1
fi
cd "$root/resource"
"$tool" ./vitawarm.xml
ls -l vitawarm.rco
