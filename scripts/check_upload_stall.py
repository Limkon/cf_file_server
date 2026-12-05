#!/usr/bin/env python3
"""Guard: an upload that stalls after the bytes are out must keep reporting.

Real report: a 5MB+ file stuck at 99% forever on real hardware. The bytes had
all left the browser; the response never came back and nothing timed out, so
the bar sat on one number with no explanation and no retry.

The page now (a) shows a ticking "waiting for the server" counter, (b) runs a
progress watchdog instead of a whole-request timeout -- a fixed timeout capped
legitimate slow transfers and was itself the >5MB failure -- and (c) labels
retries with their reason and attempt number.

Regression this guards: xhr.timeout=90000 bounded the ENTIRE request, so any 5MB
file that needed more than 90s over a slow tunnel was aborted, retried 3x and
reported as failed. The request must therefore carry no timeout, and the stall
must be detected by silence alone.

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
  let assignedTimeout=0;
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',beforeParse(w){
    w.XMLHttpRequest=function(){
      const s=this; s.upload={}; s.responseType=''; s.status=0; s.responseText='';
      s.timeout=0;
      s.open=function(){};
      s.abort=function(){ if(s.onabort)s.onabort(); };
      s.send=function(body){
        assignedTimeout=s.timeout;
        if(s.upload.onprogress)s.upload.onprogress({lengthComputable:true,loaded:body.size});
        // Bytes are out, the response never arrives -- and no event ever
        // fires. Only the page's own watchdog can notice this.
      };
    };
    w.alert=()=>{};
    w.location.reload=()=>{};
  }});
  const W=dom.window, D=W.document;
  await new Promise(r=>setTimeout(r,300));
  // Shrink the idle threshold so the watchdog fires inside the test window
  // instead of after the real three minutes.
  W.STALL_MS=2500;
  const obs=setInterval(()=>{
    const t=D.getElementById('progText');
    if(t&&t.textContent)states.push(t.textContent);
  },200);
  W.uploadSelected([{f:new Blob([Buffer.alloc(SIZE)]),rel:'stall.bin'}]).catch(()=>{});
  await new Promise(r=>setTimeout(r,9000));
  clearInterval(obs);
  console.log(JSON.stringify({states:states,timeout:assignedTimeout}));
  process.exit(0);
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));});
"""


SLOW = r"""
const {JSDOM}=require('jsdom');
const BASE=process.env.BASE;
const AUTH='Basic '+Buffer.from('admin:pw').toString('base64');
const SIZE=6*1024*1024;
(async()=>{
  const html=await (await fetch(BASE+'/d',{headers:{Authorization:AUTH}})).text();
  const states=[]; let aborted=0, done=null;
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',beforeParse(w){
    w.XMLHttpRequest=function(){
      const s=this; s.upload={}; s.responseType=''; s.status=200; s.responseText='';
      s.timeout=0;
      s.abort=function(){ aborted++; if(s.onabort)s.onabort(); };
      s.open=function(){};
      s.send=function(body){
        // A slow but healthy tunnel: total time well past STALL_MS, but bytes
        // keep moving the whole way.
        let loaded=0;
        const step=Math.max(1,Math.floor(body.size/40));
        const t=setInterval(()=>{
          loaded=Math.min(body.size,loaded+step);
          if(s.upload.onprogress)s.upload.onprogress({lengthComputable:true,loaded:loaded});
          if(loaded>=body.size){
            clearInterval(t);
            s.responseText=JSON.stringify({ok:true});
            if(s.onload)s.onload();
          }
        },400);
      };
    };
    w.alert=()=>{}; w.location.reload=()=>{};
  }});
  const W=dom.window, D=W.document;
  await new Promise(r=>setTimeout(r,300));
  W.STALL_MS=2500;
  const obs=setInterval(()=>{const t=D.getElementById('progText'); if(t&&t.textContent)states.push(t.textContent);},150);
  done=await W.uploadSelected([{f:new Blob([Buffer.alloc(SIZE)]),rel:'slow.bin'}]).then(r=>'resolved').catch(e=>'rejected:'+String(e));
  clearInterval(obs);
  console.log(JSON.stringify({states:states,aborted:aborted,done:done}));
  process.exit(0);
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));process.exit(1);});
"""


def run_harness(node: str, tmp: Path, name: str, src: str) -> dict:
    path = tmp / f"{name}.js"
    path.write_text(src, encoding="utf-8")
    env = dict(os.environ, BASE=f"http://127.0.0.1:{PORT}")
    env["NODE_PATH"] = str(ROOT / "node_modules")
    out = subprocess.run([node, str(path)], capture_output=True, text=True,
                         timeout=120, env=env)
    line = [l for l in out.stdout.splitlines() if l.startswith("{")]
    if not line:
        raise SystemExit(f"{name}: harness produced no result\n{(out.stderr or '')[-400:]}")
    return json.loads(line[-1])

def fetch_page_js() -> str:
    """The page's inline JS, as the server actually serves it."""
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}/d")
    req.add_header("Authorization", "Basic " + base64.b64encode(b"admin:pw").decode())
    return urllib.request.urlopen(req, timeout=10).read().decode("utf-8", "replace")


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
        if res.get("timeout"):
            print(f"FAIL: the upload request sets xhr.timeout={res['timeout']}; "
                  "a whole-request cap aborts slow 5MB+ uploads")
            return 1
        print("ok: no whole-request timeout; watchdog is the only give-up path")
        speeds = {s.split("· ")[1].split(" MB/s")[0] for s in waiting}
        if len(speeds) > 1:
            print(f"FAIL: the speed kept decaying while waiting ({sorted(speeds)})")
            return 1
        if not any("长时间无进展" in s for s in states):
            print("FAIL: silence never tripped the idle watchdog")
            for st in states[:8]:
                print("   state: " + st)
            return 1
        js = fetch_page_js()
        for needle, why in (
            ("STALL_MS", "no idle watchdog constant"),
            ("lastActive=Date.now()", "progress never refreshes the watchdog"),
            ("xhr.abort()", "the watchdog never aborts a dead request"),
            ("长时间无进展", "the watchdog retry has no reason label"),
        ):
            if needle not in js:
                print(f"FAIL: {why} ({needle!r} missing)")
                return 1
        if "xhr.timeout=" in js:
            print("FAIL: a whole-request timeout is back in the upload code")
            return 1
        print(f"ok: stalled upload reported {len(set(states))} states, "
              f"ticked {len(seconds)}s on silence alone; idle watchdog wired")

        slow = run_harness(node, tmp, "slow", SLOW)
        if slow.get("fatal"):
            print(f"FAIL: slow harness: {slow['fatal']}")
            return 1
        if slow.get("aborted"):
            print("FAIL: a slow but progressing upload was aborted by the watchdog")
            return 1
        if any("长时间无进展" in s for s in slow.get("states") or []):
            print("FAIL: a slow but progressing upload reported 'no progress'")
            return 1
        if slow.get("done") != "resolved":
            print(f"FAIL: a slow but progressing upload did not finish ({slow.get('done')})")
            return 1
        if not any("%" in s for s in slow.get("states") or []):
            print("FAIL: the slow upload showed no progress at all")
            return 1
        print(f"ok: slow-but-moving upload ran to completion "
              f"({len(slow['states'])} progress states, 0 aborts)")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
