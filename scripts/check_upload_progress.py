#!/usr/bin/env python3
"""Guard: dropping a big folder must not freeze the progress box.

`collectEntries` walked a dropped folder with one synchronous recursion per
file. A folder with a couple of thousand files blew the JS stack ("Maximum
call stack size exceeded"), the completion callback never ran, and the upload
progress box stayed on "正在读取拖入的文件..." forever with nothing uploaded.

This script loads the real page in jsdom, drops a 2000-file folder, and
requires that:
  * no uncaught stack overflow happens,
  * the progress text actually changes over time,
  * uploads are attempted.

jsdom is required; the script skips quietly when it is not installed so the
C build never depends on npm.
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
PORT = 18305


def start_server(tmp: Path):
    mnt = tmp / "mnt"
    mnt.mkdir()
    cfg = tmp / "config.ini"
    cfg.write_text(
        "bind_addr=127.0.0.1\n"
        f"port={PORT}\n"
        "title=prog\n"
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
function mkfile(name){return {name,isDirectory:false,isFile:true,
  createReader(){throw new Error('not a dir');},
  file(cb){cb({name,size:1024,slice:(a,b)=>({size:b-a})});}};}
function mkdir(name,children){return {name,isDirectory:true,isFile:false,
  createReader(){let first=true;return{readEntries(cb){
    if(!first)return cb([]);first=false;cb(children);}};}};}
(async()=>{
  const html=await (await fetch(BASE+'/d',{headers:{Authorization:AUTH}})).text();
  const errors=[];
  const dom=new JSDOM(html,{url:BASE+'/d',runScripts:'dangerously',
    beforeParse(w){
      w.XMLHttpRequest=function(){const s=this;
        s.upload={};s.responseType='';s.status=200;s.responseText='{"ok":true}';
        s.open=function(){};s.send=function(){
          if(s.upload.onprogress)s.upload.onprogress({lengthComputable:true,loaded:512});
          setTimeout(()=>{s.onload&&s.onload();},0);};};
      w.alert=()=>{};w.location.reload=()=>{};
      w.addEventListener('error',e=>errors.push(String(e.message||e)));
    }});
  const W=dom.window;
  await new Promise(r=>setTimeout(r,300));
  if(W.addEventListener===undefined) throw new Error('page did not load');
  const texts=[];
  const files=[];for(let i=0;i<2000;i++)files.push(mkfile('f'+i+'.txt'));
  const ev=new W.Event('drop',{bubbles:true,cancelable:true});
  Object.defineProperty(ev,'dataTransfer',{value:{types:['Files'],files:[],
    items:[{kind:'file',webkitGetAsEntry:()=>mkdir('many',files)}]}});
  W.document.dispatchEvent(ev);
  for(let i=0;i<200;i++){
    await new Promise(r=>setTimeout(r,40));
    const t=W.document.getElementById('progText');
    if(t&&texts[texts.length-1]!==t.textContent)texts.push(t.textContent);
  }
  console.log(JSON.stringify({errors:errors.slice(0,3),texts:texts}));
})().catch(e=>{console.log(JSON.stringify({fatal:String(e)}));process.exit(0);});
"""


def main() -> int:
    if not (ROOT / "cf_file_server").exists():
        print("skip: cf_file_server not built")
        return 0
    node = shutil.which("node")
    if not node:
        print("skip: node not installed")
        return 0
    tmp = Path(tempfile.mkdtemp(prefix="cffs-prog-"))
    proc = start_server(tmp)
    try:
        harness = tmp / "prog.js"
        harness.write_text(HARNESS, encoding="utf-8")
        env = dict(os.environ, BASE=f"http://127.0.0.1:{PORT}")
        # jsdom lives wherever the caller installed it; resolve from this script.
        env["NODE_PATH"] = str(ROOT / "node_modules")
        try:
            out = subprocess.run([node, str(harness)], capture_output=True,
                                 text=True, timeout=120, env=env)
        except subprocess.TimeoutExpired:
            print("FAIL: page never finished reading the dropped folder")
            return 1
        if "Cannot find module 'jsdom'" in (out.stderr or ""):
            print("skip: jsdom not installed (npm install jsdom)")
            return 0
        line = [l for l in out.stdout.splitlines() if l.startswith("{")]
        if not line:
            print("FAIL: harness produced no result")
            print((out.stderr or "")[-500:])
            return 1
        res = json.loads(line[-1])
        if res.get("fatal"):
            print(f"FAIL: {res['fatal']}")
            return 1
        texts = res.get("texts") or []
        joined = " ".join(texts)
        if "Maximum call stack" in joined or any("Maximum call stack" in e for e in res.get("errors") or []):
            print("FAIL: stack overflow while reading the folder")
            return 1
        if any("slice is not a function" in t for t in texts):
            print("FAIL: upload never started (Files were rejected)")
            return 1
        if len(texts) < 3:
            print(f"FAIL: progress text barely changed ({len(texts)} states)")
            return 1
        if not any("已找到" in t for t in texts):
            print("FAIL: no scan progress was reported")
            return 1
        if not any("上传完成" in t or "失败" in t for t in texts):
            print("FAIL: upload never finished")
            return 1
        print(f"ok: 2000-file drop reported progress through {len(texts)} states")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
