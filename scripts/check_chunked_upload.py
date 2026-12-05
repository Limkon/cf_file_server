#!/usr/bin/env python3
"""Guard: a whole-file upload must land as ONE intact file.

Uploads are one request per file. A browser sends that request through fetch
without a Content-Length, so the body arrives with "Transfer-Encoding:
chunked"; curl and urllib always send a Content-Length instead. The server
used to ignore the chunked header, see content_length == 0, create the file
and close the socket: the result was a 0-byte file, or a damaged fragment.

This script starts the real binary and posts a file with chunked framing, then
compares the stored file byte for byte.
"""
import base64
import os
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18301
CHUNK = 20 * 1024 * 1024


def start_server(tmp: Path) -> subprocess.Popen:
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=chunked\n"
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
    deadline = time.time() + 10
    while time.time() < deadline:
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{PORT}/")
            req.add_header("Authorization", "Basic " + base64.b64encode(b"admin:pw").decode())
            urllib.request.urlopen(req, timeout=1)
            return proc
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    print((tmp / "server.log").read_text(errors="replace")[-800:])
    raise SystemExit("server did not start")


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0
    tmp = Path(tempfile.mkdtemp(prefix="cffs-chunked-"))
    proc = start_server(tmp)
    auth = "Basic " + base64.b64encode(b"admin:pw").decode()
    total = 3 * 1024 * 1024
    payload = bytes((i * 37 + 11) & 0xFF for i in range(total))
    try:
        # One request carries the whole file, exactly like the browser does.
        # urllib would add a Content-Length, so the body goes out through a raw
        # socket with chunked framing split over several frames.
        import socket
        name = "chunked.bin"
        host, port = "127.0.0.1", PORT
        step = 1024 * 1024
        frames = b"".join(b"%x\r\n" % len(payload[o:o + step]) + payload[o:o + step] + b"\r\n"
                          for o in range(0, total, step)) + b"0\r\n\r\n"
        head = (f"POST /api/upload?path=%2Fd&name={name}&offset=0"
                f"&overwrite=0&total={total} HTTP/1.1\r\n"
                f"Host: {host}:{port}\r\n"
                f"Authorization: {auth}\r\n"
                "Content-Type: application/octet-stream\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n").encode()
        resp = b""
        try:
            with socket.create_connection((host, port), timeout=60) as s:
                s.sendall(head + frames)
                while True:
                    b = s.recv(65536)
                    if not b:
                        break
                    resp += b
        except OSError as e:
            print(f"FAIL: connection error ({e}); chunked bodies are not accepted")
            return 1
        if b'"ok":true' not in resp:
            print(f"FAIL: {resp[-200:]}")
            return 1

        stored = (tmp / "mnt" / name)
        # The response is sent before the file is moved into place.
        for _ in range(40):
            if stored.exists():
                break
            time.sleep(0.25)
        if not stored.exists():
            print("FAIL: file was not created")
            return 1
        data = stored.read_bytes()
        if len(data) != total:
            print(f"FAIL: stored {len(data)} bytes, expected {total}")
            return 1
        if data != payload:
            print("FAIL: stored content differs from the uploaded bytes")
            return 1
        print(f"ok: chunked upload stored one intact file ({total} bytes)")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
