#!/usr/bin/env python3
"""Guard: one upload writes exactly one audit line.

Real report: the user sent their audit.log. From 16:59 onwards every entry
appeared TWICE, same second, same byte count -- including a 6.8MB rar, which
cannot possibly have been transferred twice in one second. Earlier entries
(13:xx) were single, so a change had introduced the duplicate.

Cause: the move of "<name>.part" onto the final name moved to a background
thread in PR #47, and that thread logs the success with audit_log_simple().
The old unconditional audit_log() at the end of handle_api_upload() was never
removed, so the OK line was written once by the thread and once by the request.

Two duplicate OK lines per upload is worse than cosmetic: the audit trail is the
only record of who uploaded what, and duplicated entries make it impossible to
tell a real double upload from a logging bug.

This script uploads a file and requires exactly one line, with the correct byte
count, and that no extra MOVE_FAILED line appeared.
"""
import base64
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18313
NAME = "audit-once.bin"
SIZE = 3 * 1024 * 1024


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    audit = tmp / "audit.log"
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=audit\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
        "audit_enable=1\n"
        f"audit_file={audit}\n"
        "[mounts]\n"
        f"d={mnt}\n",
        encoding="utf-8",
    )
    log = open(tmp / "server.log", "wb")
    proc = subprocess.Popen([str(ROOT / "cf_file_server"), "-c", str(cfg)],
                            stdout=log, stderr=log, stdin=subprocess.DEVNULL)
    auth = "Basic " + base64.b64encode(b"admin:pw").decode()
    deadline = time.time() + 10
    while time.time() < deadline:
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{PORT}/")
            req.add_header("Authorization", auth)
            urllib.request.urlopen(req, timeout=1)
            return proc, mnt, audit
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0

    tmp = Path(tempfile.mkdtemp(prefix="cffs-audit-"))
    proc, mnt, audit = start_server(tmp)
    try:
        s = socket.create_connection(("127.0.0.1", PORT), timeout=60)
        auth = base64.b64encode(b"admin:pw").decode()
        s.sendall(
            (f"POST /api/upload?path=%2Fd&name={NAME}&offset=0&overwrite=0"
             f"&total={SIZE} HTTP/1.1\r\nHost: 127.0.0.1\r\n"
             f"Authorization: Basic {auth}\r\nContent-Length: {SIZE}\r\n"
             "Connection: close\r\n\r\n").encode()
        )
        s.sendall(bytes(SIZE))
        reply = s.recv(200)
        s.close()
        if b"200" not in reply.split(b"\r\n")[0]:
            print(f"FAIL: upload rejected: {reply[:80]!r}")
            return 1
        # The move happens on a detached thread; give it room to finish.
        deadline = time.time() + 15
        while time.time() < deadline and not (mnt / NAME).exists():
            time.sleep(0.2)
        time.sleep(1.0)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    if not (mnt / NAME).exists():
        print("FAIL: the file never landed")
        return 1
    if (mnt / NAME).stat().st_size != SIZE:
        print(f"FAIL: file is {(mnt / NAME).stat().st_size} bytes, expected {SIZE}")
        return 1

    text = audit.read_text(encoding="utf-8", errors="replace") if audit.exists() else ""
    lines = [l for l in text.splitlines() if NAME in l]
    oks = [l for l in lines if "UPLOAD" in l and l.rstrip().endswith("OK")]
    if not oks:
        print(f"FAIL: no successful-upload audit line was written\n{text}")
        return 1
    if len(oks) != 1:
        print(f"FAIL: {len(oks)} identical audit lines for one upload "
              "(the request and the finish thread both log)")
        for l in oks:
            print("   " + l)
        return 1
    if f"+{SIZE}字节" not in oks[0]:
        print(f"FAIL: audit line has the wrong byte count: {oks[0]}")
        return 1
    if "MOVE_FAILED" in text:
        print(f"FAIL: a MOVE_FAILED line appeared although the file landed\n{text}")
        return 1

    print(f"ok: one upload produced exactly one audit line ({oks[0].strip()})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
