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


CRLF = "\\r\\n"


def _split_args(call: str) -> list[str]:
    """Split the argument list of a call, ignoring commas inside strings."""
    body = call[call.index("(") + 1 : call.rindex(")")]
    args, cur, depth, in_str = [], "", 0, False
    i = 0
    while i < len(body):
        c = body[i]
        if in_str:
            cur += c
            if c == "\\" and i + 1 < len(body):
                cur += body[i + 1]
                i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True
            cur += c
        elif c in "([{":
            depth += 1
            cur += c
        elif c in ")]}":
            depth -= 1
            cur += c
        elif c == "," and depth == 0:
            args.append(cur.strip())
            cur = ""
        else:
            cur += c
        i += 1
    if cur.strip():
        args.append(cur.strip())
    return args


def check_multiline_statics(lines: list[str]) -> list[str]:
    """Multi-line STATIC boxes must not get a hard-coded pixel height.

    A fixed height next to explicit \r\n lines is what clipped the third
    status-bar line: the applied font is taller than the default one, so the
    last line fell outside the box. Height must come from UI_TEXT_H() (via a
    variable) so it tracks the real font metrics.
    """
    text = "\n".join(lines)
    problems = []
    for m in re.finditer(r'\b(?:acct_)?control\(\s*L"STATIC".*?\);', text, re.S):
        call = m.group(0)
        if CRLF not in call:
            continue
        args = _split_args(call)          # class,text,style,x,y,w,h,id
        height = args[6] if len(args) >= 7 else ""
        if re.fullmatch(r"\d+", height):
            line = text.count("\n", 0, m.start()) + 1
            problems.append(
                f"L{line}: multi-line STATIC has fixed height {height}px; "
                f"use UI_TEXT_H(lines) so the font metrics decide"
            )
    return problems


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

    problems += check_multiline_statics(lines)

    if problems:
        for p in problems:
            print(f"::error::{p}")
        return 1
    print("ok: all UI_* macros are defined before use")
    return 0


if __name__ == "__main__":
    sys.exit(main())
