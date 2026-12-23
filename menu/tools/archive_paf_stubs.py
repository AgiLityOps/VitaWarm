#!/usr/bin/env python3
"""Assemble and archive vita-libs-gen ScePaf stubs without overflowing ARG_MAX.

The generated Makefile archives with `echo "$?"`, which fails on this host once
the ScePaf object list grows past the shell argument limit. This script does the
same assemble + ar + ranlib steps using response files.
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path


def run(cmd: list[str], cwd: Path | None = None) -> None:
    subprocess.check_call(cmd, cwd=cwd)


def assemble(stub_dir: Path, assembler: str, suffix: str, weak: int) -> list[str]:
    names: list[str] = []
    for src in sorted(stub_dir.glob("*.S")):
        out = src.with_suffix(suffix)
        if not out.exists() or out.stat().st_mtime < src.stat().st_mtime:
            run([assembler, "--defsym", f"GEN_WEAK_EXPORTS={weak}", str(src), "-o", str(out)])
        names.append(out.name)
    return names


def archive(stub_dir: Path, ar: str, ranlib: str, lib_name: str, members: list[str]) -> None:
    listing = stub_dir / f"{lib_name}-objs"
    listing.write_text("\n".join(members) + "\n", encoding="utf-8")
    lib = stub_dir / lib_name
    if lib.exists():
        lib.unlink()
    run([ar, "cru", lib_name, f"@{listing.name}"], cwd=stub_dir)
    run([ranlib, lib_name], cwd=stub_dir)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: archive_paf_stubs.py <stub-dir> <vitasdk-bin>", file=sys.stderr)
        return 2

    stub_dir = Path(sys.argv[1])
    sdk_bin = Path(sys.argv[2])
    assembler = str(sdk_bin / "arm-vita-eabi-as")
    ar = str(sdk_bin / "arm-vita-eabi-ar")
    ranlib = str(sdk_bin / "arm-vita-eabi-ranlib")

    strong = assemble(stub_dir, assembler, ".o", 0)
    weak = assemble(stub_dir, assembler, ".wo", 1)

    prefixes = sorted({name.split("_", 1)[0] for name in strong})
    for prefix in prefixes:
        archive(stub_dir, ar, ranlib, f"lib{prefix}_stub.a", [n for n in strong if n.startswith(prefix + "_")])
        archive(stub_dir, ar, ranlib, f"lib{prefix}_stub_weak.a", [n for n in weak if n.startswith(prefix + "_")])

    expected = stub_dir / "libScePaf_stub_weak.a"
    if not expected.exists():
        print(f"missing {expected}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
