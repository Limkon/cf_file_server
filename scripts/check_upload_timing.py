#!/usr/bin/env python3
"""Guard: a slow upload must be attributable to the link or to the program.

User report: files >5MB now save, "but very slowly -- I can't tell whether it is
the network or the code". That is a diagnosability problem, not a speed problem:
from the browser, a slow tunnel and a slow server look identical.

Two things must exist so the two can be told apart:

1. The server prints, per upload, how long the body took to arrive and at what
   rate. `接收完成 <name>: N 字节 / X 秒 = Y MB/s` is the ground truth -- if the
   browser took 90s and the server received the bytes in 3s, the delay was the
   link, not the disk.

2. The page shows both halves in its final status line (`传输 Xs · 服务端 Ys`),
   so a screenshot alone says which side was slow.

This script boots the real binary, uploads at a known slow rate, and requires
both. It also pins the server-side throughput budget: receiving 32MB must not
take anywhere near the client's own send time, which is what proves the program
is not the bottleneck.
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
PORT = 18311


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=timing\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
        "[mounts]\n"
        f"d={mnt}\n",
        encoding="utf-8",
    )
    log_path = tmp / "server.log"
    log = open(log_path, "wb")
    proc = subprocess.Popen([str(ROOT / "cf_file_server"), "-c", str(cfg)],
                            stdout=log, stderr=log, stdin=subprocess.DEVNULL)
    auth = "Basic " + base64.b64encode(b"admin:pw").decode()
    deadline = time.time() + 10
    while time.time() < deadline:
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{PORT}/")
            req.add_header("Authorization", auth)
            urllib.request.urlopen(req, timeout=1)
            return proc, log_path
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


def upload(name: str, size: int, rate_bps: int | None) -> float:
    """POST a body, optionally throttled. Returns the client-side seconds."""
    s = socket.create_connection(("127.0.0.1", PORT), timeout=300)
    auth = base64.b64encode(b"admin:pw").decode()
    s.sendall(
        (f"POST /api/upload?path=%2Fd&name={name}&offset=0&overwrite=0"
         f"&total={size} HTTP/1.1\r\nHost: 127.0.0.1\r\n"
         f"Authorization: Basic {auth}\r\n"
         f"Content-Length: {size}\r\nConnection: close\r\n\r\n").encode()
    )
    block = bytes(min(size, 64 * 1024))
    sent = 0
    t0 = time.time()
    while sent < size:
        n = min(len(block), size - sent)
        s.sendall(block[:n])
        sent += n
        if rate_bps:
            time.sleep(n / rate_bps)
    reply = s.recv(200)
    elapsed = time.time() - t0
    s.close()
    if b"200" not in reply.split(b"\r\n")[0]:
        raise SystemExit(f"upload {name} failed: {reply[:80]!r}")
    return elapsed


def main() -> int:
    binary = ROOT / "cf_file_server"
    if not binary.exists():
        print("skip: cf_file_server not built")
        return 0

    tmp = Path(tempfile.mkdtemp(prefix="cffs-timing-"))
    proc, log_path = start_server(tmp)
    try:
        # Fast path: the program must not add meaningful time of its own.
        fast = upload("fast32.bin", 32 * 1024 * 1024, None)
        # Slow path: a throttled body, which the log must be able to explain.
        slow = upload("slow6.bin", 6 * 1024 * 1024, 256 * 1024)

        time.sleep(0.5)
        log = log_path.read_text(encoding="utf-8", errors="replace")
        page = fetch_page()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    if not (tmp / "mnt" / "fast32.bin").exists() or \
            (tmp / "mnt" / "fast32.bin").stat().st_size != 32 * 1024 * 1024:
        print("FAIL: the fast upload did not land intact")
        return 1
    if not (tmp / "mnt" / "slow6.bin").exists() or \
            (tmp / "mnt" / "slow6.bin").stat().st_size != 6 * 1024 * 1024:
        print("FAIL: the slow upload did not land intact")
        return 1

    rows = {}
    for m in re.finditer(r"接收完成 (\S+): (\d+) 字节 / ([\d.]+) 秒 = ([\d.]+) MB/s",
                         log):
        rows[m.group(1)] = (int(m.group(2)), float(m.group(3)), float(m.group(4)))
    for name in ("fast32.bin", "slow6.bin"):
        if name not in rows:
            print(f"FAIL: no receive-completed line for {name}; a slow upload "
                  "cannot be attributed to link or program")
            return 1

    # The server cannot receive faster than the client sends, so its time must
    # roughly track the client's. What matters is that it does not EXCEED it:
    # extra seconds on the server side would be program overhead, and the whole
    # point of the line is to make that visible instead of guessing.
    srv_slow = rows["slow6.bin"][1]
    if srv_slow > slow + 2.0:
        print(f"FAIL: server took {srv_slow:.1f}s for a body the client sent in "
              f"{slow:.1f}s -- the program added delay on top of the link")
        return 1
    # The figure must also track the client's time DOWNWARD. clock() measures CPU
    # time, and a thread blocked in recv() burns none, so it reported ~0s for a
    # 30s upload -- a plausible-looking number that was simply wrong.
    if srv_slow < slow * 0.8:
        print(f"FAIL: server reported {srv_slow:.1f}s for a body the client sent "
              f"in {slow:.1f}s -- the clock is not measuring wall time")
        return 1

    # 32MB arrives over loopback; the program must not spend seconds on it.
    srv_fast = rows["fast32.bin"][1]
    if srv_fast > 2.0:
        print(f"FAIL: 32MB took {srv_fast:.2f}s server-side; the receive path "
              "is the bottleneck")
        return 1
    if rows["fast32.bin"][2] < 20.0:
        print(f"FAIL: fast upload ran at only {rows['fast32.bin'][2]:.1f} MB/s")
        return 1

    # The page's final line must carry both halves.
    for needle, why in (
        ("传输 '+sendSec", "the page does not report its own send time"),
        ("服务端 '+waitSec", "the page does not report the server wait"),
    ):
        if needle not in page:
            print(f"FAIL: {why} ({needle!r} missing)")
            return 1
    if "xhr.timeout=" in page:
        print("FAIL: a whole-request timeout is back; slow uploads will break")
        return 1

    print(f"ok: server received 32MB in {srv_fast:.2f}s "
          f"({rows['fast32.bin'][2]:.0f} MB/s) and the throttled 6MB in "
          f"{srv_slow:.2f}s while the client needed {slow:.1f}s "
          f"-> the log separates link from program")
    return 0


def fetch_page() -> str:
    """The page as served, read while the server is still up."""
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/d")
    req.add_header("Authorization", "Basic " + base64.b64encode(b"admin:pw").decode())
    return urllib.request.urlopen(req, timeout=10).read().decode("utf-8", "replace")


if __name__ == "__main__":
    sys.exit(main())
