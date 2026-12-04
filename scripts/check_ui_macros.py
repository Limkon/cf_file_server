#!/usr/bin/env python3
"""Guard: every UI_* layout macro in src/win_ui.c must be #define'd before
it is used.

win_ui.c is only compiled by the Windows (MinGW) job, so a macro that is used
above its definition line passes every Linux check and only fails here after a
slow build round-trip. This script catches it in a second.
"""
import re
import sys
from pathlib import Path

TARGET = Path(__file__).resolve().parent.parent / "src" / "win_ui.c"


def main() -> int:
    lines = TARGET.read_text(encoding="utf-8").split("\n")
    defs: dict[str, int] = {}
    for lineno, line in enumerate(lines, 1):
        m = re.match(r"\s*#\s*define\s+(\w+)", line)
        if m and m.group(1) not in defs:
            defs[m.group(1)] = lineno

    problems = []
    for lineno, line in enumerate(lines, 1):
        stripped = line.strip()
        if stripped.startswith(("#define", "*", "/*", "//")):
            continue
        for token in re.findall(r"\bUI_[A-Z_]+\b", line):
            defined_at = defs.get(token)
            if defined_at is None:
                problems.append(f"L{lineno}: {token} is not defined")
            elif lineno < defined_at:
                problems.append(
                    f"L{lineno}: {token} used before its definition on L{defined_at}"
                )

    if problems:
        for p in problems:
            print(f"::error::{p}")
        return 1
    print("ok: all UI_* macros are defined before use")
    return 0


if __name__ == "__main__":
    sys.exit(main())
