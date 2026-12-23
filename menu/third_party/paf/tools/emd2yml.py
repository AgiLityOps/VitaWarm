#!/usr/bin/env python3
"""Convert ScePaf-RE `.emd` stub descriptions into a `vita-libs-gen` NID database.

Sony's ARMLIBGEN derives an export's NID from a hash of `<mangled symbol name><library NID suffix>`
when the `.emd` file does not state an explicit `nidvalue`. ScePaf-RE only carries explicit values for
a small minority of exports, so this script reproduces that hash for the rest. Explicit `nidvalue`
entries always win.

The algorithm reimplements the behaviour documented by
https://github.com/Princess-of-Sleeping/vitasdk-paf-component (libpaf/emd2yml).

Usage: emd2yml.py <ScePaf-RE lib directory> <output yml path>
"""

from __future__ import annotations

import hashlib
import re
import struct
import sys
from pathlib import Path

# Module name -> libraries, mirroring how Sony ships the ScePaf modules.
# Only the modules we link against are emitted, which keeps stub generation fast.
MODULES = {
    "ScePaf": [
        "ScePafCommon",
        "ScePafThread",
        "ScePafAutoTestTty",
        "ScePafMisc",
        "ScePafLowlayer",
        "ScePafWidget",
        "ScePafStdc",
        "ScePafGraphics",
        "ScePafResource",
        "ScePafToplevel",
    ],
    "SceAppSettings": ["SceAppSettings"],
    "SceCommonGuiDialog": ["SceCommonGuiDialog"],
    "ScePafWebMapView": ["ScePafWebMapView"],
    "SceWebUIPlugin": ["SceWebUIPlugin"],
}


class Library:
    def __init__(self, name: str) -> None:
        self.name = name
        self.nid: str | None = None
        self.suffix = ""
        self.functions: list[tuple[str, str | None]] = []
        self.variables: list[tuple[str, str | None]] = []

    def set_entry_nid(self, kind: str, name: str, nid: str) -> None:
        entries = self.functions if kind == "function" else self.variables
        for pos, (entry_name, _entry_nid) in enumerate(entries):
            if entry_name == name:
                entries[pos] = (entry_name, nid)
                return


# `.emd` lines are `Library: <lib> <key>: <value> [<key>: <value>]`. Only a few keys matter to us.
RE_LIB = re.compile(r"^Library:\s+(\S+)\s+(.*)$")


def nid_of(name: str, suffix: str) -> str:
    """Hash `<name><suffix>` the way Sony's tools do (first 4 digest bytes, little endian)."""
    digest = hashlib.sha1((name + suffix).encode("utf-8")).digest()
    return f"0x{struct.unpack('<I', digest[:4])[0]:08X}"


def parse_emd(libraries: dict[str, Library], path: Path) -> None:
    """Merge one `.emd` file into `libraries` (keyed by library name)."""
    for raw_line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw_line.split("//", 1)[0].strip()  # Drop comments.
        match = RE_LIB.match(line)
        if match is None:
            continue

        name, rest = match.group(1), match.group(2)
        library = libraries.setdefault(name, Library(name))

        # `nidsuffix` is what the NID hash appends, and it must be known before entries are emitted.
        suffix = re.match(r'^nidsuffix:\s+"?([^"]*)"?$', rest)
        if suffix is not None:
            library.suffix = suffix.group(1)
            continue

        lib_nid = re.match(r"^libnamenid:\s+(0x[0-9A-Fa-f]+)$", rest)
        if lib_nid is not None:
            library.nid = lib_nid.group(1)
            continue

        entry = re.match(r"^(function|variable):\s+(\S+)(?:\s+nidvalue:\s+(0x[0-9A-Fa-f]+))?$", rest)
        if entry is not None:
            kind, symbol, nid = entry.group(1), entry.group(2), entry.group(3)
            if kind == "function":
                library.functions.append((symbol, nid))
            else:
                library.variables.append((symbol, nid))
            continue

        # Everything else (emd:, attr:, version:, stubfile:) is irrelevant.


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(f"usage: {argv[0]} <ScePaf-RE lib directory> <output yml path>", file=sys.stderr)
        return 2

    lib_dir = Path(argv[1])
    out_path = Path(argv[2])

    lines: list[str] = ["version: 2", "firmware: 3.60", "modules:"]
    total = 0
    mismatched = 0

    for module, lib_names in MODULES.items():
        libraries: dict[str, Library] = {}
        for lib_name in lib_names:
            path = lib_dir / f"{lib_name}.emd"
            if not path.is_file():
                print(f"warning: missing {path}", file=sys.stderr)
                continue
            parse_emd(libraries, path)

        parsed = [lib for lib in libraries.values() if lib.nid is not None]
        if len(parsed) != len(libraries):
            print(f"warning: {module} has libraries without a libnamenid", file=sys.stderr)

        if not parsed:
            continue

        lines.append(f"  {module}:")
        lines.append("    libraries:")
        for library in parsed:
            lines.append(f"      {library.name}:")
            lines.append("        kernel: false")
            lines.append(f"        nid: {library.nid}")

            for header, entries in (("functions", library.functions), ("variables", library.variables)):
                if not entries:
                    continue
                lines.append(f"        {header}:")
                for name, explicit in entries:
                    computed = nid_of(name, library.suffix)
                    nid = explicit or computed
                    if explicit is not None and explicit.upper() != computed.upper():
                        comment = " # wrong name"
                        mismatched += 1
                    else:
                        comment = ""
                    lines.append(f"          {name}: {nid}{comment}")
                    total += 1

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"emd2yml: {total} entries ({mismatched} names did not match their NID hash)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
