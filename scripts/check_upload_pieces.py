#!/usr/bin/env python3
"""Guard: a file must travel as several requests, not one.

Diagnosis that prompted this: uploads were fine on the LAN and ALWAYS failed
through a Cloudflare tunnel, with the bar looping 0%..99%..0%..99%. The tunnel
imposes two hard limits on a single proxied request:

  * 100 seconds for the whole request (then HTTP 524)
  * 100MB request body (then HTTP 413)

At a typical home upstream (0.3-1 MB/s) a 40MB file needs 40-130s in ONE
request, so it dies at the 100s mark no matter what the client does. Small files
finish inside the window, which is exactly why only the big ones failed.

The fix is to send the file in pieces, each its own request with its own 100s
budget, where a failure only resends that piece. The server appends by "offset"
and renames ".part" into place only after the piece that completes the file.

This script pins the whole contract:
  1. Several sequential pieces with distinct offsets reassemble byte-exactly
     (md5) into ONE file, with no ".part" left behind.
  2. Intermediate pieces answer {"partial":true} and do NOT rename the file; the
     final piece answers {"ok":true}. Renaming early is what made piece two fail
     with a reset connection.
  3. A piece whose body is shorter than its Content-Length is refused, so the
     client cannot advance past a hole and silently corrupt the file.
  4. The page really does slice: the served JS must contain the piece loop and
     must not send the whole file in one request.
"""
import base64
import hashlib
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18319
PIECE = 1024 * 1024          # small pieces keep the test fast
SIZE = 4 * PIECE + 12345     # a ragged final piece


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind=127.0.0.1\n"
        f"port={PORT}\n"
        "title=pieces\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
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
            return proc, mnt
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


def post_piece(off: int, body: bytes, name: str, total: int,
               declared: int | None = None, timeout: float = 60):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=timeout)
    auth = base64.b64encode(b"admin:pw").decode()
    want = declared if declared is not None else len(body)
    s.sendall(
        (f"POST /api/upload?path=%2Fd&name={name}&offset={off}"
         f"&overwrite={0 if off == 0 else 1}&total={total} HTTP/1.1\r\n"
         f"Host: 127.0.0.1\r\nAuthorization: Basic {auth}\r\n"
         f"Content-Length: {want}\r\nConnection: close\r\n\r\n").encode()
    )
    s.sendall(body)
    if declared is not None and declared > len(body):
        # Deliberately truncated: the server will wait for the rest, then give up.
        s.close()
        return None
    reply = s.recv(600)
    s.close()
    head, _, payload = reply.partition(b"\r\n\r\n")
    return head.split(b"\r\n")[0].decode(), payload.decode(errors="replace")


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0

    tmp = Path(tempfile.mkdtemp(prefix="cffs-pieces-"))
    proc, mnt = start_server(tmp)
    name = "pieces.bin"
    data = bytes((i * 37 + (i >> 9)) % 251 for i in range(SIZE))
    try:
        off = 0
        n = 0
        while off < SIZE:
            end = min(off + PIECE, SIZE)
            body = data[off:end]
            res = post_piece(off, body, name, SIZE)
            n += 1
            if res is None:
                print(f"FAIL: piece at offset {off} produced no reply")
                return 1
            status, payload = res
            if "200" not in status:
                print(f"FAIL: piece at offset {off} got {status}: {payload}")
                return 1
            final = off + len(body) >= SIZE
            if final:
                if '"partial"' in payload:
                    print(f"FAIL: the final piece still reported partial: {payload}")
                    return 1
            else:
                if '"partial":true' not in payload:
                    print(f"FAIL: an intermediate piece did not report partial "
                          f"(the server renamed the file too early): {payload}")
                    return 1
                # The intermediate piece must NOT have produced the final name.
                if (mnt / name).exists():
                    print("FAIL: the file was renamed into place after a piece "
                          "that did not complete it")
                    return 1
            off = end

        deadline = time.time() + 15
        while time.time() < deadline and not (mnt / name).exists():
            time.sleep(0.2)
        time.sleep(0.5)
        page = fetch_page()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    if n < 3:
        print(f"FAIL: the file was sent in only {n} requests; a large file must "
              "be split so each request fits inside the tunnel's limits")
        return 1
    target = mnt / name
    if not target.exists():
        print(f"FAIL: nothing landed at {target}")
        return 1
    got = target.read_bytes()
    if len(got) != SIZE:
        print(f"FAIL: assembled file is {len(got)} bytes, expected {SIZE}")
        return 1
    if hashlib.md5(got).hexdigest() != hashlib.md5(data).hexdigest():
        print("FAIL: the assembled file is corrupt (md5 mismatch)")
        return 1
    leftovers = [p.name for p in mnt.iterdir() if p.suffix == ".part"]
    if leftovers:
        print(f"FAIL: temporary files left behind: {leftovers}")
        return 1

    # --- a truncated piece must be refused, not accepted ---------------------
    tmp2 = Path(tempfile.mkdtemp(prefix="cffs-pieces2-"))
    proc2, mnt2 = start_server(tmp2)
    try:
        # The body is one byte short of its Content-Length and the socket closes.
        s = socket.create_connection(("127.0.0.1", PORT), timeout=30)
        auth = base64.b64encode(b"admin:pw").decode()
        s.sendall(
            (f"POST /api/upload?path=%2Fd&name=cut.bin&offset=0&overwrite=0"
             f"&total={SIZE} HTTP/1.1\r\nHost: 127.0.0.1\r\n"
             f"Authorization: Basic {auth}\r\n"
             f"Content-Length: {PIECE}\r\nConnection: close\r\n\r\n").encode()
        )
        s.sendall(bytes(PIECE - 4096))
        s.close()
        time.sleep(1.5)
    finally:
        proc2.terminate()
        try:
            proc2.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc2.kill()
    if (mnt2 / "cut.bin").exists():
        print("FAIL: a truncated piece was renamed into place as a whole file")
        return 1
    if any(p.suffix == ".part" for p in mnt2.iterdir()):
        print("FAIL: a refused piece left a .part file behind")
        return 1

    # --- the page must actually slice ---------------------------------------
    for needle, why in (
        ("sendPieces", "the page has no piece-sending helper"),
        ("PIECE=", "the page never defines a piece size"),
        (".slice(", "the page never slices the file"),
        ("offset=", "the page never sends an offset"),
    ):
        if needle not in page:
            print(f"FAIL: {why} ({needle!r} missing)")
            return 1
    if "xhr.timeout=" in page:
        print("FAIL: a whole-request timeout is back; slow pieces will break")
        return 1

    print(f"ok: {n} pieces reassembled byte-exactly ({SIZE} bytes, md5 match), "
          "intermediate pieces kept .part, a truncated piece was refused, "
          "and the page slices with offsets")
    return 0


def fetch_page() -> str:
    """The page as served, read while the first server is still up."""
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/d")
    req.add_header("Authorization", "Basic " + base64.b64encode(b"admin:pw").decode())
    return urllib.request.urlopen(req, timeout=10).read().decode("utf-8", "replace")


if __name__ == "__main__":
    sys.exit(main())
