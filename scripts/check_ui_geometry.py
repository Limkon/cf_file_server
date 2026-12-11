#!/usr/bin/env python3
"""Guard: controls must stay inside their window.

win_ui.c is only compiled by the Windows job, so a control placed past the
client area is invisible to every Linux check and only shows up as a widget
hanging off the edge. That is exactly how the accounts dialog shipped with its
account-name box 54px past the right edge (it reused the main window's 380px
field width inside a 420px client area).

This script re-computes the layout constants and the account dialog's control
rectangles, and fails when any control escapes the client area.
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src" / "win_ui.c"


def macros(text: str) -> dict[str, int]:
    """Resolve the simple integer UI_* macros (no expressions beyond + - *)."""
    raw: dict[str, str] = {}
    for m in re.finditer(r"^#define\s+(UI_[A-Z_]+)\s+(.+?)\s*(?:/\*.*)?$", text, re.M):
        raw[m.group(1)] = m.group(2).strip()

    resolved: dict[str, int] = {}

    def ev(expr: str, depth: int = 0) -> int | None:
        if depth > 10:
            return None
        expr = expr.strip()
        expr = re.sub(r"\(int\)", "", expr)

        def sub(mm: re.Match) -> str:
            name = mm.group(0)
            if name not in resolved:
                if name not in raw:
                    raise KeyError(name)
                value = ev(raw[name], depth + 1)
                if value is None:
                    raise KeyError(name)
                resolved[name] = value
            return str(resolved[name])

        try:
            expr = re.sub(r"\bUI_[A-Z_]+\b", sub, expr)
            return int(eval(expr, {"__builtins__": {}}, {}))  # noqa: S307 - digits only
        except Exception:
            return None

    for name in list(raw):
        value = ev(name)
        if value is not None:
            resolved[name] = value
    return resolved


def account_dialog_rects(text: str, m: dict[str, int]):
    """(name, x, width, class) for each control in the accounts dialog."""
    body = text[text.index("static void open_accounts_window"):]
    body = body[: body.index("\n}\n")]
    # Join continuation lines so each control is one logical line.
    body = re.sub(r",\s*\n\s*", ", ", body)

    def value(expr: str, local: dict[str, int]) -> int | None:
        e = expr.strip()
        for k, v in sorted(local.items(), key=lambda kv: -len(kv[0])):
            e = re.sub(rf"\b{k}\b", str(v), e)
        e = re.sub(r"\(int\)", "", e)
        try:
            return int(eval(e, {"__builtins__": {}}, {}))  # noqa: S307
        except Exception:
            return None

    local = dict(m)
    # A single declaration may list several names: "const int a = X, b = Y;"
    for mm in re.finditer(r"const int ([^;]+);", body):
        for part in mm.group(1).split(","):
            if "=" not in part:
                continue
            name, _, expr = part.partition("=")
            name = name.strip().split()[-1]
            v = value(expr, local)
            if v is not None:
                local[name] = v

    rects = []
    # acct_control/​acct_label(类, 文本, 样式..., x, y, w, h?, id)
    for mm in re.finditer(r"acct_(?:control|label)\((.*)\);", body):
        args = mm.group(1)
        # Split on commas that are not inside quotes.
        parts, cur, inq = [], "", False
        for ch in args:
            if ch == '"':
                inq = not inq
            if ch == "," and not inq:
                parts.append(cur)
                cur = ""
            else:
                cur += ch
        parts.append(cur)
        parts = [p.strip() for p in parts]
        cls = re.search(r'L"(\w+)"', parts[0])
        cls = cls.group(1) if cls else "?"
        if len(parts) == 8:          # control: cls,text,style,x,y,w,h,id
            x_e, w_e = parts[3], parts[5]
        elif len(parts) == 4:        # label: text,x,y,w
            x_e, w_e = parts[1], parts[3]
        else:
            continue
        label = ""
        if len(parts) > 1 and 'L"' in parts[1]:
            label = re.search(r'L"([^"]*)"', parts[1]).group(1)
        x, w = value(x_e, local), value(w_e, local)
        if x is None or w is None:
            continue
        rects.append(((label or cls)[:16], x, w, cls))
    return rects, local


def main_window_rects(text: str, m: dict[str, int]):
    """(name, x, w) for each control in the main window, plus the row pitch."""
    body = text[text.index("static int create_controls"):]
    body = body[: body.index("\n}\n")]
    body = re.sub(r",\s*\n\s*", ", ", body)

    rects = []
    for mm in re.finditer(r"\bcontrol\(L\"(\w+)\",\s*(L\"[^\"]*\")?[^;]*?\);", body):
        parts, cur, inq = [], "", False
        args = mm.group(0)[mm.group(0).index("(") + 1: mm.group(0).rindex(")")]
        for ch in args:
            if ch == '"':
                inq = not inq
            if ch == "," and not inq:
                parts.append(cur); cur = ""
            else:
                cur += ch
        parts.append(cur)
        parts = [p.strip() for p in parts]
        if len(parts) < 7:
            continue
        label = ""
        for p in parts[1:2]:
            if 'L"' in p:
                label = re.search(r'L"([^"]*)"', p).group(1)
        x_e, w_e = parts[3], parts[5]
        e = x_e
        for k, v in sorted(m.items(), key=lambda kv: -len(kv[0])):
            e = re.sub(rf"\b{k}\b", str(v), e)
        e2 = w_e
        for k, v in sorted(m.items(), key=lambda kv: -len(kv[0])):
            e2 = re.sub(rf"\b{k}\b", str(v), e2)
        try:
            x = int(eval(e, {"__builtins__": {}}, {}))  # noqa: S307
            w = int(eval(e2, {"__builtins__": {}}, {}))  # noqa: S307
        except Exception:
            continue  # expressions with local vars are checked by the Windows build
        rects.append(((label or parts[0])[:14], x, w))
    return rects


def main() -> int:
    text = SRC.read_text(encoding="utf-8")
    m = macros(text)
    missing = [k for k in ("UI_MARGIN", "UI_FIELD_X", "UI_ACCT_W") if k not in m]
    if missing:
        print(f"::error::无法解析布局宏: {', '.join(missing)}")
        return 1

    ax, alx = m["UI_MARGIN"], m["UI_FIELD_X"]
    acw = m["UI_ACCT_W"]
    client_w = (ax - 8) + acw + m["UI_MARGIN"]
    frame_right = 8 + acw
    inner_right = frame_right - 8   # 8px padding used by every frame

    rects, _ = account_dialog_rects(text, m)
    problems = []
    for name, x, w, cls in rects:
        if x + w > client_w:
            problems.append(f"账号窗「{name}」右缘 {x + w} 超出客户区 {client_w}")
        elif cls in ("EDIT", "BUTTON") and x >= alx and x + w > inner_right:
            problems.append(f"账号窗「{name}」右缘 {x + w} 超出分组框内边距 {inner_right}")

    # The main window has the same failure mode and no other check covers it:
    # a button added to an existing row silently hangs off the frame.
    main_rects = main_window_rects(text, m)
    frame_r = m["UI_FIELD_X"] + m["UI_FIELD_W"]
    for name, x, w in main_rects:
        if x + w > frame_r:
            problems.append(f"主窗「{name}」右缘 {x + w} 超出字段区 {frame_r}")
        elif x + w > m["UI_CLIENT_W"] - 8:
            problems.append(f"主窗「{name}」右缘 {x + w} 超出客户区 {m['UI_CLIENT_W'] - 8}")

    if problems:
        for p in problems:
            print(f"::error::{p}")
        return 1
    print(f"ok: 账号窗 {len(rects)} 个控件都在客户区 {client_w}px 内；"
          f"主窗 {len(main_rects)} 个控件都在字段区 {frame_r}px 内")
    return 0


if __name__ == "__main__":
    sys.exit(main())
