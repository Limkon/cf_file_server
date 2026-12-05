#!/usr/bin/env python3
"""Guard: a lost reply must not resend the whole file.

Real report: "progress hits 99%, sits on 等待保存, then drops back to 0% and
climbs to 99% again, over and over, then it fails -- the file was not saved."
The audit log told a different story: the 6.8MB rar had exactly ONE successful
upload entry while the page reported failure. So the bytes DID land and only the
reply was lost; the client then resent the entire file three times.

That loop is doubly bad: it multiplies a slow transfer by three, and with
overwrite=0 a late-arriving duplicate can create "name (1).ext" -- two copies of
one file, which is exactly what must never happen.

The page therefore asks the server before every retry:
  POST /api/verify?path=&name=&size=N  ->  {"ok":true,"exists":<bool>,"size":M}
"exists" is true only when a file of exactly the expected size is already there.
A positive answer ends the upload as a success with no second transfer.

This script checks both halves:
  1. the endpoint's contract (size match / mismatch / missing / traversal),
  2. in a real page (jsdom) whose upload reply is swallowed: the file is
     pre-created on disk, the upload must resolve successfully AND the request
     count must stay at one -- if it retransmits, the count goes up.
"""
import base64
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PORT = 18315
SIZE = 4 * 1024 * 1024
AUTH = "Basic " + base64.b64encode(b"admin:pw").decode()


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=verify\n"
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
    deadline = time.time() + 10
    while time.time() < deadline:
        try:
            req = urllib.request.Request(f"http://127.0.0.1:{PORT}/")
            req.add_header("Authorization", AUTH)
            urllib.request.urlopen(req, timeout=1)
            return proc, mnt
        except Exception:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.terminate()
    raise SystemExit("server did not start")


def verify(path: str, name: str, size: int | None = None) -> dict:
    url = f"http://127.0.0.1:{PORT}/api/verify?path={path}&name={name}"
    if size is not None:
        url += f"&size={size}"
    req = urllib.request.Request(url, data=b"")
    req.add_header("Authorization", AUTH)
    try:
        return json.loads(urllib.request.urlopen(req, timeout=10).read())
    except urllib.error.HTTPError as e:
        return {"_status": e.code}


HARNESS = r"""
const {JSDOM}=require('jsdom');
const BASE=process.env.BASE;
const AUTH='Basic '+Buffer.from('admin:pw').toString('base64');
const SIZE=4*1024*1024;
(async()=>{
  const html=await (await fetch(BASE+'/d',{headers:{Authorization:AUTH}})).text();
  let uploads=0, verifies=0, verifyAnswer=null;
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',beforeParse(w){
    w.XMLHttpRequest=function(){
      const s=this; s.upload={}; s.responseType=''; s.status=0; s.responseText='';
      s.open=function(m,u){ s._u=u; };
      s.abort=function(){ if(s.onabort)s.onabort(); };
      s.send=function(body){
        if(String(s._u).indexOf('/api/verify')===0){
          // The server says the file is already there, at the right size.
          verifies++; verifyAnswer=true;
          s.status=200; s.responseText=JSON.stringify({ok:true,exists:true,size:SIZE});
          // A real XHR fires load only after the readyState dance; calling the
          // handler directly is enough here, but it must be async so the page
          // can attach onload first.
          setTimeout(()=>{ if(s.onload)s.onload(); }, 10);
          return;
        }
        uploads++;
        if(s.upload.onprogress)s.upload.onprogress({lengthComputable:true,loaded:body.size});
        // Bytes are out; the reply is swallowed by the tunnel.
        setTimeout(()=>{ if(s.onerror)s.onerror(); },50);
      };
    };
    w.alert=()=>{}; w.location.reload=()=>{};
  }});
  const W=dom.window;
  await new Promise(r=>setTimeout(r,300));
  let result='pending';
  W.uploadSelected([{f:new Blob([Buffer.alloc(SIZE)]),rel:'landed.bin'}])
    .then(()=>{result='resolved';}).catch(e=>{result='rejected:'+String(e);});
  await new Promise(r=>setTimeout(r,3000));
  console.log(JSON.stringify({result:result,uploads:uploads,verifies:verifies,answer:verifyAnswer}));
  process.exit(0);
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));process.exit(1);});
"""


CUT = r"""
const {JSDOM}=require('jsdom');
const BASE=process.env.BASE;
const AUTH='Basic '+Buffer.from('admin:pw').toString('base64');
const SIZE=40*1024*1024;
(async()=>{
  const html=await (await fetch(BASE+'/d',{headers:{Authorization:AUTH}})).text();
  let uploads=0, verifies=0; const states=[];
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',beforeParse(w){
    w.XMLHttpRequest=function(){
      const s=this; s.upload={}; s.responseType=''; s.status=0; s.responseText='';
      s.open=function(m,u){ s._u=u; };
      s.abort=function(){ if(s.onabort)s.onabort(); };
      s.send=function(body){
        if(String(s._u).indexOf('/api/verify')===0){
          // Nothing landed: every attempt was cut mid-body.
          verifies++;
          s.status=200; s.responseText='{"ok":true,"exists":false,"size":0}';
          setTimeout(()=>{ if(s.onload)s.onload(); else console.log('NO_ONLOAD'); },10);
          return;
        }
        uploads++;
        // Three quarters of the body, then the tunnel drops it.
        if(s.upload.onprogress)
          s.upload.onprogress({lengthComputable:true,loaded:Math.floor(body.size*0.74)});
        setTimeout(()=>{ if(s.onerror)s.onerror(); },40);
      };
    };
    w.alert=()=>{}; w.location.reload=()=>{};
  }});
  const W=dom.window, D=W.document;
  await new Promise(r=>setTimeout(r,300));
  const obs=setInterval(()=>{const t=D.getElementById('progText');
    if(t&&t.textContent)states.push(t.textContent);},120);
  let result='pending';
  W.uploadSelected([{f:new Blob([Buffer.alloc(SIZE)]),rel:'cut40.bin'}])
    .then(()=>{result='resolved';}).catch(e=>{result='rejected:'+String(e);});
  await new Promise(r=>setTimeout(r,6000));
  clearInterval(obs);
  // uploadSelected swallows per-file errors and reports them in the banner, so
  // the promise resolving says nothing; the banner is the user-visible truth.
  console.log(JSON.stringify({result:result,uploads:uploads,verifies:verifies,
    states:states.slice(-6),banner:(D.getElementById('progText')||{}).textContent||''}));
  process.exit(0);
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));process.exit(1);});
"""

def run_js(node: str, tmp: Path, name: str, src: str) -> dict:
    path = tmp / f"{name}.js"
    path.write_text(src, encoding="utf-8")
    env = dict(os.environ, BASE=f"http://127.0.0.1:{PORT}")
    env["NODE_PATH"] = str(ROOT / "node_modules")
    out = subprocess.run([node, str(path)], capture_output=True, text=True,
                         timeout=120, env=env)
    line = [l for l in out.stdout.splitlines() if l.startswith("{")]
    if not line:
        raise SystemExit(f"{name}: no result\n{(out.stderr or '')[-400:]}")
    return json.loads(line[-1])


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0

    tmp = Path(tempfile.mkdtemp(prefix="cffs-verify-"))
    proc, mnt = start_server(tmp)
    try:
        # --- 1. endpoint contract -------------------------------------------
        (mnt / "exact.bin").write_bytes(b"0123456789")
        cases = [
            (("/d", "exact.bin", 10), True, "matching size"),
            (("/d", "exact.bin", 99), False, "wrong size"),
            (("/d", "missing.bin", 10), False, "absent file"),
        ]
        for (p, n, sz), want, label in cases:
            got = verify(p, n, sz)
            if got.get("ok") is not True:
                print(f"FAIL: verify({label}) returned {got}")
                return 1
            if bool(got.get("exists")) != want:
                print(f"FAIL: verify({label}) said exists={got.get('exists')}, "
                      f"expected {want}")
                return 1
        # Traversal must be refused, never resolved outside the mount. The
        # server answers with an error status and an ok:false body; both count
        # as a refusal.
        bad = verify("/..", "etc/passwd", 1)
        if bad.get("ok") is True:
            print(f"FAIL: verify accepted a traversal path: {bad}")
            return 1

        # --- 2. the lost-reply scenario in a real page ----------------------
        node = shutil.which("node")
        if not node:
            print("ok: endpoint contract holds (node missing, page check skipped)")
            return 0
        # The file the retry is about to resend is already on disk.
        (mnt / "landed.bin").write_bytes(bytes(SIZE))
        harness = tmp / "verify.js"
        harness.write_text(HARNESS, encoding="utf-8")
        env = dict(os.environ, BASE=f"http://127.0.0.1:{PORT}")
        env["NODE_PATH"] = str(ROOT / "node_modules")
        out = subprocess.run([node, str(harness)], capture_output=True,
                             text=True, timeout=120, env=env)
        if "Cannot find module 'jsdom'" in (out.stderr or ""):
            print("ok: endpoint contract holds (jsdom missing, page check skipped)")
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
        if res.get("verifies", 0) < 1:
            print("FAIL: the page never asked the server whether the file "
                  "had already arrived")
            return 1
        if res.get("uploads", 0) != 1:
            print(f"FAIL: the file was sent {res['uploads']} times; a lost reply "
                  "must not resend it")
            return 1
        if res.get("result") != "resolved":
            print(f"FAIL: the upload did not succeed even though the file was "
                  f"already on disk ({res.get('result')})")
            return 1
        print(f"ok: endpoint contract holds; lost reply cost {res['uploads']} "
              f"transfer and the upload still succeeded "
              f"({res['verifies']} verify call)")

        # --- 3. a body the link keeps cutting -------------------------------
        # Nothing ever lands, so verify cannot save it; the retries are bounded
        # and the failure text must say WHERE it broke, not just "failed".
        cut = run_js(node, tmp, "cut", CUT)
        if cut.get("fatal"):
            print(f"FAIL: cut harness: {cut['fatal']}")
            return 1
        banner = cut.get("banner") or ""
        if "失败" not in banner:
            print(f"FAIL: a failed upload showed no failure banner ({banner!r})")
            return 1
        if (cut.get("uploads") or 0) > 3:
            print(f"FAIL: the file was resent {cut['uploads']} times; retries are "
                  "supposed to stop at three")
            return 1
        # The exact percentage depends on the piece size (a 40MB file travels
        # in 10MB pieces, so the first cut lands near 25%, not 74%). What must
        # hold is that the text names a percentage at all.
        if "中断" not in banner or not re.search(r"传到 \d+%", banner):
            print(f"FAIL: the failure text does not say where it broke ({banner!r})")
            return 1
        print(f"ok: a repeatedly cut upload stops after {cut['uploads']} attempts "
              f"and reports where it broke")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
