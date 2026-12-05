#!/usr/bin/env python3
"""Guard: the server writes a real log FILE, not just console output.

Real report: "没有生成日志，日志打开了，但是没有生成日志" -- the user opened the
log and it stayed empty. They were right: there was no log file at all.

The Windows build is linked with -mwindows, so the executable has NO console.
Every diagnostic breadcrumb was `fprintf(stderr, ...)`, which in a GUI process
goes to a handle that does not exist. The upload throughput lines that are
supposed to tell a slow link from a slow program were therefore unobservable on
exactly the platform that needed them.

This script starts the server with stdout AND stderr redirected to /dev/null --
standing in for "no console" -- and requires the diagnostics to still appear in
server.log next to config.ini. It also checks the failure breadcrumb carries the
received/expected byte counts, which is what identifies a cut link.

It also pins the three build files together: Makefile, build_win.bat and the CI
workflow must agree on the source list. They had drifted (audit.c/log.c present
in one and missing from another), and a source list that silently omits a file
is a link error at best and a missing feature at worst.
"""
import base64
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18317


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind=127.0.0.1\n"
        f"port={PORT}\n"
        "title=logtest\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
        "[mounts]\n"
        f"d={mnt}\n",
        encoding="utf-8",
    )
    # devnull for both streams: this is what -mwindows means on Windows.
    devnull = open("/dev/null", "wb")
    proc = subprocess.Popen([str(ROOT / "cf_file_server"), "-c", str(cfg)],
                            stdout=devnull, stderr=devnull, stdin=subprocess.DEVNULL)
    auth = "Basic " + base64.b64encode(b"admin:pw").decode()
    deadline = time.time() + 10
    while time.time() < deadline:
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{PORT}/")
            req.add_header("Authorization", auth)
            urllib.request.urlopen(req, timeout=1)
            return proc, mnt, tmp / "server.log"
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


def upload(name: str, size: int, send: int) -> None:
    s = socket.create_connection(("127.0.0.1", PORT), timeout=60)
    auth = base64.b64encode(b"admin:pw").decode()
    s.sendall(
        (f"POST /api/upload?path=%2Fd&name={name}&offset=0&overwrite=0"
         f"&total={size} HTTP/1.1\r\nHost: 127.0.0.1\r\n"
         f"Authorization: Basic {auth}\r\nContent-Length: {size}\r\n"
         "Connection: close\r\n\r\n").encode()
    )
    s.sendall(bytes(send))
    if send >= size:
        s.recv(200)
    s.close()


def check_source_lists() -> str | None:
    """Makefile, build_win.bat and CI must compile the same files."""
    ci = (ROOT / ".github/workflows/build-and-audit.yml").read_text(encoding="utf-8")
    m = re.search(r'SOURCES="([^"]+)"', ci)
    if not m:
        return "CI workflow has no SOURCES= list"
    ci_set = {p.strip() for p in m.group(1).split()}

    bat = (ROOT / "build_win.bat").read_text(encoding="utf-8")
    b = re.search(r'SRCS=([^\r\n]+)', bat)
    if not b:
        return "build_win.bat has no SRCS= list"
    bat_set = {p.replace("\\", "/").strip().strip('"') for p in b.group(1).split()}

    mk = (ROOT / "Makefile").read_text(encoding="utf-8")
    mk_set = {p.strip() for p in re.findall(r"(src/[\w]+\.c)", mk)}

    for label, other in (("build_win.bat", bat_set), ("Makefile", mk_set)):
        missing = sorted(ci_set - other)
        if missing:
            return f"{label} is missing from the CI list: {missing}"
        extra = sorted(other - ci_set)
        if extra:
            return f"{label} has files the CI list lacks: {extra}"
    if "src/log.c" not in ci_set:
        return "src/log.c is not compiled anywhere"
    return None


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0

    drift = check_source_lists()
    if drift:
        print(f"FAIL: {drift}")
        return 1

    tmp = Path(tempfile.mkdtemp(prefix="cffs-log-"))
    proc, mnt, logfile = start_server(tmp)
    try:
        upload("ok8.bin", 8 * 1024 * 1024, 8 * 1024 * 1024)
        time.sleep(1.0)
        upload("cut40.bin", 40 * 1024 * 1024, 30 * 1024 * 1024)
        time.sleep(2.0)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    if not logfile.exists():
        print(f"FAIL: no log file was created at {logfile}")
        return 1
    text = logfile.read_text(encoding="utf-8", errors="replace")
    if not text.strip():
        print("FAIL: the log file was created but stayed empty")
        return 1

    # Every line must be timestamped, otherwise it cannot be lined up with the
    # browser's "this took 30 seconds" claim.
    lines = [l for l in text.splitlines() if l.strip()]
    for l in lines:
        if not re.match(r"\[\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\] ", l):
            print(f"FAIL: log line without a timestamp: {l!r}")
            return 1

    if "监听" not in text:
        print("FAIL: the startup line is missing from the log")
        return 1
    if "接收完成 ok8.bin" not in text:
        print("FAIL: a successful upload was not logged")
        return 1
    m = re.search(r"接收完成 ok8\.bin: (\d+) 字节 / ([\d.]+) 秒 = ([\d.]+) MB/s", text)
    if not m or int(m.group(1)) != 8 * 1024 * 1024:
        print(f"FAIL: the upload throughput line is wrong: {m.group(0) if m else None}")
        return 1

    cut = re.search(r"上行提前中断 cut40\.bin: 已收 (\d+) / 应为 (\d+) 字节", text)
    if not cut:
        print("FAIL: a cut-off upload did not log the received/expected byte counts")
        return 1
    if int(cut.group(1)) != 30 * 1024 * 1024:
        print(f"FAIL: logged received={cut.group(1)}, expected 31457280")
        return 1
    if int(cut.group(2)) != 40 * 1024 * 1024:
        print(f"FAIL: logged expected={cut.group(2)}, expected 41943040")
        return 1

    # The partial file must be cleaned up, not left as a half .part.
    leftovers = [p.name for p in mnt.iterdir() if p.name.endswith(".part")]
    if leftovers:
        print(f"FAIL: an interrupted upload left temporary files behind: {leftovers}")
        return 1

    print(f"ok: {len(lines)} timestamped lines written with no console attached "
          f"(log file next to config.ini), cut-off upload reported "
          f"{cut.group(1)}/{cut.group(2)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
