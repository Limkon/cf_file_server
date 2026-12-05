#!/usr/bin/env python3
"""Guard: a retried upload must not turn one file into several.

Uploads are sent as one request carrying the whole file. A retry happens
whenever the response is lost (proxy hiccup, send timeout, dropped
connection); the request always carries offset=0, so the retry looked exactly
like a brand-new file, the "don't overwrite" rule renamed it "name (1).ext",
and one file arrived as two -- one of them a truncated fragment.

The client sends an "sid" per upload; the server remembers which on-disk name
that session created and reopens it when the same session retries offset=0.
A genuinely different upload must still get its own "(1)" name.
"""
import base64
import http.client
import os
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18307


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=retry\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
        "allow_download=1\n"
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
            return proc
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    print((tmp / "server.log").read_text(errors="replace")[-600:])
    raise SystemExit("server did not start")


AUTH = "Basic " + base64.b64encode(b"admin:pw").decode()


def post(data: bytes, off: int, sid: str, total: int) -> str:
    """Send the whole file as a single request (offset is always 0)."""
    q = urllib.parse.urlencode({"path": "/d", "name": "retry.bin", "offset": off,
                                "overwrite": "0", "total": total, "sid": sid})
    body = data
    conn = http.client.HTTPConnection("127.0.0.1", PORT, timeout=120)
    conn.putrequest("POST", "/api/upload?" + q)
    conn.putheader("Authorization", AUTH)
    conn.putheader("Content-Length", str(len(body)))
    conn.endheaders()
    conn.send(body)
    resp = conn.getresponse()
    text = resp.read().decode()
    conn.close()
    return text


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0
    tmp = Path(tempfile.mkdtemp(prefix="cffs-retry-"))
    proc = start_server(tmp)
    total = 3 * 1024 * 1024
    data = bytes((i * 11 + 5) & 0xFF for i in range(total))
    try:
        # First attempt, then the same upload again (the lost-response retry).
        for label in ("first", "retry"):
            out = post(data, 0, "sess-1", total)
            if '"ok":true' not in out:
                print(f"FAIL: {label} upload failed: {out[:160]}")
                return 1

        # The response is sent before the final move completes, so give the
        # background finisher a moment before inspecting the directory.
        for _ in range(40):
            if (tmp / "mnt" / "retry.bin").exists():
                break
            time.sleep(0.25)
        stored = sorted(p.name for p in (tmp / "mnt").iterdir())
        if stored != ["retry.bin"]:
            print(f"FAIL: one upload produced {stored}")
            return 1
        if (tmp / "mnt" / "retry.bin").read_bytes() != data:
            print("FAIL: stored content differs from the uploaded bytes")
            return 1

        # A genuinely different upload must still get its own name.
        out = post(data, 0, "sess-2", total)
        for _ in range(40):
            if len(list((tmp / "mnt").iterdir())) >= 2:
                break
            time.sleep(0.25)
        stored = sorted(p.name for p in (tmp / "mnt").iterdir())
        if stored != ["retry (1).bin", "retry.bin"]:
            print(f"FAIL: a second upload reused the name: {stored}")
            return 1

        # An upload that dies mid-body must leave nothing behind: no truncated
        # file under the final name, and no ".part" scratch file either.
        conn = http.client.HTTPConnection("127.0.0.1", PORT, timeout=30)
        q = urllib.parse.urlencode({"path": "/d", "name": "cut.bin", "offset": 0,
                                    "overwrite": "0", "total": total, "sid": "sess-cut"})
        conn.putrequest("POST", "/api/upload?" + q)
        conn.putheader("Authorization", AUTH)
        conn.putheader("Content-Length", str(total))
        conn.endheaders()
        conn.send(data[: total // 2])
        conn.close()  # vanish in the middle, like a dropped connection
        time.sleep(0.5)
        leftovers = sorted(p.name for p in (tmp / "mnt").iterdir()
                           if p.name.startswith("cut"))
        if leftovers:
            print(f"FAIL: an interrupted upload left {leftovers} behind")
            return 1
        print("ok: retried upload kept one file; a new upload still gets (1); "
              "interrupted upload left no debris")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
