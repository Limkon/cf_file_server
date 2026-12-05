#!/usr/bin/env python3
"""Guard: a slow file move must not delay the upload response.

Real report on Windows: a 5MB+ upload showed "waiting for the server 109s..."
and counting. Every byte had arrived; the server was blocked between the last
byte and the response. The blocking step was the final move of "<name>.part"
onto the real name, which DeleteFileW/MoveFileW can hold up for minutes while
an antivirus or the search indexer still has the freshly written file open.

The response is now sent before that move is known to have finished. This
script makes rename() artificially slow (LD_PRELOAD, POSIX only), uploads a
file, and requires:
  * the response comes back fast,
  * the file still ends up in place with the right contents,
  * ".part" scratch files never show up in the listing.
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
PORT = 18311

SLOWMOVE_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <time.h>
int rename(const char *o, const char *n) {
    static int (*real)(const char *, const char *);
    if (!real) real = dlsym(RTLD_NEXT, "rename");
    struct timespec ts = {6, 0};
    nanosleep(&ts, NULL);
    return real(o, n);
}
"""


def start_server(tmp: Path, preload: str):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=finish\n"
        "username=admin\n"
        "password=pw\n"
        "allow_upload=1\n"
        "allow_download=1\n"
        "[mounts]\n"
        f"d={mnt}\n",
        encoding="utf-8",
    )
    env = dict(os.environ, LD_PRELOAD=preload)
    log = open(tmp / "server.log", "wb")
    proc = subprocess.Popen([str(ROOT / "cf_file_server"), "-c", str(cfg)],
                            stdout=log, stderr=log, stdin=subprocess.DEVNULL,
                            env=env)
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
    print((tmp / "server.log").read_text(errors="replace")[-500:])
    raise SystemExit("server did not start")


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0
    if sys.platform == "win32":
        print("skip: LD_PRELOAD fault injection is POSIX only")
        return 0
    cc = None
    for cand in ("gcc", "cc"):
        if subprocess.run(["sh", "-c", f"command -v {cand}"], capture_output=True).returncode == 0:
            cc = cand
            break
    if not cc:
        print("skip: no C compiler for the rename shim")
        return 0

    tmp = Path(tempfile.mkdtemp(prefix="cffs-finish-"))
    src = tmp / "slowmove.c"
    src.write_text(SLOWMOVE_C, encoding="utf-8")
    so = tmp / "slowmove.so"
    if subprocess.run([cc, "-shared", "-fPIC", "-O1", "-o", str(so), str(src), "-ldl"],
                      capture_output=True).returncode != 0:
        print("skip: could not build the rename shim")
        return 0

    proc = start_server(tmp, str(so))
    total = 3 * 1024 * 1024
    data = bytes((i * 7 + 3) & 0xFF for i in range(total))
    try:
        q = urllib.parse.urlencode({"path": "/d", "name": "finish.bin", "offset": 0,
                                    "overwrite": "0", "total": total, "sid": "s1"})
        conn = http.client.HTTPConnection("127.0.0.1", PORT, timeout=60)
        conn.putrequest("POST", "/api/upload?" + q)
        conn.putheader("Authorization", "Basic " + base64.b64encode(b"admin:pw").decode())
        conn.putheader("Content-Length", str(len(data)))
        conn.endheaders()
        conn.send(data)
        t0 = time.time()
        resp = conn.getresponse()
        body = resp.read().decode()
        elapsed = time.time() - t0
        conn.close()
        if '"ok":true' not in body:
            print(f"FAIL: upload rejected: {body[:160]}")
            return 1
        # rename() is paused for 6s inside the shim; the response must not wait.
        if elapsed > 3.0:
            print(f"FAIL: response took {elapsed:.1f}s while the file move stalled")
            return 1

        stored = tmp / "mnt" / "finish.bin"
        for _ in range(40):
            if stored.exists() and stored.stat().st_size == total:
                break
            time.sleep(0.5)
        if not stored.exists():
            print("FAIL: the file never appeared under its final name")
            return 1
        if stored.read_bytes() != data:
            print("FAIL: stored content differs from the uploaded bytes")
            return 1
        leftovers = [p.name for p in (tmp / "mnt").iterdir() if p.name.endswith(".part")]
        if leftovers:
            print(f"FAIL: scratch files left behind: {leftovers}")
            return 1
        print(f"ok: responded in {elapsed:.2f}s while the move took seconds; "
              "file landed intact")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
