#!/usr/bin/env python3
"""Guard: an upload that stalls after the bytes are out must keep reporting.

Real report: a 5MB+ file stuck at 99% forever on real hardware. The bytes had
all left the browser; the response never came back and nothing timed out, so
the bar sat on one number with no explanation and no retry.

The page now (a) shows a ticking "waiting for the server" counter, (b) puts an
explicit timeout on every upload request so a dead tunnel retries instead of
hanging, and (c) labels retries with their reason and attempt number.

This script loads the real page in jsdom, makes the response never arrive, and
requires those three behaviours. jsdom is optional: the script skips when it is
not installed so the C build never depends on npm.
"""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18309


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=stall\n"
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
            return proc
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


HARNESS = r"""
const {JSDOM}=require('jsdom');
const BASE=process.env.BASE;
const AUTH='Basic '+Buffer.from('admin:pw').toString('base64');
const SIZE=6*1024*1024;
(async()=>{
  const html=await (await fetch(BASE+'/d',{headers:{Authorization:AUTH}})).text();
  const states=[];
  let timeouts=0, assignedTimeout=0;
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',beforeParse(w){
    w.XMLHttpRequest=function(){
      const s=this; s.upload={}; s.responseType=''; s.status=0; s.responseText='';
      s.timeout=0;
      s.open=function(){};
      s.send=function(body){
        assignedTimeout=s.timeout;
        if(s.upload.onprogress)s.upload.onprogress({lengthComputable:true,loaded:body.size});
        // Bytes are out, the response never arrives.
        setTimeout(()=>{ timeouts++; if(s.ontimeout)s.ontimeout(); }, 1200);
      };
    };
    w.alert=()=>{};
    w.location.reload=()=>{};
  }});
  const W=dom.window, D=W.document;
  await new Promise(r=>setTimeout(r,300));
  const obs=setInterval(()=>{
    const t=D.getElementById('progText');
    if(t&&t.textContent)states.push(t.textContent);
  },200);
  W.uploadSelected([{f:new Blob([Buffer.alloc(SIZE)]),rel:'stall.bin'}]).catch(()=>{});
  await new Promise(r=>setTimeout(r,5000));
  clearInterval(obs);
  console.log(JSON.stringify({states:states,timeout:assignedTimeout,timeouts:timeouts}));
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));});
"""


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0
    node = shutil.which("node")
    if not node:
        print("skip: node not installed")
        return 0
    tmp = Path(tempfile.mkdtemp(prefix="cffs-stall-"))
    proc = start_server(tmp)
    try:
        harness = tmp / "stall.js"
        harness.write_text(HARNESS, encoding="utf-8")
        env = dict(os.environ, BASE=f"http://127.0.0.1:{PORT}")
        env["NODE_PATH"] = str(ROOT / "node_modules")
        out = subprocess.run([node, str(harness)], capture_output=True,
                             text=True, timeout=120, env=env)
        if "Cannot find module 'jsdom'" in (out.stderr or ""):
            print("skip: jsdom not installed (npm install jsdom)")
            return 0
        line = [l for l in out.stdout.splitlines() if l.startswith("{")]
        if not line:
            print("FAIL: harness produced no result")
            print((out.stderr or "")[-400:])
            return 1
        res = json.loads(line[-1])
        if res.get("fatal"):
            print(f"FAIL: {res['fatal']}")
            return 1
        states = res.get("states") or []
        waiting = [s for s in states if "正在等待服务器保存" in s]
        if not waiting:
            print("FAIL: no 'waiting for server' message appeared")
            return 1
        seconds = {s.split("保存 ")[1].split("s")[0] for s in waiting}
        if len(seconds) < 2:
            print(f"FAIL: the waiting counter never ticked ({sorted(seconds)})")
            return 1
        if not res.get("timeout"):
            print("FAIL: the upload request has no timeout; a dead link hangs forever")
            return 1
        if res.get("timeouts", 0) < 2:
            print("FAIL: a stalled upload was never retried")
            return 1
        if not any("重试" in s for s in states):
            print("FAIL: the retry reason was never shown")
            return 1
        speeds = {s.split("· ")[1].split(" MB/s")[0] for s in waiting}
        if len(speeds) > 1:
            print(f"FAIL: the speed kept decaying while waiting ({sorted(speeds)})")
            return 1
        print(f"ok: stalled upload reported {len(set(states))} states, "
              f"ticked {len(seconds)}s, timed out and retried")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
