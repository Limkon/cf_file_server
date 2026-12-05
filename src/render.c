#include "render.h"
#include "trash.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *COMMON_CSS =
    "*{box-sizing:border-box}"
    "body{margin:0;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI','PingFang SC','Microsoft YaHei',sans-serif;"
    "background:#f3f5f9;color:#1e293b;line-height:1.5}"
    ".wrap{width:100%;max-width:1200px;margin:0 auto;padding:clamp(8px,2vw,20px) clamp(8px,2vw,18px) clamp(28px,5vw,52px)}"
    ".topbar{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:12px;"
    "background:#fff;padding:14px 18px;border-radius:12px;box-shadow:0 2px 10px rgba(15,23,42,.05);margin-bottom:14px}"
    ".brand{display:flex;align-items:center;gap:10px;font-weight:700;font-size:clamp(16px,2vw,18px);color:#0f172a;text-decoration:none;min-width:0}"
    ".crumbs{display:flex;flex-wrap:wrap;align-items:center;gap:6px;font-size:14px;background:#fff;padding:10px 16px;"
    "border-radius:10px;box-shadow:0 1px 6px rgba(15,23,42,.04);margin-bottom:14px}"
    ".crumbs a{color:#2563eb;text-decoration:none;font-weight:500}.crumbs a:hover{text-decoration:underline}"
    ".crumbs span.sep{color:#94a3b8}"
    ".toolbar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;max-width:100%}"
    "input[type=text]{max-width:100%;min-width:0;padding:8px 12px;border:1px solid #cbd5e1;border-radius:8px;font-size:14px;outline:none}"
    "input[type=text]:focus{border-color:#2563eb}"
    ".btn{display:inline-flex;align-items:center;gap:5px;padding:8px 13px;border-radius:8px;border:none;"
    "font-size:13px;font-weight:600;cursor:pointer;text-decoration:none;background:#e2e8f0;color:#1e293b;transition:.15s}"
    ".btn:hover{filter:brightness(.95)}"
    ".btn-primary{background:#2563eb;color:#fff}"
    ".btn-danger{background:#fee2e2;color:#dc2626}"
    ".card{background:#fff;border-radius:12px;box-shadow:0 2px 10px rgba(15,23,42,.05);overflow:hidden}"
    /* A lone card used to stretch to the full 1200px wrap, leaving ~1000px of
     * empty space between the status badge and the buttons. Cap the column
     * width instead: one mount now gets a normal 360px card, several still
     * fill the row. */
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,280px),360px));"
    "justify-content:start;gap:clamp(10px,1.5vw,14px)}"
    ".drive-card{background:#fff;border-radius:12px;padding:16px 18px;box-shadow:0 2px 10px rgba(15,23,42,.05);"
    "display:flex;flex-direction:column;justify-content:space-between;gap:10px;border:1px solid #e2e8f0;transition:.15s}"
    ".drive-card:hover{border-color:#93c5fd;transform:translateY(-1px)}"
    ".drive-title{font-size:17px;font-weight:700;color:#0f172a;text-decoration:none;display:flex;align-items:center;gap:10px;min-width:0}"
    /* Fixed square icon: an inline emoji inherits the 17px font size, so it
     * never looked like an icon and the title row read as one long line.
     * width == height and flex:0 0 auto keep it square whatever the title is. */
    ".drive-ico{flex:0 0 auto;width:36px;height:36px;border-radius:9px;background:#eff6ff;"
    "display:grid;place-items:center;font-size:18px;line-height:1}"
    ".drive-path{font-size:12px;color:#64748b;word-break:break-all;background:#f8fafc;padding:4px 8px;border-radius:6px}"
    ".badge-ok{font-size:12px;color:#16a34a;font-weight:600}.badge-off{font-size:12px;color:#dc2626;font-weight:600}"
    "table{width:100%;border-collapse:collapse}"
    "th,td{padding:11px 14px;text-align:left;border-bottom:1px solid #f1f5f9;font-size:14px}"
    "th{background:#f8fafc;color:#64748b;font-weight:600;font-size:12px;text-transform:uppercase}"
    "tr:hover td{background:#f8fafc}"
    ".fname{display:inline-flex;align-items:center;gap:8px;color:#0f172a;text-decoration:none;font-weight:500;word-break:break-all}"
    ".fname:hover{color:#2563eb}"
    ".actions{display:flex;gap:6px;justify-content:flex-end;white-space:nowrap}"
    ".meta{color:#64748b;font-size:13px;white-space:nowrap}"
    "#progBox{display:none;background:#eff6ff;border:1px solid #bfdbfe;border-radius:10px;padding:12px 16px;margin-bottom:14px}"
    ".bar-bg{height:8px;background:#dbeafe;border-radius:4px;overflow:hidden;margin-top:8px}"
    ".bar-fg{height:100%;width:0%;background:#2563eb;transition:width .15s}"
    ".modal{display:none;position:fixed;inset:0;background:rgba(15,23,42,.65);z-index:50;align-items:center;justify-content:center;padding:16px}"
    ".modal.open{display:flex}"
    ".modal-box{background:#fff;border-radius:12px;max-width:860px;width:100%;padding:18px;max-height:90vh;display:flex;flex-direction:column;gap:12px}"
    ".modal-head{display:flex;justify-content:space-between;align-items:center;font-weight:700}"
    ".modal-body{overflow:auto;display:flex;justify-content:center;align-items:center;min-height:180px;background:#0f172a;border-radius:8px}"
    ".modal-body video,.modal-body img,.modal-body iframe{max-width:100%;max-height:72vh}";

static const char *MOBILE_CSS =
    "@media(max-width:960px) and (min-width:769px){th,td{padding:10px 9px}.hide-sm{display:none}.toolbar{max-width:70%}}"
    "@media(max-width:768px){"
    "body{background:#eef2f7}.wrap{padding:8px 8px 28px}.topbar{padding:12px;border-radius:10px;gap:10px}"
    ".brand{width:100%;font-size:17px}.toolbar{width:100%;display:grid;grid-template-columns:1fr 1fr;gap:8px}"
    ".toolbar input[type=text]{grid-column:1/-1;width:100%;min-width:0}.toolbar .btn,.toolbar button{justify-content:center;width:100%;padding:9px 8px}"
    ".crumbs{padding:9px 10px;flex-wrap:nowrap;overflow-x:auto;white-space:nowrap;-webkit-overflow-scrolling:touch}"
    ".grid{grid-template-columns:1fr;gap:10px}.drive-card{padding:14px}.drive-title{font-size:16px}"
    ".drive-ico{width:32px;height:32px;border-radius:8px;font-size:16px}"
    "#addBox input{width:100%!important;min-width:0!important}#addBox .btn{width:100%;justify-content:center}"
    ".card{background:transparent;box-shadow:none;overflow:visible}table,tbody{display:block;width:100%}thead{display:none}"
    "tbody{display:grid;gap:9px}tbody tr{display:block;background:#fff;border:1px solid #e2e8f0;border-radius:10px;"
    "box-shadow:0 1px 4px rgba(15,23,42,.05);padding:10px}"
    "tbody tr.frow{display:grid;grid-template-columns:minmax(0,1fr) auto;align-items:center;gap:5px 8px}"
    "tbody tr.frow td{display:block;border:0;padding:2px 0;min-width:0}"
    "tbody tr.frow td:first-child{grid-column:1/-1}.hide-sm{display:none!important}"
    "tbody tr.frow td:nth-child(2){grid-column:1;grid-row:2;color:#64748b;font-size:12px}"
    "tbody tr.frow td:nth-child(2)::before{content:'大小: ';color:#94a3b8}"
    "tbody tr.frow td:last-child{grid-column:2;grid-row:2;padding:0}.fname{font-size:14px}"
    ".actions{justify-content:flex-end;flex-wrap:wrap}.actions .btn{padding:6px 10px;font-size:12px}"
    "#progBox{padding:10px 12px}.modal{padding:max(6px,env(safe-area-inset-top)) 6px max(6px,env(safe-area-inset-bottom))}"
    ".modal-box{padding:12px;max-height:94dvh}.modal-body{min-height:140px}"
    "}"
    "@media(max-width:420px){.toolbar{grid-template-columns:1fr}.toolbar input[type=text]{grid-column:1}.actions{gap:4px}"
    ".actions .btn{padding:6px 8px}.drive-card>div:last-child{flex-wrap:wrap;gap:8px}.modal-head{gap:8px}"
    ".drive-ico{width:28px;height:28px;border-radius:7px;font-size:14px}}"
    /* Touch ergonomics: bigger tap targets, safe-area padding for notched phones. */
    "@media(max-width:768px){"
    ".actions .btn,.actions a.btn{min-height:40px;display:inline-flex;align-items:center}"
    ".selbar{padding-bottom:calc(12px + env(safe-area-inset-bottom))}"
    ".crumbs{padding-bottom:calc(9px + env(safe-area-inset-bottom))}"
    ".wrap{padding-bottom:calc(28px + env(safe-area-inset-bottom))}"
    "input[type=text],input[type=password],select{min-height:40px;font-size:16px}"
    "}"
    /* Landscape phones: keep the data table usable instead of one card per row. */
    "@media(max-width:900px) and (orientation:landscape){"
    "tbody{grid-template-columns:1fr 1fr;display:grid}"
    ".wrap{max-width:none}"
    "}";

/* Shared multi-select batch JS (used by both directory and search pages).
 * Kept as one constant so the page scripts stay below the 4095-char
 * -Wpedantic literal limit. Requires REQUIRE_DEL_PASS to be defined. */
static const char *BATCH_JS =
    "function toggleSelAll(src){\n"
    "  document.querySelectorAll('.selBox').forEach(function(c){\n"
    "    var tr=c.closest('tr');\n"
    "    if(!tr||tr.style.display!=='none')c.checked=src.checked;\n"
    "  });\n"
    "  updateSelBar();\n"
    "}\n"
    "function updateSelBar(){\n"
    "  var boxes=document.querySelectorAll('.selBox'),n=0;\n"
    "  boxes.forEach(function(c){if(c.checked)n++;});\n"
    "  document.getElementById('selCount').textContent=n;\n"
    "  document.getElementById('selBar').classList.toggle('open',n>0);\n"
    "  var all=document.getElementById('selAll');\n"
    "  if(all)all.checked=n>0&&n===boxes.length;\n"
    "}\n"
    "function clearSel(){\n"
    "  document.querySelectorAll('.selBox').forEach(function(c){c.checked=false;});\n"
    "  updateSelBar();\n"
    "}\n"
    "async function batchDownload(){\n"
    "  var sel=[];\n"
    "  document.querySelectorAll('.selBox').forEach(function(c){if(c.checked)sel.push(c);});\n"
    "  if(!sel.length)return;\n"
    "  if(sel.length===1&&sel[0].getAttribute('data-isdir')!=='1'){location.href=sel[0].getAttribute('data-url');return;}\n"
    "  var lines=sel.map(function(c){return encodeURIComponent(c.getAttribute('data-path'));});\n"
    "  var btn=document.getElementById('dlSelBtn'),old=btn.textContent;\n"
    "  btn.textContent='正在打包...';btn.disabled=true;\n"
    "  try{\n"
    "    var r=await fetch('/api/download-zip',{method:'POST',headers:{'Content-Type':'text/plain;charset=UTF-8'},body:lines.join('\\n')});\n"
    "    if(!r.ok){var msg='打包下载失败';try{var je=await r.json();msg=je.error||msg;}catch(e){}alert(msg);}\n"
    "    else{var blob=await r.blob(),a=document.createElement('a');\n"
    "    a.href=URL.createObjectURL(blob);a.download='选中文件.zip';document.body.appendChild(a);a.click();\n"
    "    setTimeout(function(){URL.revokeObjectURL(a.href);a.remove();},5000);}\n"
    "  }catch(e){alert('下载失败：网络错误');}\n"
    "  btn.textContent=old;btn.disabled=false;\n"
    "}\n"
    "async function batchDelete(){\n"
    "  var sel=[];\n"
    "  document.querySelectorAll('.selBox').forEach(function(c){if(c.checked)sel.push(c);});\n"
    "  if(!sel.length)return;\n"
    /* Same wording rule as the per-row dialog. */
    "  if(!confirm('确定要删除选中的 '+sel.length+' 项吗？'+(ENABLE_TRASH?'（会先放进回收站，可还原）':'（此操作不可恢复）')))return;\n"
    "  var headers={};\n"
    "  if(REQUIRE_DEL_PASS){var p=prompt('请输入删除密码:');if(p===null)return;headers={'X-CFFS-Delete-Password':p};}\n"
    "  var ok=0,fails=[];\n"
    "  for(var i=0;i<sel.length;i++){\n"
    "    try{\n"
    "      var r=await fetch('/api/delete?path='+encodeURIComponent(sel[i].getAttribute('data-path')),{method:'POST',headers:headers});\n"
    "      var j=await r.json();\n"
    "      if(j.ok)ok++;else fails.push(sel[i].getAttribute('data-name')+'：'+(j.error||'失败'));\n"
    "    }catch(e){fails.push(sel[i].getAttribute('data-name')+'：网络错误');}\n"
    "  }\n"
    "  if(fails.length)alert('成功 '+ok+' 项，失败 '+fails.length+' 项：\\n'+fails.join('\\n'));\n"
    "  location.reload();\n"
    "}\n";

/* Creates a share link for a row (files and folders alike). */
static const char *SHARE_JS =
    "async function shareItem(btn){\n"
    "  var target=btn.getAttribute('data-target');\n"
    "  var hours=prompt('链接有效小时数（留空或 0 = 永久）：','24');\n"
    "  if(hours===null)return;\n"
    "  if(hours==='')hours='0';\n"
    "  var max=prompt('最多允许下载次数（留空或 0 = 不限）：','');\n"
    "  if(max===null)return;\n"
    "  if(max==='')max='0';\n"
    "  var qs='action=create&path='+encodeURIComponent(target)+\n"
    "         '&expire_hours='+encodeURIComponent(hours)+'&max_downloads='+encodeURIComponent(max);\n"
    "  var r=await fetch('/api/share?'+qs,{method:'POST'});\n"
    "  var j=await r.json();\n"
    "  if(!j.ok){alert(j.error||'创建分享失败');return;}\n"
    "  var url=location.origin+j.url;\n"
    "  try{await navigator.clipboard.writeText(url);alert('分享链接已创建并复制到剪贴板：\\n'+url);}\n"
    "  catch(e){prompt('分享链接已创建：',url);}\n"
    "}\n";

/* Rename / move / copy dialogs (shared by the directory page). Kept separate
 * from BATCH_JS so no literal exceeds the -Wpedantic 4095-char limit. */
static const char *FILEOP_JS =
    "async function fileopPost(qs){\n"
    "  var headers={};\n"
    /* Moving/renaming removes the entry from its old place, so the server
     * requires the delete password for those two actions as well. */
    "  if(REQUIRE_DEL_PASS&&/action=(move|rename)/.test(qs)){\n"
    "    var dp=prompt('请输入删除密码:');\n"
    "    if(dp===null)return false;\n"
    "    headers={'X-CFFS-Delete-Password':dp};\n"
    "  }\n"
    "  var r=await fetch('/api/fileop?'+qs,{method:'POST',headers:headers});\n"
    "  var j=await r.json();\n"
    "  if(!j.ok){alert(j.error||'操作失败');return false;}\n"
    "  location.reload();\n"
    "  return true;\n"
    "}\n"
    "async function renameItem(btn){\n"
    "  var target=btn.getAttribute('data-target'),old=btn.getAttribute('data-name');\n"
    "  var name=prompt('重命名为：',old);\n"
    "  if(name===null||name===old||name==='')return;\n"
    "  await fileopPost('action=rename&path='+encodeURIComponent(target)+'&name='+encodeURIComponent(name));\n"
    "}\n"
    "async function moveCopyItem(btn,kind){\n"
    "  var target=btn.getAttribute('data-target');\n"
    "  var label=kind==='copy'?'复制到（目标目录虚拟路径）':'移动到（目标目录虚拟路径）';\n"
    "  var dest=prompt(label+'，例如 /D盘/备份 或 /D盘：','/');\n"
    "  if(dest===null||dest==='')return;\n"
    "  if(dest.charAt(0)!=='/')dest='/'+dest;\n"
    "  await fileopPost('action='+kind+'&path='+encodeURIComponent(target)+'&dest='+encodeURIComponent(dest));\n"
    "}\n";

/* Grid (tile) view: the default listing. Tiles carry no action buttons — a
 * right-click (or long-press on touch) opens a context menu instead, so the
 * tiles stay clean. The detailed table remains available via the view switch. */
static const char *GRID_CSS =
    ".views{display:inline-flex;border:1px solid #cbd5e1;border-radius:8px;overflow:hidden;background:#fff}"
    ".views button{border:0;background:transparent;padding:7px 12px;font-size:13px;font-weight:600;"
    "color:#64748b;cursor:pointer;display:inline-flex;align-items:center;gap:5px}"
    ".views button.on{background:#2563eb;color:#fff}"
    /* Drop zone feedback: without it the user cannot tell whether the page
     * accepts the file being dragged. */
    ".dropzone{position:fixed;inset:0;z-index:70;display:none;align-items:center;justify-content:center;"
    "background:rgba(37,99,235,.12);border:3px dashed #2563eb;pointer-events:none}"
    ".dropzone.on{display:flex}"
    ".dropzone .dz-box{background:#fff;padding:22px 34px;border-radius:14px;font-size:15px;font-weight:700;"
    "color:#1d4ed8;box-shadow:0 12px 40px rgba(15,23,42,.2);text-align:center;line-height:1.7}"
    ".dropzone .dz-sub{display:block;font-size:12px;font-weight:500;color:#64748b;margin-top:4px}"
    ".tiles{display:grid;grid-template-columns:repeat(auto-fill,minmax(132px,1fr));gap:10px;margin-top:12px}"
    ".tile{position:relative;background:#fff;border:1px solid #e2e8f0;border-radius:12px;padding:14px 8px 10px;"
    "text-align:center;cursor:pointer;transition:.15s;user-select:none;-webkit-touch-callout:none}"
    ".tile:hover{border-color:#93c5fd;transform:translateY(-1px);box-shadow:0 4px 14px rgba(15,23,42,.08)}"
    ".tile.sel{border-color:#2563eb;background:#eff6ff}"
    ".tile .t-ico{font-size:34px;line-height:1;display:block;margin-bottom:8px}"
    ".tile .t-name{font-size:13px;font-weight:600;color:#0f172a;word-break:break-all;display:-webkit-box;"
    "-webkit-line-clamp:2;-webkit-box-orient:vertical;overflow:hidden;line-height:1.35}"
    ".tile .t-meta{font-size:11px;color:#94a3b8;margin-top:4px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
    /* Checkboxes stay hidden until the user turns on multi-select, so the
     * grid reads as a gallery rather than a form. */
    ".t-chk{display:none}"
    "body.multisel .t-chk{display:block;position:absolute;top:7px;left:7px;width:16px;height:16px;"
    "margin:0;cursor:pointer;accent-color:#2563eb}"
    "body.multisel .tile{padding-top:26px}"
    /* Every selector is hidden together, including the header's select-all,
     * so a hidden row box never sits under a visible "select all". */
    "td .selBox,#selAll{display:none}"
    "body.multisel td .selBox,body.multisel #selAll{display:inline-block}"
    ".views button.on{background:#2563eb;color:#fff}"
    ".ctx{position:fixed;z-index:60;min-width:168px;background:#fff;border:1px solid #e2e8f0;border-radius:10px;"
    "box-shadow:0 12px 32px rgba(15,23,42,.18);padding:6px;display:none}"
    ".ctx.open{display:block}"
    ".ctx .ctx-hd{padding:6px 10px 8px;font-size:12px;font-weight:700;color:#0f172a;border-bottom:1px solid #f1f5f9;"
    "margin-bottom:4px;word-break:break-all}"
    ".ctx button{display:flex;width:100%;align-items:center;gap:9px;border:0;background:transparent;text-align:left;"
    "padding:9px 10px;border-radius:7px;font-size:13px;color:#1e293b;cursor:pointer;font-weight:500}"
    ".ctx button:hover{background:#f1f5f9}"
    ".ctx button.danger{color:#dc2626}.ctx button.danger:hover{background:#fee2e2}"
    "@media(max-width:768px){.tiles{grid-template-columns:repeat(auto-fill,minmax(104px,1fr));gap:8px}"
    ".tile{padding:12px 6px 8px}.tile .t-ico{font-size:28px}.ctx button{padding:12px 10px}}";

/* Drag-and-drop upload: hover feedback plus a permission check, kept as its
 * own constant so no single literal exceeds the 4095-char ISO C minimum. */
/* Upload pipeline: chunked transfer with per-chunk progress. Kept in its own
 * constant because one C string literal must stay under 4095 bytes. */
/* Upload request plumbing, kept in its own literal (4095-byte limit). */
static const char *UPLOAD_JS_X =
        /* Send a file in pieces, one request each.
         *
         * A Cloudflare tunnel (free/Pro) cuts any single proxied request after
         * 100 seconds AND refuses a body over 100MB. One monolithic POST cannot
         * carry a file that needs more than 100s upstream: at ~0.5MB/s a 40MB
         * upload needs ~80s on a good day and dies on a bad one. That is the
         * reported symptom exactly -- fine on the LAN, always failing through
         * the tunnel, with the body cut mid-transfer (no reply, retry from 0%).
         *
         * Each piece is its own request with its own 100s budget, and a failure
         * only resends that piece. The server appends by "offset" and renames
         * ".part" into place after the final piece. */
        /* Piece size adapts to the measured speed.
         *
         * A fixed 10MB piece assumes the link can push 10MB inside the tunnel's
         * 100-second request budget, i.e. 100KB/s. The user's log showed
         * 0.03MB/s (about 30KB/s), where 100 seconds carries only 3MB -- so a
         * fixed piece was cut off exactly like the single request it replaced.
         *
         * Each piece is therefore sized from the speed actually observed so far,
         * with a wide safety margin (~40s of data), clamped to [256KB, 8MB].
         * Once a piece succeeds the estimate is refined, so a link that starts
         * slow and speeds up stops sending tiny pieces. */
        "var PIECE_MIN=256*1024,PIECE_MAX=8*1024*1024,TARGET_MS=40000;\n"
        "async function sendPieces(f,totalSize,onBytes,onRetry,onVerify,urlFor){\n"
        "  var off=0,res=null,bps=0,piece=512*1024;\n"
        "  while(off<totalSize){\n"
        "    if(typeof UP_CANCEL!=='undefined'&&UP_CANCEL)break;\n"
        "    var end=Math.min(off+piece,totalSize);\n"
        "    var isFirst=(off===0),isLast=(end>=totalSize),base=off;\n"
        "    var t0=Date.now(),sentMax=0;\n"
        "    var r=await upChunk(urlFor(off,isFirst?0:1),f.slice(off,end),3,\n"
        "      function(sent){if(sent>sentMax)sentMax=sent;onBytes(base+sent);},onRetry,\n"
        "      isLast?onVerify:function(cb){cb(false);});\n"
        "    if(!r)return null;\n"
        "    /* Refine the rate estimate from this piece; then pick the next size. */\n"
        "    var dt=Math.max((Date.now()-t0)/1000,0.2);\n"
        "    var have=sentMax||(end-off);\n"
        "    var cur=have/dt;\n"
        "    bps=(bps>0)?Math.min(cur,bps*1.5+cur*0.5):cur;\n"
        "    if(bps<1024)bps=1024;\n"
        "    piece=Math.floor(bps*(TARGET_MS/1000));\n"
        "    if(piece<PIECE_MIN)piece=PIECE_MIN;\n"
        "    if(piece>PIECE_MAX)piece=PIECE_MAX;\n"
        "    off=end;res=r;\n"
        "  }\n"
        "  return res;\n"
        "}\n"
        /* "waiting" belongs to uploadOne, but the literal that holds uploadOne
         * is at its 4095-byte limit, so the helper lives here as a factory. */
        "function makeWaiting(report,relName,totalSize,state){\n"
        "  return function(sent){\n"
        "    if(sent<totalSize){report(sent,relName);return;}\n"
        "    report(sent,relName,'正在等待服务器保存 '+Math.round((Date.now()-state.waitFrom)/1000)+'s...');\n"
        "  };\n"
        "}\n"
        /* Declared here, in the same literal as the watchdog that reads it.
         * It used to live in UPLOAD_JS, which is emitted later: var hoisting
         * left it undefined when upChunk ran, the comparison was always false,
         * and the idle watchdog silently never fired. */
        /* The threshold can be overridden from the URL (?stall_ms=N), which
         * also makes it testable: a harness cannot reliably patch a global
         * before the page's own scripts have run. */
        "if(typeof window.STALL_MS!=='number'){\n"
        "  var _sm=null;try{_sm=new URLSearchParams(location.search).get('stall_ms');}catch(e){}\n"
        "  window.STALL_MS=(_sm&&+_sm>0)?+_sm:180000;\n"
        "}\n"
        "function upChunk(url,blob,tries,onBytes,onRetry,onVerify){\n"
        "  return new Promise(function(resolve){\n"
        "    var a=0;\n"
        "    function attempt(){\n"
        "      var xhr=new XMLHttpRequest();\n"
        "      window.UP_XHR=xhr;\n"
        "      xhr.open('POST',url,true);\n"
        "      xhr.responseType='text';\n"
        /* No xhr.timeout: that timer covers the WHOLE request, not idleness, so
         * a 90s cap aborted any file that legitimately needed longer over a
         * slow tunnel -- which is exactly the 5MB+ failures. A watchdog is used
         * instead: it only gives up when no progress arrives for a long time. */
        "      var lastActive=Date.now(),dead=false;\n"
        "      var wd=setInterval(function(){\n"
        "        if(dead)return;\n"
        "        var lim=window.STALL_MS;\n"
        "        if(Date.now()-lastActive>lim){\n"
        "          dead=true;clearInterval(wd);\n"
        "          try{xhr.abort();}catch(e){}\n"
        "          retry('长时间无进展');\n"
        "        }\n"
        "      },1000);\n"
        "      function stop(){dead=true;clearInterval(wd);\n"
        "        if(window.UP_XHR===xhr)window.UP_XHR=null;}\n"
        "      if(xhr.upload&&onBytes){\n"
        "        xhr.upload.onprogress=function(ev){\n"
        "          if(ev.lengthComputable){lastActive=Date.now();onBytes(ev.loaded);}\n"
        "        };\n"
        "      }\n"
        "      xhr.onload=function(){\n"
        "        stop();\n"
        "        var j=null;\n"
        "        try{j=JSON.parse(xhr.responseText);}catch(e){}\n"
        "        if(j&&j.ok){resolve(j);return;}\n"
        "        if(xhr.status>=400&&xhr.status<500){resolve(null);return;}\n"
        /* A 2xx that did not parse must be retried, but a plain retry loop is
         * what made the bar look stuck; keep the caller informed. */
        "        retry(j&&j.error?j.error:'响应不完整');\n"
        "      };\n"
        "      xhr.onerror=function(){stop();retry('网络中断');};\n"
        "      xhr.ontimeout=function(){stop();retry('响应超时');};\n"
        "      xhr.onabort=function(){stop();\n"
        /* A user cancel resolves the upload as "stopped", never as a retry: the
         * old code fell through to a retry, which is why cancelling looked
         * like it did nothing. */
        "        if(UP_CANCEL){resolve(null);return;}\n"
        "        retry('连接已中断');};\n"
        /* Bytes still moving counts as progress too: a slow tunnel must not be
         * mistaken for a dead one. */
        "      xhr.upload.onloadstart=function(){lastActive=Date.now();};\n"
        "      xhr.send(blob);\n"
        "    }\n"
        /* Retrying is a LAST resort: it resends the whole file. If the bytes
         * actually landed and only the reply was lost, resending doubles the
         * time, burns the quota and (with overwrite=0) can leave a second copy.
         * onVerify asks the server "is it already there at the right size?" and
         * a positive answer ends the upload as a success. */
        "    function retry(reason){\n"
        "      a++;\n"
        "      onRetry&&onRetry(reason,a,tries);\n"
        "      if(onVerify){\n"
        "        onVerify(function(found){if(found){resolve({ok:true,verified:true});}\n"
        "          else again(reason);});\n"
        "        return;\n"
        "      }\n"
        "      again(reason);\n"
        "    }\n"
        "    function again(reason){\n"
        "      if(a>=tries){resolve(null);return;}\n"
        "      setTimeout(attempt,600*a);\n"
        "    }\n"
        "    attempt();\n"
        "  });\n"
        "}\n";

static const char *UPLOAD_JS =
        "var UP_CANCEL=false;\n"
        /* The XHR that is currently sending a piece. Cancelling used to only
         * set a flag, which the piece loop checked BETWEEN pieces -- so on a
         * slow link (a 40s piece) the button appeared dead for the whole piece.
         * Keeping the live request lets 取消 abort it at once. */
        "var UP_XHR=null;\n"
        /* Give up on an upload only after this long with device-visible
         * progress. It bounds a dead link without capping a slow transfer. */
        "function upEl(id){return document.getElementById(id);}\n"
        "function upShow(msg,pct){\n"
        "  var box=upEl('progBox');if(!box)return;\n"
        "  box.style.display='block';\n"
        "  upEl('progText').textContent=msg;\n"
        "  upEl('progBar').style.width=(pct||0)+'%';\n"
        "}\n"
        /* XMLHttpRequest instead of fetch(): its upload.progress event is the
         * only portable way to see a chunk's bytes leave. With fetch() the bar
         * jumped once per 20MB chunk, so a slow single-chunk upload looked
         * frozen at one number. */
        /* retry labels let the bar say what is happening instead of freezing
         * on a percentage while a silent retry loop runs. */
        
        /* One id per file upload, so a retried whole-file POST is recognised as
         * the same upload instead of turning into "name (1).ext". */
        "function newUploadId(){\n"
        "  return Date.now().toString(36)+'-'+Math.random().toString(36).slice(2,10);\n"
        "}\n"
        /* A file is sent as ONE request with its real length.
         *
         * Splitting it into 20MB chunks needed server-side state, retry
         * bookkeeping and per-chunk renaming, and every miss (lost response,
         * interrupted chunk, proxy timeout) could leave a fragment or a second
         * file behind. A single request has none of those states: the server
         * creates the file, streams the body through, and truncates to what
         * actually arrived. Browser upload.progress still gives a live bar. */
        "async function uploadOne(f,relName,idx,total,baseOff,baseTotal){\n"
        "  var totalSize=f.size,t0=Date.now(),saved=relName;\n"
        "  var sid=newUploadId();\n"
        "  var waitTimer=null,waitFrom=0,doneSpd='',sentNote='',lastSent=0,holdNote=0;\n"
        "  var waitState={get waitFrom(){return waitFrom;}};\n"
        "  var waiting=makeWaiting(function(a,b,c){report(a,b,c);},relName,totalSize,waitState);\n"
        "  function report(sent,label,note){\n"
        "    var done=baseOff+sent;\n"
        /* Never show 100% before the server confirmed the file: 99% used to be
         * the last value the user ever saw while a retry loop ran silently. */
        "    var pct=baseTotal>0?Math.min(done>=totalSize?99:98,Math.round(done/baseTotal*100)):0;\n"
        "    var sec=Math.max((Date.now()-t0)/1000,0.1);\n"
        /* While waiting for the server the clock keeps running, so dividing by
         * it made the speed fall towards zero on a finished upload. Freeze the
         * figure once every byte is out. */
        "    if(sent>=totalSize&&!doneSpd)doneSpd=(totalSize/1048576/sec).toFixed(2);\n"
        "    var spd=doneSpd||(sent/1048576/sec).toFixed(2);\n"
        "    upShow('['+(idx+1)+'/'+total+'] '+label+' '+pct+'% · '+spd+' MB/s'+(note?' · '+note:''),pct);\n"
        "  }\n"
        "  if(UP_CANCEL)throw new Error('已取消');\n"
        "  function urlFor(off,ovw){\n"
        "    return '/api/upload?path='+encodeURIComponent(CUR_PATH)+'&name='+encodeURIComponent(saved)+\n"
        "        '&offset='+off+'&overwrite='+ovw+'&total='+totalSize+'&sid='+encodeURIComponent(sid);\n"
        "  }\n"
        "  var u=urlFor(0,0);\n"
        "  report(0,relName);\n"
        /* Bytes are already fully sent once upload.progress reaches the size;
         * from then on the bar reports that we are waiting for the server to
         * commit the file, which is where a slow tunnel actually spends time.
         * A ticking counter proves the page is alive instead of appearing
         * frozen at 99% with no explanation. */
        /* Show both halves of the time so a slow upload is attributable without
         * a debugger: "上传" is the browser->server transfer, "保存" is how long
         * the server took to confirm. Whichever dominates tells the user whether
         * it was the link or the program. */
        "  var sendEnd=0;\n"
        /* Ask the server whether the previous attempt already landed. A 404
         * or a network error means "no", so the retry proceeds normally. */
        "  function verify(cb){\n"
        "    var v='/api/verify?path='+encodeURIComponent(CUR_PATH)+'&name='+encodeURIComponent(saved)+'&size='+totalSize;\n"
        "    var x=new XMLHttpRequest();\n"
        "    x.open('POST',v,true);\n"
        "    x.onload=function(){var r=null;try{r=JSON.parse(x.responseText);}catch(e){}\n"
        "      cb(!!(r&&r.ok&&r.exists));};\n"
        "    x.onerror=function(){cb(false);};\n"
        "    try{x.send(null);}catch(e){cb(false);}\n"
        "  }\n"
        "  var j=await sendPieces(f,totalSize,\n"
        "    function(sent){\n"
        /* Once every byte is out, say so and start a ticking counter: a bar
         * frozen at 99% with no explanation is what the user reported. */
        "      if(sent>=totalSize&&!waitTimer){waitFrom=Date.now();sendEnd=waitFrom;\n"
        "        waitTimer=setInterval(function(){\n"
        /* Hold a retry reason for one tick, then resume counting: a frozen
         * number was the original complaint, but the reason must be readable. */
        "          if(holdNote>0){holdNote--;return;}\n"
        "          if(lastSent>=totalSize)waiting(totalSize);},1000);}\n"
        "      lastSent=sent;waiting(sent);},\n"
        "    function(reason,a,tries){\n"
        "      if(lastSent>0&&lastSent<totalSize){\n"
        "        var pctGot=Math.round(lastSent/totalSize*100);\n"
        "        sentNote='传到 '+pctGot+'% 时连接被中断';}\n"
        /* Show the reason for a few seconds instead of one frame: it used to
         * be overwritten by the next tick, so the user never saw WHY. */
        "      holdNote=3;\n"
        "      report(lastSent,relName,reason+'，第 '+a+'/'+tries+' 次重试');},\n"
        "    verify,urlFor,newUploadId);\n"
        "  if(waitTimer){clearInterval(waitTimer);waitTimer=null;}\n"
        /* Say WHY, and say what the user can do. "上传失败" alone gave them no
         * way to tell a dead tunnel from a rejected file, and the 0%..99% loop
         * looked like the page was looping for no reason. */
        "  if(!j)throw new Error(sentNote?('上传中断：'+sentNote):('上传失败（多次重试均未完成）'));\n"
        "  if(j.name&&j.name!==saved)saved=j.name;\n"
        "  var now=Date.now(),sendSec=((sendEnd||now)-t0)/1000;\n"
        "  var waitSec=waitFrom?((now-waitFrom)/1000):0;\n"
        "  report(totalSize,saved,'传输 '+sendSec.toFixed(1)+'s · 服务端 '+waitSec.toFixed(1)+'s');\n"
        "  return totalSize;\n"
        "}\n"
        /* Accepts either a FileList or a [{f,rel}] list built by collectEntries,
         * so dragging a folder keeps its sub-directory structure. */
        "async function uploadSelected(files,skipped){\n"
        "  if(!files||!files.length){\n"
        "    if(skipped>0)alert('拖入的文件夹是空的，没有可上传的文件');\n"
        "    return;\n"
        "  }\n"
        "  UP_CANCEL=false;\n"
        "  var list=[],sizes=0;\n"
        "  for(var i=0;i<files.length;i++){\n"
        "    var fl=files[i],f=fl.f||fl;\n"
        "    var rel=fl.rel||f.webkitRelativePath||f.name;\n"
        "    rel=rel.replace(/\\\\/g,'/');\n"
        "    list.push({f:f,rel:rel});\n"
        "    sizes+=f.size;\n"
        "  }\n"
        "  var baseOff=0,failed=[];\n"
        "  for(var k=0;k<list.length;k++){\n"
        "    try{\n"
        "      await uploadOne(list[k].f,list[k].rel,k,list.length,baseOff,sizes);\n"
        "      baseOff+=list[k].f.size;\n"
        "    }catch(e){\n"
        "      failed.push(list[k].rel+'：'+e.message);\n"
        "      if(UP_CANCEL)break;\n"
        "    }\n"
        "  }\n"
        "  if(skipped>0)failed.push(skipped+' 个空文件夹已跳过');\n"
        "  upSummary(failed);\n"
        "}\n";

/* Upload UI wiring (kept apart: one literal must stay under 4095 bytes). */
static const char *UPLOAD_JS_UI =
        /* A big folder can fail on hundreds of files: listing every one used
         * to turn the progress line into an unreadable wall of text and push
         * the layout around. Show the count plus the first few reasons.
         * A cancelled upload is not a failure either: reporting "N 项失败"
         * right after 取消 is what made the button look dead. */
        "function upSummary(failed){\n"
        "  if(UP_CANCEL){upShow('已取消上传',0);return;}\n"
        "  if(failed.length){\n"
        "    var head=failed.slice(0,3).join('；');\n"
        "    var more=failed.length>3?' 等 '+(failed.length-3)+' 项':'';\n"
        "    upShow('上传结束，'+failed.length+' 项失败：'+head+more,100);\n"
        "  }\n"
        "  else{upShow('上传完成，正在刷新...',100);}\n"
        "  setTimeout(function(){location.reload();},failed.length?1800:400);\n"
        "}\n"
        /* Kept here (not with the rest of the upload JS) to stay under the
         * 4095-byte literal limit. Aborts the live request, not just a flag. */
        "function cancelUpload(){\n"
        "  UP_CANCEL=true;\n"
        "  if(window.UP_XHR){try{window.UP_XHR.abort();}catch(e){}}\n"
        "  upShow('已取消上传',0);\n"
        "}\n"
        "function pickFolder(){\n"
        "  var inp=upEl('folderPicker');if(inp)inp.click();\n"
        "}\n"
        "function attachUploadEvents(){\n"
        "  attachDropZone();\n"
        "  var fp=upEl('folderPicker');\n"
        "  if(fp)fp.addEventListener('change',function(){uploadSelected(fp.files);});\n"
        "}\n"
        "document.addEventListener('DOMContentLoaded',attachUploadEvents);\n"
        "if(document.readyState!=='loading')attachUploadEvents();\n";

static const char *DROPZONE_JS =
    "function attachDropZone(){\n"
    "  var zone=document.getElementById('dropZone');\n"
    /* CAN_UPLOAD tells the page whether dropping can do anything at all;
     * dragging into a read-only account used to fire a burst of 403s. */
    "  var dcount=0;\n"
    "  function hasFiles(e){return !!(e.dataTransfer&&e.dataTransfer.types&&\n"
    "    Array.prototype.indexOf.call(e.dataTransfer.types,'Files')>=0);}\n"
    "  function show(){var dz=document.getElementById('dzPath');\n"
    "    if(dz)dz.textContent='目标：'+(CUR_PATH||'/');if(zone)zone.classList.add('on');}\n"
    "  function hide(){dcount=0;if(zone)zone.classList.remove('on');}\n"
    "  document.addEventListener('dragenter',function(e){\n"
    "    if(!CAN_UPLOAD||!hasFiles(e))return;\n"
    "    e.preventDefault();dcount++;show();\n"
    "  });\n"
    "  document.addEventListener('dragover',function(e){\n"
    "    if(!CAN_UPLOAD)return;e.preventDefault();\n"
    "    if(e.dataTransfer)e.dataTransfer.dropEffect='copy';\n"
    "  });\n"
    "  document.addEventListener('dragleave',function(e){\n"
    "    if(!CAN_UPLOAD)return;e.preventDefault();\n"
    "    dcount--;if(dcount<=0)hide();\n"
    "  });\n"
    "  document.addEventListener('drop',function(e){\n"
    "    e.preventDefault();hide();\n"
    "    if(!CAN_UPLOAD){alert('当前账号没有上传权限');return;}\n"
    /* Dropping a FOLDER puts one entry in dataTransfer.files with no contents,
     * so walk the directory tree instead. Entries are read breadth-first and
     * keep their relative path so uploadOne recreates the sub-directories. */
    "    var dt=e.dataTransfer;if(!dt)return;\n"
    "    var items=dt.items,task=[];\n"
    "    if(items&&items.length&&items[0].webkitGetAsEntry){\n"
    "      for(var i=0;i<items.length;i++){\n"
    "        var it=items[i];\n"
    "        if(it.kind!=='file')continue;\n"
    "        var en=it.webkitGetAsEntry();\n"
    "        if(en)task.push({entry:en,path:en.name,isDir:en.isDirectory});\n"
    "      }\n"
    "    }\n"
    "    if(!task.length){\n"
    "      if(dt.files&&dt.files.length)uploadSelected(dt.files);\n"
    "      return;\n"
    "    }\n"
    "    upShow('正在读取拖入的文件...',0);\n"
    "    collectEntries(task,function(list,skipped){uploadSelected(list,skipped);});\n"
    "  });\n"
    "}\n"
    /* Walk of FileSystemEntry trees. Files are yielded with a '/'-joined
     * relative path; empty folders cannot be represented on an HTTP upload and
     * are counted so the caller can report them.
     *
     * Every step is queued through setTimeout instead of called directly. A
     * folder with a few thousand files used to recurse one JS frame per file,
     * blow the stack ("Maximum call stack size exceeded"), and leave the
     * progress box stuck on "正在读取拖入的文件..." forever because the
     * completion callback never ran. The timeout also keeps the page
     * responsive and lets the counter repaint while a big folder is scanned. */
    "function collectEntries(task,done){\n"
    "  var out=[],skipped=0,total=0,bytes=0,q=[],head=0,running=false;\n"
    "  function later(fn){setTimeout(fn,0);}\n"
    "  function enqueue(node){q.push(node);}\n"
    /* The scan itself can take a while for a deep tree, so show a live count
     * instead of one frozen line. A determinate bar is impossible before the
     * tree is walked, so the bar keeps a full-width "indeterminate" look. */
    "  function scanMsg(){\n"
    "    upShow('正在读取文件夹... 已找到 '+total+' 个文件'+(bytes?(', '+(bytes/1048576).toFixed(1)+' MB'):''),100);\n"
    "  }\n"
    "  function pump(){\n"
    "    if(head>=q.length){\n"
    "      running=false;\n"
    "      if(q.length&&head>=q.length){done(out,skipped);}\n"
    "      return;\n"
    "    }\n"
    "    var node=q[head++];\n"
    "    walk(node,function(){later(pump);});\n"
    "  }\n"
    "  function walk(node,cb){\n"
    "    if(node.isDir){\n"
    "      var reader=node.entry.createReader(),acc=[];\n"
    "      function readMore(){\n"
    "        reader.readEntries(function(batch){\n"
    "          if(!batch.length){\n"
    "            if(!acc.length)skipped++;\n"
    "            for(var i=0;i<acc.length;i++){\n"
    "              var child=acc[i];\n"
    "              enqueue({entry:child,path:node.path+'/'+child.name,isDir:child.isDirectory});\n"
    "            }\n"
    "            cb();return;\n"
    "          }\n"
    "          acc=acc.concat(Array.prototype.slice.call(batch));\n"
    "          later(readMore);\n"
    "        },function(){skipped++;cb();});\n"
    "      }\n"
    "      readMore();\n"
    "    }else{\n"
    "      node.entry.file(function(f){\n"
    "        out.push({f:f,rel:node.path});total++;bytes+=f.size||0;\n"
    "        if(total%20===0)scanMsg();\n"
    "        cb();\n"
    "      },function(){skipped++;cb();});\n"
    "    }\n"
    "  }\n"
    "  for(var i=0;i<task.length;i++)enqueue(task[i]);\n"
    "  if(!q.length){done(out,skipped);return;}\n"
    "  running=true;\n"
    "  pump();\n"
    "}\n";

/* Grid/tile view: default layout, view switch remembered across reloads,
 * and a right-click (long-press on touch) context menu instead of inline
 * action buttons. */
static const char *GRID_JS =
    "function currentView(){try{return localStorage.getItem('cffsView')==='list'?'list':'grid';}catch(e){return 'grid';}}\n"
    "function applyView(v){\n"
    "  var g=document.getElementById('gridView'),l=document.getElementById('listView');\n"
    "  if(!g||!l)return;\n"
    "  g.style.display=(v==='list')?'none':'grid';\n"
    "  l.style.display=(v==='list')?'block':'none';\n"
    "  var bg=document.getElementById('vGrid'),bl=document.getElementById('vList');\n"
    "  if(bg)bg.classList.toggle('on',v!=='list');\n"
    "  if(bl)bl.classList.toggle('on',v==='list');\n"
    "}\n"
    "function setView(v){try{localStorage.setItem('cffsView',v);}catch(e){}applyView(v);closeCtx();}\n"
    "function multiSelOn(){return document.body.classList.contains('multisel');}\n"
    "function applyMultiSel(on){\n"
    "  document.body.classList.toggle('multisel',on);\n"
    "  var b=document.getElementById('msBtn');\n"
    "  if(b){b.classList.toggle('btn-primary',on);b.setAttribute('aria-pressed',on?'true':'false');\n"
    "    b.innerHTML=on?'&#9745; 多选中':'&#9744; 多选';}\n"
    "  if(!on){document.querySelectorAll('.selBox').forEach(function(c){c.checked=false;});\n"
    "    document.querySelectorAll('.tile.sel').forEach(function(t){t.classList.remove('sel');});\n"
    "    if(typeof updateSelBar==='function')updateSelBar();}\n"
    "  try{localStorage.setItem('cffsMultiSel',on?'1':'0');}catch(e){}\n"
    "}\n"
    "function toggleMultiSel(){applyMultiSel(!multiSelOn());}\n"
    "var ctxTile=null;\n"
    "function closeCtx(){var m=document.getElementById('ctxMenu');if(m)m.classList.remove('open');ctxTile=null;}\n"
    "function openCtx(tile,x,y){\n"
    "  var m=document.getElementById('ctxMenu');if(!m)return;\n"
    "  ctxTile=tile;\n"
    "  document.getElementById('ctxName').textContent=tile.getAttribute('data-name')||'';\n"
    "  var isDir=tile.getAttribute('data-isdir')==='1';\n"
    "  m.querySelectorAll('button').forEach(function(b){\n"
    "    var a=b.getAttribute('data-act'),show=true;\n"
    /* rename/move/delete all remove the original entry, so they share the
     * same right; without it the menu must not offer them at all. */
    "    if(a==='open'||a==='select')show=true;\n"
    "    else if(a==='delete'||a==='rename'||a==='move')show=tile.getAttribute('data-mod')==='1';\n"
    "    else if(a==='share')show=tile.getAttribute('data-share')==='1';\n"
    "    else if(a==='copy')show=tile.getAttribute('data-copy')==='1';\n"
    "    else if(a==='download')show=!isDir&&tile.getAttribute('data-dl')==='1';\n"
    "    b.style.display=show?'flex':'none';\n"
    "  });\n"
    "  m.classList.add('open');\n"
    "  var r=m.getBoundingClientRect();\n"
    "  if(x+r.width>innerWidth-8)x=innerWidth-r.width-8;\n"
    "  if(y+r.height>innerHeight-8)y=Math.max(8,innerHeight-r.height-8);\n"
    "  m.style.left=Math.max(8,x)+'px';m.style.top=Math.max(8,y)+'px';\n"
    "}\n"
    "function ctxAct(act){\n"
    "  var t=ctxTile;closeCtx();if(!t)return;\n"
    "  var path=t.getAttribute('data-path'),name=t.getAttribute('data-name');\n"
    "  var isDir=t.getAttribute('data-isdir')==='1';\n"
    "  var base={target:path,name:name,getAttribute:function(k){\n"
    "    return {path:path,name:name,'data-target':path,'data-name':name,'data-label':name,\n"
    "            'data-url':t.getAttribute('data-url')}[k];}};\n"
    "  if(act==='open'){location.href=isDir?path:t.getAttribute('data-url');return;}\n"
    "  if(act==='download'){location.href=t.getAttribute('data-url');return;}\n"
    /* Selecting from the menu implies multi-select, otherwise the tick would
     * be invisible. */
    "  if(act==='select'){if(typeof multiSelOn==='function'&&!multiSelOn())applyMultiSel(true);\n"
    "    var c=t.querySelector('.selBox');if(c){c.checked=!c.checked;updateSelBar();}\n"
    "    t.classList.toggle('sel',c&&c.checked);return;}\n"
    "  if(act==='share'&&typeof shareItem==='function'){shareItem(base);return;}\n"
    "  if(act==='rename'&&typeof renameItem==='function'){renameItem(base);return;}\n"
    "  if(act==='move'&&typeof moveCopyItem==='function'){moveCopyItem(base,'move');return;}\n"
    "  if(act==='copy'&&typeof moveCopyItem==='function'){moveCopyItem(base,'copy');return;}\n"
    "  if(act==='delete'&&typeof deleteItem==='function'){deleteItem(base);return;}\n"
    "}\n"
    "\n";

/* Split so no single literal exceeds the 4095-char ISO C minimum. */
static const char *GRID_JS_INIT =
    "function initGrid(){\n"
    "  applyView(currentView());\n"
    "  var ms=false;try{ms=localStorage.getItem('cffsMultiSel')==='1';}catch(e){}\n"
    "  applyMultiSel(ms);\n"
    "  document.querySelectorAll('.tile').forEach(function(t){\n"
    "    t.addEventListener('contextmenu',function(e){\n"
    "      e.preventDefault();e.stopPropagation();openCtx(t,e.clientX,e.clientY);\n"
    "    });\n"
    /* Single click only dismisses the menu — opening on a single click makes
     * the tiles feel twitchy, and the menu's 打开 covers that intent. */
    "    t.addEventListener('click',function(e){\n"
    "      if(e.target&&e.target.classList.contains('t-chk'))return;\n"
    "      if(typeof closeCtx==='function')closeCtx();\n"
    "    });\n"
    "    t.addEventListener('dblclick',function(){\n"
    "      var p=t.getAttribute('data-path');\n"
    "      location.href=t.getAttribute('data-isdir')==='1'?p:t.getAttribute('data-url');\n"
    "    });\n"
    "    t.addEventListener('keydown',function(e){\n"
    "      if(e.key==='Enter'){location.href=t.getAttribute('data-isdir')==='1'?t.getAttribute('data-path'):t.getAttribute('data-url');}\n"
    "      if(e.key==='ContextMenu'||(e.shiftKey&&e.key==='F10')){\n"
    "        e.preventDefault();var r=t.getBoundingClientRect();openCtx(t,r.left+20,r.top+20);}\n"
    "    });\n"
    "    var timer=null;\n"
    "    t.addEventListener('touchstart',function(e){\n"
    "      var p=e.touches[0];timer=setTimeout(function(){openCtx(t,p.clientX,p.clientY);},550);\n"
    "    },{passive:true});\n"
    "    ['touchend','touchmove','touchcancel'].forEach(function(ev){\n"
    "      t.addEventListener(ev,function(){if(timer){clearTimeout(timer);timer=null;}},{passive:true});\n"
    "    });\n"
    "  });\n"
    "  document.addEventListener('click',function(e){\n"
    "    var m=document.getElementById('ctxMenu');\n"
    "    if(m&&m.classList.contains('open')&&!m.contains(e.target))closeCtx();\n"
    "  });\n"
    "  document.addEventListener('keydown',function(e){if(e.key==='Escape')closeCtx();});\n"
    "  window.addEventListener('scroll',function(){var m=document.getElementById('ctxMenu');\n"
    "    if(m&&m.classList.contains('open'))closeCtx();},{passive:true});\n"
    "}\n"
    "if(document.readyState==='loading')document.addEventListener('DOMContentLoaded',initGrid);\n"
    "else initGrid();\n";

/* Multi-select checkboxes + batch action bar (separate constant so no single
 * concatenated literal exceeds the 4095-char -Wpedantic limit). */
static const char *SELECT_CSS =
    ".selbox{width:16px;height:16px;vertical-align:-3px;margin:0 8px 0 0;cursor:pointer;accent-color:#2563eb}"
    ".selbar{display:none;position:fixed;left:0;right:0;bottom:0;z-index:40;background:#0f172a;color:#fff;"
    "padding:10px 16px calc(10px + env(safe-area-inset-bottom));box-shadow:0 -2px 12px rgba(0,0,0,.25)}"
    ".selbar.open{display:block}"
    ".selbar-inner{max-width:1200px;margin:0 auto;display:flex;flex-wrap:wrap;gap:8px;align-items:center;justify-content:center}"
    ".selbar b{color:#93c5fd}";

static void append_html_head(strbuf_t *sb, const char *title) {
    sb_append_str(sb, "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
                      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,viewport-fit=cover\">"
                      "<title>");
    sb_append_html_escaped(sb, title);
    sb_append_str(sb, "</title><style>");
    sb_append_str(sb, COMMON_CSS);
    sb_append_str(sb, MOBILE_CSS);
    sb_append_str(sb, SELECT_CSS);
    sb_append_str(sb, GRID_CSS);
    sb_append_str(sb, "</style></head><body><div class=\"wrap\">");
}

int render_virtual_root_html(server_config_t *cfg, const http_request_t *req, strbuf_t *out) {
    sb_init(out, 8192);
    append_html_head(out, cfg->title);

    sb_append_str(out, "<div class=\"topbar\"><a class=\"brand\" href=\"/\">&#128187; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</a><div class=\"toolbar\">");
    sb_append_str(out,
        "<input type=\"text\" id=\"qSearch\" placeholder=\"全盘搜索文件名...\" "
        "onkeydown=\"if(event.key==='Enter')goSearchRoot()\">"
        "<button class=\"btn\" onclick=\"goSearchRoot()\">&#128269; 搜索</button>");
    if (req->account_idx < 0 && cfg->allow_web_mount) {
        sb_append_str(out, "<button class=\"btn btn-primary\" onclick=\"toggleAddBox()\">+ 添加访问目录 / 磁盘</button>");
    }
    if (req->acct_perms & ACCT_P_POWER) {
        sb_append_str(out,
            "<button class=\"btn btn-danger\" onclick=\"powerAction('restart')\">重启主机</button>"
            "<button class=\"btn btn-danger\" onclick=\"powerAction('shutdown')\">关闭主机</button>");
    }
    if (cfg->enable_trash && (req->acct_perms & (ACCT_P_DELETE | ACCT_P_MKDIR))) {
        sb_append_str(out, "<a class=\"btn\" href=\"/trash\">&#128465; 回收站</a>");
    }
    if (req->acct_perms & (ACCT_P_DOWNLOAD | ACCT_P_MKDIR)) {
        sb_append_str(out, "<a class=\"btn\" href=\"/shares\">&#128279; 分享链接</a>");
    }
    sb_append_str(out, "</div></div>");

    if (req->account_idx < 0 && cfg->allow_web_mount) {
        sb_append_str(out,
            "<div id=\"addBox\" class=\"card\" style=\"display:none;padding:16px;margin-bottom:14px\">"
            "<div style=\"font-weight:700;margin-bottom:10px\">添加本机磁盘或指定目录到网页访问</div>"
            "<div style=\"display:flex;flex-wrap:wrap;gap:8px;align-items:center\">"
            "<input type=\"text\" id=\"mName\" placeholder=\"显示名称 (如: E盘 或 电影)\" style=\"width:210px\">"
            "<input type=\"text\" id=\"mPath\" placeholder=\"本机绝对路径 (如: E:\\ 或 D:\\Movies)\" style=\"flex:1;min-width:240px\">"
            "<button class=\"btn btn-primary\" onclick=\"addMount()\">保存并生效</button>"
            "</div>"
            "<div style=\"font-size:12px;color:#64748b;margin-top:8px\">提示：添加后将自动写入 config.ini 永久保存；移除挂载仅取消网页映射，绝不会删除硬盘原文件。</div>"
            "</div>");
    }

    cffs_mutex_lock(&cfg->lock);
    int count = cfg->mount_count;
    if (count == 0) {
        sb_append_str(out,
            "<div class=\"card\" style=\"padding:32px;text-align:center;color:#64748b\">"
            "当前尚未配置任何共享目录，请点击右上角「添加访问目录 / 磁盘」或在 config.ini 的 [mounts] 下添加。</div>");
    } else {
        sb_append_str(out, "<div class=\"grid\">");
        for (int i = 0; i < count; i++) {
            const mount_entry_t *m = &cfg->mounts[i];
            fs_info_t st;
            bool ok = (fs_stat_utf8(m->raw_path, &st) == 0 && st.exists && st.is_dir);

            sb_append_str(out, "<div class=\"drive-card\"><div><a class=\"drive-title\" href=\"/");
            sb_append_url_encoded_path(out, m->name);
            sb_append_str(out, "\"><span class=\"drive-ico\">&#128190;</span>");
            sb_append_html_escaped(out, m->name);
            sb_append_str(out, "</a><div class=\"drive-path\" style=\"margin-top:8px\">路径: ");
            sb_append_html_escaped(out, m->raw_path);
            sb_append_str(out, "</div></div><div style=\"display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap\">");
            if (ok) {
                sb_append_str(out, "<span class=\"badge-ok\">&#9679; 在线可访问</span>");
            } else {
                sb_append_str(out, "<span class=\"badge-off\">&#9679; 目录未挂载/不存在</span>");
            }
            sb_append_str(out, "<div style=\"display:flex;gap:6px\"><a class=\"btn\" href=\"/");
            sb_append_url_encoded_path(out, m->name);
            sb_append_str(out, "\">进入</a>");
            if (req->account_idx < 0 && cfg->allow_web_mount) {
                sb_append_str(out, "<button class=\"btn btn-danger\" data-name=\"");
                sb_append_html_escaped(out, m->name);
                sb_append_str(out, "\" onclick=\"removeMount(this.getAttribute('data-name'))\">移除</button>");
            }
            sb_append_str(out, "</div></div></div>");
        }
        sb_append_str(out, "</div>");
    }
    cffs_mutex_unlock(&cfg->lock);

    if (req->account_idx < 0 && cfg->allow_web_mount) {
        sb_append_str(out,
            "<script>"
            "function toggleAddBox(){var b=document.getElementById('addBox');b.style.display=b.style.display==='none'?'block':'none';}"
            "async function addMount(){"
            "var name=document.getElementById('mName').value.trim();"
            "var path=document.getElementById('mPath').value.trim();"
            "if(!name||!path){alert('请填写显示名称和本机路径');return;}"
            "var r=await fetch('/api/mounts?action=add&name='+encodeURIComponent(name)+'&path='+encodeURIComponent(path),{method:'POST'});"
            "var j=await r.json();"
            "if(!j.ok){alert(j.error||'添加失败');return;}"
            "location.reload();"
            "}"
            "async function removeMount(name){"
            "if(!confirm('确定从网页列表中移除「'+name+'」吗？（不会删除硬盘文件）'))return;"
            "var r=await fetch('/api/mounts?action=remove&name='+encodeURIComponent(name),{method:'POST'});"
            "var j=await r.json();"
            "if(!j.ok){alert(j.error||'移除失败');return;}"
            "location.reload();"
            "}"
            "</script>");
    }
    if (req->acct_perms & ACCT_P_POWER) {
        sb_append_str(out, "<script>\nconst REQUIRE_POWER_PASS = ");
        sb_append_str(out, (cfg->power_password[0] != '\0') ? "true" : "false");
        sb_append_str(out,
            ";\n"
            "async function powerAction(action){"
            "var label=action==='restart'?'重启':'关机';"
            "if(!confirm('确定要远程'+label+'这台主机吗？操作将在 5 秒后执行。'))return;"
            "var headers={'X-CFFS-Power-Confirm':'power-control'};"
            "if(REQUIRE_POWER_PASS){var p=prompt('请输入关机密码:');if(p===null)return;headers['X-CFFS-Power-Password']=p;}"
            "var r=await fetch('/api/power?action='+action,{method:'POST',headers:headers});"
            "var j=await r.json();if(!j.ok){alert(j.error||'操作失败');return;}"
            "alert('命令已提交，主机将在 5 秒后'+label+'。');}"
            "</script>");
    }

    sb_append_str(out,
        "<script>"
        "function goSearchRoot(){"
        "var q=document.getElementById('qSearch').value.trim();"
        "if(!q){alert('请输入搜索关键词');return;}"
        "location.href='/search?q='+encodeURIComponent(q)+'&path='+encodeURIComponent('/');"
        "}"
        "</script>");

    sb_append_str(out, "</div></body></html>");
    return 0;
}

static int cmp_dirent(const void *a, const void *b) {
    const fs_dirent_t *da = (const fs_dirent_t *)a;
    const fs_dirent_t *db = (const fs_dirent_t *)b;
    if (da->is_dir != db->is_dir) {
        return da->is_dir ? -1 : 1; /* Directories first */
    }
    for (size_t i = 0;; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)da->name[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)db->name[i]);
        if (ca != cb || ca == '\0') return (int)ca - (int)cb;
    }
}

static void render_breadcrumbs(strbuf_t *sb, const char *clean_vpath) {
    sb_append_str(sb, "<div class=\"crumbs\"><a href=\"/\">&#127968; 全部磁盘</a>");

    char buf[CFFS_MAX_PATH];
    snprintf(buf, sizeof(buf), "%s", clean_vpath);
    char accum[CFFS_MAX_PATH] = "";

    char *saveptr = NULL;
    char *seg = str_next_tok(buf, "/", &saveptr);
    while (seg) {
        size_t alen = strlen(accum);
        snprintf(accum + alen, sizeof(accum) - alen, "/%s", seg);
        sb_append_str(sb, "<span class=\"sep\">/</span><a href=\"");
        sb_append_url_encoded_path(sb, accum);
        sb_append_str(sb, "\">");
        sb_append_html_escaped(sb, seg);
        sb_append_str(sb, "</a>");
        seg = str_next_tok(NULL, "/", &saveptr);
    }
    sb_append_str(sb, "</div>");
}

/* One grid tile. Actions are NOT rendered as buttons: the tile carries the
 * data the context menu needs, keeping the grid clean as requested. */
static void append_tile(strbuf_t *out, const server_config_t *cfg,
                        const http_request_t *req, const fs_dirent_t *it,
                        const char *item_vpath, const char *sz_str) {
    /* data-mod tells the menu which entries to enable; it mirrors the rights
     * the detailed view would render as buttons. */
    bool need_del_pass = (cfg->delete_password[0] != '\0');
    bool can_del = (it->is_dir && (req->acct_perms & ACCT_P_MKDIR) && (cfg->allow_mkdir || need_del_pass)) ||
                   (!it->is_dir && (req->acct_perms & ACCT_P_DELETE) && (cfg->allow_delete || need_del_pass));
    bool can_share = (it->is_dir && (req->acct_perms & ACCT_P_MKDIR)) ||
                     (!it->is_dir && (req->acct_perms & ACCT_P_DOWNLOAD));
    bool can_copy = (req->acct_perms & ACCT_P_MKDIR) != 0;
    bool can_dl = (req->acct_perms & ACCT_P_DOWNLOAD) != 0;
    (void)cfg;

    sb_append_str(out, "<div class=\"tile\" tabindex=\"0\" data-path=\"");
    sb_append_html_escaped(out, item_vpath);
    sb_append_str(out, "\" data-name=\"");
    sb_append_html_escaped(out, it->name);
    sb_append_str(out, it->is_dir ? "\" data-isdir=\"1" : "\" data-isdir=\"0");
    sb_append_str(out, can_del ? "\" data-mod=\"1" : "\" data-mod=\"0");
    sb_append_str(out, can_share ? "\" data-share=\"1" : "\" data-share=\"0");
    sb_append_str(out, can_copy ? "\" data-copy=\"1" : "\" data-copy=\"0");
    sb_append_str(out, can_dl ? "\" data-dl=\"1" : "\" data-dl=\"0");
    sb_append_str(out, "\" data-url=\"");
    sb_append_url_encoded_path(out, item_vpath);
    if (!it->is_dir) sb_append_str(out, "?dl=1");
    sb_append_str(out, "\">");

    sb_append_str(out, "<input type=\"checkbox\" class=\"selBox t-chk\" data-path=\"");
    sb_append_html_escaped(out, item_vpath);
    sb_append_str(out, "\" data-name=\"");
    sb_append_html_escaped(out, it->name);
    sb_append_str(out, it->is_dir ? "\" data-isdir=\"1" : "\" data-isdir=\"0");
    sb_append_str(out, "\" data-url=\"");
    sb_append_url_encoded_path(out, item_vpath);
    if (!it->is_dir) sb_append_str(out, "?dl=1");
    sb_append_str(out, "\" onchange=\"updateSelBar()\" onclick=\"event.stopPropagation()\">");

    sb_append_str(out, "<span class=\"t-ico\">");
    if (it->is_dir) {
        sb_append_str(out, "&#128193;");
    } else if (is_previewable_media(it->name)) {
        sb_append_str(out, "&#127916;");
    } else {
        sb_append_str(out, guess_mime_type(it->name)[0] == 'i' ? "&#128444;" : "&#128196;");
    }
    sb_append_str(out, "</span><span class=\"t-name\">");
    sb_append_html_escaped(out, it->name);
    sb_append_str(out, "</span><span class=\"t-meta\">");
    sb_append_str(out, it->is_dir ? "文件夹" : sz_str);
    sb_append_str(out, "</span></div>");
}

static void render_selbar(strbuf_t *sb, server_config_t *cfg, const http_request_t *req) {
    bool can_del = (req->acct_perms & (ACCT_P_DELETE | ACCT_P_MKDIR)) && (cfg->allow_delete || cfg->allow_mkdir || cfg->delete_password[0] != 0);
    sb_append_str(sb, "<div class=\"selbar\" id=\"selBar\"><div class=\"selbar-inner\">"
                      "<span>已选 <b id=\"selCount\">0</b> 项</span>");
    if (req->acct_perms & ACCT_P_DOWNLOAD) {
        sb_append_str(sb, "<button class=\"btn btn-primary\" id=\"dlSelBtn\" onclick=\"batchDownload()\">下载所选</button>");
    }
    if (can_del) {
        sb_append_str(sb, "<button class=\"btn btn-danger\" onclick=\"batchDelete()\">删除所选</button>");
    }
    sb_append_str(sb, "<button class=\"btn\" onclick=\"clearSel()\">取消选择</button></div></div>");
}

int render_directory_html(server_config_t *cfg, const http_request_t *req, const resolved_path_t *dir_res, strbuf_t *out) {
    fs_dir_t *dp = fs_opendir_utf8(dir_res->real_path);

    size_t cap = 128;
    size_t count = 0;
    fs_dirent_t *items = (fs_dirent_t *)malloc(cap * sizeof(fs_dirent_t));
    if (dp && items) {
        fs_dirent_t tmp;
        while (fs_readdir_utf8(dp, &tmp) > 0) {
            /* An upload in flight lives as "<name>.part" until the background
             * finisher moves it; showing it would look like a stray file. */
            size_t nl = strlen(tmp.name);
            if (nl > 5 && strcmp(tmp.name + nl - 5, ".part") == 0) continue;
            if (count >= cap) {
                size_t ncap = cap * 2;
                fs_dirent_t *p = (fs_dirent_t *)realloc(items, ncap * sizeof(fs_dirent_t));
                if (!p) break;
                items = p;
                cap = ncap;
            }
            items[count++] = tmp;
        }
    }
    if (dp) fs_closedir_utf8(dp);
    if (items && count > 1) {
        qsort(items, count, sizeof(fs_dirent_t), cmp_dirent);
    }

    sb_init(out, 16384);
    append_html_head(out, dir_res->clean_vpath);

    /* Topbar */
    sb_append_str(out, "<div class=\"topbar\"><a class=\"brand\" href=\"/\">&#128187; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</a><div class=\"toolbar\">"
                       "<input type=\"text\" id=\"qFilter\" placeholder=\"过滤当前目录...\" oninput=\"filterRows()\">"
                       "<input type=\"text\" id=\"qSearch\" placeholder=\"递归搜索文件名...\" "
                       "onkeydown=\"if(event.key==='Enter')goSearch(false)\">"
                       "<button class=\"btn\" onclick=\"goSearch(false)\">&#128269; 搜本目录</button>"
                       "<button class=\"btn\" onclick=\"goSearch(true)\">搜全部</button>");
    if (req->acct_perms & ACCT_P_MKDIR) {
        sb_append_str(out, "<button class=\"btn\" onclick=\"createSubDir()\">&#128193; 新建文件夹</button>");
    }
    if (req->acct_perms & ACCT_P_UPLOAD) {
        sb_append_str(out,
            "<input type=\"file\" id=\"filePicker\" multiple style=\"display:none\" onchange=\"uploadSelected(this.files)\">"
            "<input type=\"file\" id=\"folderPicker\" webkitdirectory directory multiple style=\"display:none\">"
            "<button class=\"btn btn-primary\" onclick=\"document.getElementById('filePicker').click()\">&#11014; 上传文件</button>"
            "<button class=\"btn\" onclick=\"pickFolder()\">&#128193; 上传文件夹</button>");
    }
    if (req->acct_perms & ACCT_P_POWER) {
        sb_append_str(out,
            "<button class=\"btn btn-danger\" onclick=\"powerAction('restart')\">重启主机</button>"
            "<button class=\"btn btn-danger\" onclick=\"powerAction('shutdown')\">关闭主机</button>");
    }
    if (req->acct_perms & ACCT_P_DOWNLOAD) {
        sb_append_str(out, "<a class=\"btn\" href=\"");
        sb_append_url_encoded_path(out, dir_res->clean_vpath);
        sb_append_str(out, "?download=zip\">&#11015; 下载当前目录</a>");
    }
    if (cfg->enable_trash && (req->acct_perms & (ACCT_P_DELETE | ACCT_P_MKDIR))) {
        sb_append_str(out, "<a class=\"btn\" href=\"/trash\">&#128465; 回收站</a>");
    }
    if (req->acct_perms & (ACCT_P_DOWNLOAD | ACCT_P_MKDIR)) {
        sb_append_str(out, "<a class=\"btn\" href=\"/shares\">&#128279; 分享链接</a>");
    }
    /* Multi-select toggle: checkboxes are hidden until this is on. */
    sb_append_str(out,
        "<button class=\"btn\" id=\"msBtn\" aria-pressed=\"false\" "
        "onclick=\"toggleMultiSel()\">&#9744; 多选</button>");
    /* View switch: grid is the default, the detailed table stays available. */
    sb_append_str(out,
        "<div class=\"views\" role=\"group\" aria-label=\"视图切换\">"
        "<button id=\"vGrid\" class=\"on\" onclick=\"setView('grid')\">&#9638; 网格</button>"
        "<button id=\"vList\" onclick=\"setView('list')\">&#9776; 详细</button></div>");
    sb_append_str(out, "</div></div>");

    render_breadcrumbs(out, dir_res->clean_vpath);

    /* Chunked Upload Progress Box */
    sb_append_str(out,
        "<div id=\"progBox\"><div style=\"display:flex;justify-content:space-between;align-items:center;gap:10px\">"
        "<div id=\"progText\" style=\"font-size:13px;font-weight:600;color:#1d4ed8\">准备上传...</div>"
        "<button class=\"btn\" style=\"padding:4px 10px;font-size:12px\" onclick=\"cancelUpload()\">取消</button></div>"
        "<div class=\"bar-bg\"><div class=\"bar-fg\" id=\"progBar\"></div></div></div>");
    /* Shown while a drag hovers the page (only when uploads are permitted). */
    sb_append_str(out,
        "<div class=\"dropzone\" id=\"dropZone\"><div class=\"dz-box\">"
        "&#11014; 松开即可上传到当前目录<span class=\"dz-sub\" id=\"dzPath\"></span>"
        "</div></div>");

    /* Table */
    sb_append_str(out,
        "<div class=\"card\" id=\"listView\" style=\"display:none\"><table><thead><tr>"
        "<th><input type=\"checkbox\" class=\"selbox\" id=\"selAll\" onclick=\"toggleSelAll(this)\" title=\"全选/取消全选\">名称</th>"
        "<th style=\"width:110px\">大小</th>"
        "<th class=\"hide-sm\" style=\"width:155px\">修改时间</th>"
        "<th style=\"width:150px;text-align:right\">操作</th>"
        "</tr></thead><tbody id=\"fileBody\">");

    /* Parent directory row */
    {
        char parent_vpath[CFFS_MAX_PATH];
        snprintf(parent_vpath, sizeof(parent_vpath), "%s", dir_res->clean_vpath);
        char *last_slash = strrchr(parent_vpath, '/');
        if (last_slash && last_slash != parent_vpath) {
            *last_slash = '\0';
        } else {
            snprintf(parent_vpath, sizeof(parent_vpath), "/");
        }
        sb_append_str(out, "<tr><td colspan=\"4\"><a class=\"fname\" href=\"");
        sb_append_url_encoded_path(out, parent_vpath);
        sb_append_str(out, "\">&#11013; 返回上一级</a></td></tr>");
    }

    if (count == 0) {
        /* Only promise drag-and-drop when the account can actually upload. */
        sb_append_str(out, "<tr><td colspan=\"4\" style=\"text-align:center;color:#94a3b8;padding:28px\">此文件夹为空");
        if (req->acct_perms & ACCT_P_UPLOAD) {
            sb_append_str(out, "（把文件或文件夹拖到这里即可上传）");
        }
        sb_append_str(out, "</td></tr>");
    }

    for (size_t i = 0; i < count; i++) {
        const fs_dirent_t *it = &items[i];
        if (strcmp(it->name, CFFS_TRASH_DIR_NAME) == 0) continue; /* recycle bin stays hidden */
        char item_vpath[CFFS_MAX_PATH + CFFS_MAX_NAME + 4];
        snprintf(item_vpath, sizeof(item_vpath), "%s/%s", dir_res->clean_vpath, it->name);

        char sz_str[64] = "-";
        if (!it->is_dir) {
            format_human_size(it->size, sz_str, sizeof(sz_str));
        }
        char tm_str[64];
        format_mtime(it->mtime, tm_str, sizeof(tm_str));

        sb_append_str(out, "<tr class=\"frow\" data-name=\"");
        sb_append_html_escaped(out, it->name);
        sb_append_str(out, "\"><td><input type=\"checkbox\" class=\"selBox\" data-path=\"");
        sb_append_html_escaped(out, item_vpath);
        sb_append_str(out, "\" data-name=\"");
        sb_append_html_escaped(out, it->name);
        sb_append_str(out, it->is_dir ? "\" data-isdir=\"1\" data-url=\"" : "\" data-isdir=\"0\" data-url=\"");
        sb_append_url_encoded_path(out, item_vpath);
        if (!it->is_dir) sb_append_str(out, "?dl=1");
        sb_append_str(out, "\" onchange=\"updateSelBar()\">");

        if (it->is_dir) {
            sb_append_str(out, "<a class=\"fname\" href=\"");
            sb_append_url_encoded_path(out, item_vpath);
            sb_append_str(out, "\">&#128193; ");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "</a>");
        } else if (is_previewable_media(it->name)) {
            sb_append_str(out, "<a class=\"fname\" href=\"");
            sb_append_url_encoded_path(out, item_vpath);
            sb_append_str(out, "\" data-url=\"");
            sb_append_url_encoded_path(out, item_vpath);
            sb_append_str(out, "\" data-mime=\"");
            sb_append_html_escaped(out, guess_mime_type(it->name));
            sb_append_str(out, "\" data-title=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"return openPreview(this)\">&#128196; ");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "</a>");
        } else if (req->acct_perms & ACCT_P_DOWNLOAD) {
            sb_append_str(out, "<a class=\"fname\" href=\"");
            sb_append_url_encoded_path(out, item_vpath);
            sb_append_str(out, "?dl=1\">&#128196; ");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "</a>");
        } else {
            sb_append_str(out, "<span class=\"fname\">&#128196; ");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "</span>");
        }

        sb_appendf(out, "</td><td class=\"meta\">%s</td><td class=\"meta hide-sm\">%s</td><td><div class=\"actions\">",
                   sz_str, tm_str);

        if (req->acct_perms & ACCT_P_DOWNLOAD) {
            sb_append_str(out, "<a class=\"btn\" href=\"");
            sb_append_url_encoded_path(out, item_vpath);
            sb_append_str(out, it->is_dir ? "?download=zip\">打包下载</a>" : "?dl=1\">下载</a>");
        }
        bool need_del_pass = (cfg->delete_password[0] != '\0');
        bool can_del = (it->is_dir && (req->acct_perms & ACCT_P_MKDIR) && (cfg->allow_mkdir || need_del_pass)) ||
                       (!it->is_dir && (req->acct_perms & ACCT_P_DELETE) && (cfg->allow_delete || need_del_pass));
        if (can_del) {
            sb_append_str(out, "<button class=\"btn\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"renameItem(this)\">重命名</button>");
            sb_append_str(out, "<button class=\"btn\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"moveCopyItem(this,'move')\">移动</button>");
            sb_append_str(out, "<button class=\"btn btn-danger\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-label=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"deleteItem(this)\">删除</button>");
        }
        if ((it->is_dir && (req->acct_perms & ACCT_P_MKDIR)) ||
            (!it->is_dir && (req->acct_perms & ACCT_P_DOWNLOAD))) {
            sb_append_str(out, "<button class=\"btn\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"shareItem(this)\">分享</button>");
        }
        if (req->acct_perms & ACCT_P_MKDIR) {
            /* Copy only needs create rights: the original stays in place. */
            sb_append_str(out, "<button class=\"btn\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"moveCopyItem(this,'copy')\">复制</button>");
        }
        sb_append_str(out, "</div></td></tr>");
    }

    sb_append_str(out, "</tbody></table></div>");

    /* Grid view (default): same entries, no inline action buttons. */
    sb_append_str(out, "<div class=\"tiles\" id=\"gridView\">");
    for (size_t i = 0; i < count; i++) {
        const fs_dirent_t *it = &items[i];
        if (strcmp(it->name, CFFS_TRASH_DIR_NAME) == 0) continue;
        char tv[CFFS_MAX_PATH + CFFS_MAX_NAME + 4];
        snprintf(tv, sizeof(tv), "%s/%s", dir_res->clean_vpath, it->name);
        char tsz[64] = "-";
        if (!it->is_dir) format_human_size(it->size, tsz, sizeof(tsz));
        append_tile(out, cfg, req, it, tv, tsz);
    }
    sb_append_str(out, "</div>");

    /* Context menu for grid tiles: populated by tileContextMenu(). */
    sb_append_str(out,
        "<div class=\"ctx\" id=\"ctxMenu\" role=\"menu\">"
        "<div class=\"ctx-hd\" id=\"ctxName\"></div>"
        "<button data-act=\"open\" onclick=\"ctxAct('open')\">&#128193; 打开</button>"
        "<button data-act=\"download\" onclick=\"ctxAct('download')\">&#11015; 下载</button>"
        "<button data-act=\"share\" onclick=\"ctxAct('share')\">&#128279; 分享</button>"
        "<button data-act=\"rename\" onclick=\"ctxAct('rename')\">&#9998; 重命名</button>"
        "<button data-act=\"move\" onclick=\"ctxAct('move')\">&#10145; 移动</button>"
        "<button data-act=\"copy\" onclick=\"ctxAct('copy')\">&#128203; 复制</button>"
        "<button data-act=\"select\" onclick=\"ctxAct('select')\">&#9744; 选中</button>"
        "<button data-act=\"delete\" class=\"danger\" onclick=\"ctxAct('delete')\">&#128465; 删除</button>"
        "</div>");

    free(items);
    render_selbar(out, cfg, req);

    /* Media Preview Modal */
    sb_append_str(out,
        "<div class=\"modal\" id=\"pvModal\" onclick=\"if(event.target===this)closePreview()\">"
        "<div class=\"modal-box\"><div class=\"modal-head\"><span id=\"pvTitle\">预览</span>"
        "<button class=\"btn\" onclick=\"closePreview()\">关闭</button></div>"
        "<div class=\"modal-body\" id=\"pvBody\"></div></div></div>");

    if (req->acct_perms & ACCT_P_POWER) {
        sb_append_str(out,
            "<script>async function powerAction(action){"
            "const label=action==='restart'?'重启':'关机';"
            "if(!confirm('确定要远程'+label+'这台主机吗？操作将在 5 秒后执行。'))return;"
            "const headers={'X-CFFS-Power-Confirm':'power-control'};"
            "if(REQUIRE_POWER_PASS){const p=prompt('请输入关机密码:');if(p===null)return;headers['X-CFFS-Power-Password']=p;}"
            "const r=await fetch('/api/power?action='+action,{method:'POST',headers:headers});"
            "const j=await r.json();if(!j.ok){alert(j.error||'操作失败');return;}"
            "alert('命令已提交，主机将在 5 秒后'+label+'。');}"
            "</script>");
    }

    /* Client JS: Instant filter, mkdir, delete, preview, and 20MB auto-chunked upload */
    sb_append_str(out, "<script>\nconst CUR_PATH = \"");
    sb_append_json_escaped(out, dir_res->clean_vpath);
    sb_append_str(out, "\";\nconst REQUIRE_DEL_PASS = ");
    sb_append_str(out, (cfg->delete_password[0] != '\0') ? "true" : "false");
    sb_append_str(out, ";\nconst ENABLE_TRASH = ");
    sb_append_str(out, cfg->enable_trash ? "true" : "false");
    sb_append_str(out, ";\nconst CAN_UPLOAD = ");
    sb_append_str(out, (req->acct_perms & ACCT_P_UPLOAD) ? "true" : "false");
    sb_append_str(out, ";\nconst REQUIRE_POWER_PASS = ");
    sb_append_str(out, (cfg->power_password[0] != '\0') ? "true" : "false");
    sb_append_str(out,
        ";\n"
        "function filterRows(){\n"
        "  const q = document.getElementById('qFilter').value.toLowerCase();\n"
        /* Filter must cover whatever is on screen: rows in the detailed view,
         * tiles in the grid view. */
        "  document.querySelectorAll('.frow').forEach(tr => {\n"
        "    const n = (tr.getAttribute('data-name')||'').toLowerCase();\n"
        "    tr.style.display = n.includes(q) ? '' : 'none';\n"
        "  });\n"
        "  document.querySelectorAll('.tile').forEach(t => {\n"
        "    const n = (t.getAttribute('data-name')||'').toLowerCase();\n"
        "    t.style.display = n.includes(q) ? '' : 'none';\n"
        "  });\n"
        "}\n"
        "function goSearch(allMounts){\n"
        "  const q = document.getElementById('qSearch').value.trim();\n"
        "  if(!q){alert('请输入搜索关键词');return;}\n"
        "  const base = allMounts ? '/' : CUR_PATH;\n"
        "  location.href='/search?q='+encodeURIComponent(q)+'&path='+encodeURIComponent(base);\n"
        "}\n"
        "async function createSubDir(){\n"
        "  const name = prompt('请输入新建文件夹名称:');\n"
        "  if(!name || !name.trim()) return;\n"
        "  const r = await fetch('/api/mkdir?path='+encodeURIComponent(CUR_PATH)+'&name='+encodeURIComponent(name.trim()), {method:'POST'});\n"
        "  const j = await r.json();\n"
        "  if(!j.ok){ alert(j.error||'创建失败'); return; }\n"
        "  location.reload();\n"
        "}\n"
        "async function deleteItem(btn){\n"
        "  const target = btn.getAttribute('data-target');\n"
        /* Fall back to the last path segment so the dialog never shows 「」. */
        "  const label = btn.getAttribute('data-label') || (target||'').split('/').pop() || target || '该项';\n"
        /* Name the real consequence: with the recycle bin enabled the file is
         * recoverable, so saying 永久删除 would be a lie. */
        "  const hint = ENABLE_TRASH ? '（会先放进回收站，可还原）' : '（此操作不可恢复）';\n"
        "  if(!confirm('确定要删除「'+label+'」吗？'+hint)) return;\n"
        "  let headers = {};\n"
        "  if(REQUIRE_DEL_PASS){\n"
        "    const delpass = prompt('请输入删除密码:');\n"
        "    if(delpass === null) return;\n"
        "    headers = {'X-CFFS-Delete-Password': delpass};\n"
        "  }\n"
        "  const r = await fetch('/api/delete?path='+encodeURIComponent(target), {method:'POST', headers: headers});\n"
        "  const j = await r.json();\n"
        "  if(!j.ok){ alert(j.error||'删除失败（文件夹需为空才能删除）'); return; }\n"
        "  location.reload();\n"
        "}\n");
    /* Split into two calls: a single concatenated literal must stay below the
     * 4095-char ISO C minimum (-Wpedantic -Werror in CI). */
    sb_append_str(out,
        "function openPreview(el){\n"
        "  const url = el.getAttribute('data-url');\n"
        "  const mime = el.getAttribute('data-mime')||'';\n"
        "  document.getElementById('pvTitle').textContent = el.getAttribute('data-title')||'预览';\n"
        "  const body = document.getElementById('pvBody');\n"
        "  body.innerHTML = '';\n"
        "  if(mime.startsWith('video/')){\n"
        "    const v = document.createElement('video'); v.controls = true; v.autoplay = true; v.src = url; body.appendChild(v);\n"
        "  } else if(mime.startsWith('audio/')){\n"
        "    const a = document.createElement('audio'); a.controls = true; a.autoplay = true; a.src = url; body.appendChild(a);\n"
        "  } else if(mime.startsWith('image/')){\n"
        "    const img = document.createElement('img'); img.src = url; body.appendChild(img);\n"
        "  } else {\n"
        "    window.open(url, '_blank'); return false;\n"
        "  }\n"
        "  document.getElementById('pvModal').classList.add('open');\n"
        "  return false;\n"
        "}\n"
        "function closePreview(){\n"
        "  const body = document.getElementById('pvBody'); body.innerHTML = '';\n"
        "  document.getElementById('pvModal').classList.remove('open');\n"
        "}\n");
    sb_append_str(out, UPLOAD_JS_X);
    sb_append_str(out, UPLOAD_JS);
    sb_append_str(out, UPLOAD_JS_UI);
    sb_append_str(out, DROPZONE_JS);
    sb_append_str(out, BATCH_JS);
    sb_append_str(out, FILEOP_JS);
    sb_append_str(out, SHARE_JS);
    sb_append_str(out, GRID_JS);        /* needs the helpers above */
    sb_append_str(out, GRID_JS_INIT);
    sb_append_str(out, "</script></div></body></html>");

    return 0;
}

int render_search_html(server_config_t *cfg, const http_request_t *req, const char *base_vpath, const char *keyword,
                       const search_results_t *results, const char *err_msg, strbuf_t *out) {
    sb_init(out, 16384);
    append_html_head(out, "文件搜索");

    sb_append_str(out, "<div class=\"topbar\"><a class=\"brand\" href=\"/\">&#128187; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</a><div class=\"toolbar\">"
                       "<input type=\"text\" id=\"qSearch\" placeholder=\"搜索文件名...\" value=\"");
    sb_append_html_escaped(out, keyword ? keyword : "");
    sb_append_str(out, "\" onkeydown=\"if(event.key==='Enter')goSearch()\">"
                       "<button class=\"btn btn-primary\" onclick=\"goSearch()\">&#128269; 搜索</button>"
                       "<a class=\"btn\" href=\"/\">返回首页</a>"
                       "</div></div>");

    sb_append_str(out, "<div class=\"crumbs\"><a href=\"/\">&#127968; 全部磁盘</a>"
                       "<span class=\"sep\">/</span><span>文件搜索（范围仅限已挂载目录）</span></div>");

    /* Scope selector */
    sb_append_str(out, "<div class=\"card\" style=\"padding:14px 16px;margin-bottom:14px\">"
                       "<div style=\"display:flex;flex-wrap:wrap;gap:8px;align-items:center\">"
                       "<span style=\"font-weight:700\">搜索范围：</span>"
                       "<select id=\"scopeSel\" style=\"padding:8px 12px;border:1px solid #cbd5e1;border-radius:8px;font-size:14px;max-width:100%\">");
    sb_append_str(out, "<option value=\"/\">全部已挂载目录</option>");
    cffs_mutex_lock(&cfg->lock);
    for (int i = 0; i < cfg->mount_count; i++) {
        char mv[160];
        snprintf(mv, sizeof(mv), "/%s", cfg->mounts[i].name);
        bool selected = (base_vpath && strcmp(base_vpath, mv) == 0) ||
                        (base_vpath && strncmp(base_vpath, mv, strlen(mv)) == 0 &&
                         (base_vpath[strlen(mv)] == '/' || base_vpath[strlen(mv)] == '\0'));
        sb_append_str(out, "<option value=\"");
        sb_append_html_escaped(out, mv);
        sb_append_str(out, selected ? "\" selected>" : "\">");
        sb_append_html_escaped(out, cfg->mounts[i].name);
        sb_append_str(out, "</option>");
    }
    cffs_mutex_unlock(&cfg->lock);
    sb_append_str(out, "</select>");
    if (base_vpath && strcmp(base_vpath, "/") != 0) {
        sb_append_str(out, "<span style=\"font-size:13px;color:#64748b\">当前：");
        sb_append_html_escaped(out, base_vpath);
        sb_append_str(out, "（<a href=\"/search?q=");
        sb_append_url_encoded_path(out, keyword ? keyword : "");
        sb_append_str(out, "&path=%2F\">改搜全部</a>）</span>");
    }
    sb_append_str(out, "</div>");
    sb_append_str(out, "<div style=\"font-size:12px;color:#64748b;margin-top:8px\">"
                       "仅按文件名模糊匹配（不区分大小写），最多显示 200 条结果；大目录首次搜索可能需要几秒。</div></div>");

    if (err_msg) {
        sb_append_str(out, "<div class=\"card\" style=\"padding:28px;text-align:center;color:#dc2626\">");
        sb_append_html_escaped(out, err_msg);
        sb_append_str(out, "</div>");
    } else if (!results) {
        sb_append_str(out, "<div class=\"card\" style=\"padding:28px;text-align:center;color:#64748b\">"
                           "请输入关键词后点击搜索。</div>");
    } else if (results->count == 0) {
        sb_append_str(out, "<div class=\"card\" style=\"padding:28px;text-align:center;color:#64748b\">"
                           "未找到匹配「");
        sb_append_html_escaped(out, keyword ? keyword : "");
        sb_append_str(out, "」的文件或文件夹。</div>");
    } else {
        sb_appendf(out, "<div class=\"card\" style=\"padding:12px 16px;margin-bottom:12px;font-size:13px;color:#475569\">"
                        "找到 %u 条结果（已扫描 %u 项）",
                   (unsigned)results->count, (unsigned)results->visited);
        if (results->truncated) {
            sb_append_str(out, "，<span style=\"color:#dc2626;font-weight:700\">结果过多仅显示前 200 条，请缩小范围或细化关键词</span>");
        }
        sb_append_str(out, "</div>");
        sb_append_str(out,
            "<div class=\"card\"><table><thead><tr>"
            "<th><input type=\"checkbox\" class=\"selbox\" id=\"selAll\" onclick=\"toggleSelAll(this)\" title=\"全选/取消全选\">名称</th>"
            "<th class=\"hide-sm\">所在位置</th>"
            "<th style=\"width:110px\">大小</th>"
            "<th class=\"hide-sm\" style=\"width:155px\">修改时间</th>"
            "<th style=\"width:150px;text-align:right\">操作</th>"
            "</tr></thead><tbody>");

        bool need_del_pass = (cfg->delete_password[0] != '\0');
        for (size_t i = 0; i < results->count; i++) {
            const search_result_t *r = &results->items[i];
            char sz_str[64], tm_str[64];
            if (r->is_dir) snprintf(sz_str, sizeof(sz_str), "-");
            else format_human_size(r->size, sz_str, sizeof(sz_str));
            format_mtime(r->mtime, tm_str, sizeof(tm_str));

            /* Parent dir for display. */
            char parent[CFFS_MAX_PATH];
            snprintf(parent, sizeof(parent), "%s", r->vpath);
            char *ls = strrchr(parent, '/');
            if (ls && ls != parent) *ls = '\0';
            else snprintf(parent, sizeof(parent), "/");

            sb_append_str(out, "<tr class=\"frow\"><td><input type=\"checkbox\" class=\"selBox\" data-path=\"");
            sb_append_html_escaped(out, r->vpath);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, r->name);
            sb_append_str(out, r->is_dir ? "\" data-isdir=\"1\" data-url=\"" : "\" data-isdir=\"0\" data-url=\"");
            sb_append_url_encoded_path(out, r->vpath);
            if (!r->is_dir) sb_append_str(out, "?dl=1");
            sb_append_str(out, "\" onchange=\"updateSelBar()\">");
            if (r->is_dir) {
                sb_append_str(out, "<a class=\"fname\" href=\"");
                sb_append_url_encoded_path(out, r->vpath);
                sb_append_str(out, "\">&#128193; ");
            } else if (req->acct_perms & ACCT_P_DOWNLOAD) {
                sb_append_str(out, "<a class=\"fname\" href=\"");
                sb_append_url_encoded_path(out, r->vpath);
                sb_append_str(out, "?dl=1\">&#128196; ");
            } else {
                sb_append_str(out, "<span class=\"fname\">&#128196; ");
            }
            sb_append_html_escaped(out, r->name);
            sb_append_str(out, r->is_dir || (req->acct_perms & ACCT_P_DOWNLOAD) ? "</a>" : "</span>");
            sb_append_str(out, "</td><td class=\"meta hide-sm\">");
            sb_append_html_escaped(out, parent);
            sb_appendf(out, "</td><td class=\"meta\">%s</td><td class=\"meta hide-sm\">%s</td>"
                            "<td><div class=\"actions\">", sz_str, tm_str);
            if (r->is_dir) {
                sb_append_str(out, "<a class=\"btn\" href=\"");
                sb_append_url_encoded_path(out, r->vpath);
                sb_append_str(out, "\">进入</a>");
                if (req->acct_perms & ACCT_P_DOWNLOAD) {
                    sb_append_str(out, "<a class=\"btn\" href=\"");
                    sb_append_url_encoded_path(out, r->vpath);
                    sb_append_str(out, "?download=zip\">打包</a>");
                }
            } else if (req->acct_perms & ACCT_P_DOWNLOAD) {
                sb_append_str(out, "<a class=\"btn\" href=\"");
                sb_append_url_encoded_path(out, r->vpath);
                sb_append_str(out, "?dl=1\">下载</a>");
            }
            bool can_del = (r->is_dir && (req->acct_perms & ACCT_P_MKDIR) && (cfg->allow_mkdir || need_del_pass)) ||
                           (!r->is_dir && (req->acct_perms & ACCT_P_DELETE) && (cfg->allow_delete || need_del_pass));
            if (can_del) {
                sb_append_str(out, "<button class=\"btn btn-danger\" data-target=\"");
                sb_append_html_escaped(out, r->vpath);
                sb_append_str(out, "\" data-label=\"");
                sb_append_html_escaped(out, r->name);
                sb_append_str(out, "\" onclick=\"deleteItem(this)\">删除</button>");
            }
            sb_append_str(out, "</div></td></tr>");
        }
        sb_append_str(out, "</tbody></table></div>");
        render_selbar(out, cfg, req);
    }

    sb_append_str(out, "<script>\nconst REQUIRE_DEL_PASS = ");
    sb_append_str(out, (cfg->delete_password[0] != '\0') ? "true" : "false");
    sb_append_str(out, ";\nconst ENABLE_TRASH = ");
    sb_append_str(out, cfg->enable_trash ? "true" : "false");
    sb_append_str(out, ";\nconst REQUIRE_POWER_PASS = ");
    sb_append_str(out, (cfg->power_password[0] != '\0') ? "true" : "false");
    sb_append_str(out,
        ";\n"
        "function goSearch(){\n"
        "  const q = document.getElementById('qSearch').value.trim();\n"
        "  if(!q){alert('请输入搜索关键词');return;}\n"
        "  const scope = document.getElementById('scopeSel').value;\n"
        "  location.href='/search?q='+encodeURIComponent(q)+'&path='+encodeURIComponent(scope);\n"
        "}\n"
        "async function deleteItem(btn){\n"
        "  const target = btn.getAttribute('data-target');\n"
        /* Fall back to the last path segment so the dialog never shows 「」. */
        "  const label = btn.getAttribute('data-label') || (target||'').split('/').pop() || target || '该项';\n"
        /* Name the real consequence: with the recycle bin enabled the file is
         * recoverable, so saying 永久删除 would be a lie. */
        "  const hint = ENABLE_TRASH ? '（会先放进回收站，可还原）' : '（此操作不可恢复）';\n"
        "  if(!confirm('确定要删除「'+label+'」吗？'+hint)) return;\n"
        "  let headers = {};\n"
        "  if(REQUIRE_DEL_PASS){\n"
        "    const delpass = prompt('请输入删除密码:');\n"
        "    if(delpass === null) return;\n"
        "    headers = {'X-CFFS-Delete-Password': delpass};\n"
        "  }\n"
        "  const r = await fetch('/api/delete?path='+encodeURIComponent(target), {method:'POST', headers: headers});\n"
        "  const j = await r.json();\n"
        "  if(!j.ok){ alert(j.error||'删除失败（文件夹需为空才能删除）'); return; }\n"
        "  location.reload();\n"
        "}\n");
    sb_append_str(out, BATCH_JS);
    sb_append_str(out, FILEOP_JS);
    sb_append_str(out, SHARE_JS);
    sb_append_str(out, "</script></div></body></html>");

    return 0;
}

int render_trash_html(server_config_t *cfg, const http_request_t *req, strbuf_t *out) {
    (void)req;
    sb_init(out, 16384);
    append_html_head(out, "回收站");

    sb_append_str(out, "<div class=\"topbar\"><a class=\"brand\" href=\"/\">&#128187; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</a><div class=\"toolbar\">"
                       "<span style=\"font-weight:700\">&#128465; 回收站</span>"
                       "<a class=\"btn\" href=\"/\">返回首页</a>"
                       "</div></div>");

    sb_append_str(out, "<div class=\"card\" style=\"padding:14px 18px;margin-bottom:14px;color:#64748b;font-size:13px\">"
                       "删除的文件和文件夹会先移入各挂载目录的回收站，可还原到原位置或彻底删除。"
                       "回收站条目超过保留天数后会在服务启动时自动清空。</div>");

    cffs_mutex_lock(&cfg->lock);
    int mount_count = cfg->mount_count;
    char mount_names[CFFS_MAX_MOUNTS][128];
    for (int i = 0; i < mount_count; i++) {
        snprintf(mount_names[i], sizeof(mount_names[i]), "%s", cfg->mounts[i].name);
    }
    cffs_mutex_unlock(&cfg->lock);

    bool any = false;
    for (int mi = 0; mi < mount_count; mi++) {
        trash_entry_t *arr = NULL;
        int count = 0;
        if (trash_list_mount(cfg, mount_names[mi], &arr, &count) != 0 || count == 0) {
            free(arr);
            continue;
        }
        any = true;
        sb_append_str(out, "<div class=\"card\" style=\"padding:16px;margin-bottom:14px\">");
        sb_append_str(out, "<div style=\"display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:8px;margin-bottom:10px\">"
                           "<div style=\"font-weight:700\">&#128190; ");
        sb_append_html_escaped(out, mount_names[mi]);
        sb_appendf(out, " <span style=\"color:#64748b;font-weight:400\">（%d 项）</span></div>", count);
        sb_append_str(out, "<button class=\"btn btn-danger\" data-mount=\"");
        sb_append_html_escaped(out, mount_names[mi]);
        sb_append_str(out, "\" onclick=\"purgeAll(this)\">清空该挂载回收站</button></div>");
        sb_append_str(out, "<table><thead><tr><th>名称</th><th style=\"width:220px\">原位置</th>"
                           "<th style=\"width:130px\">删除时间</th><th style=\"width:90px\">大小</th>"
                           "<th style=\"width:90px\">操作人</th><th style=\"width:170px\">操作</th></tr></thead><tbody>");
        for (int i = 0; i < count; i++) {
            char tm_str[64];
            format_mtime(arr[i].deleted_at, tm_str, sizeof(tm_str));
            char sz_str[64] = "-";
            if (!arr[i].is_dir) format_human_size(arr[i].size, sz_str, sizeof(sz_str));
            sb_append_str(out, "<tr><td>");
            sb_append_html_escaped(out, arr[i].trash_name);
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, arr[i].orig_vpath[0] ? arr[i].orig_vpath : "（未知）");
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, tm_str);
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, sz_str);
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, arr[i].user[0] ? arr[i].user : "-");
            sb_append_str(out, "</td><td><div class=\"actions\">"
                               "<button class=\"btn\" data-mount=\"");
            sb_append_html_escaped(out, mount_names[mi]);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, arr[i].trash_name);
            sb_append_str(out, "\" onclick=\"trashAction('restore',this)\">还原</button>"
                               "<button class=\"btn btn-danger\" data-mount=\"");
            sb_append_html_escaped(out, mount_names[mi]);
            sb_append_str(out, "\" data-name=\"");
            sb_append_html_escaped(out, arr[i].trash_name);
            sb_append_str(out, "\" onclick=\"trashAction('purge',this)\">彻底删除</button>"
                               "</div></td></tr>");
        }
        sb_append_str(out, "</tbody></table></div>");
        free(arr);
    }

    if (!any) {
        sb_append_str(out, "<div class=\"card\" style=\"padding:32px;text-align:center;color:#64748b\">"
                           "回收站是空的，删除的文件会先出现在这里。</div>");
    }

    sb_append_str(out,
        "<script>"
        "async function trashAction(action,btn){"
        "var mount=btn.getAttribute('data-mount'),name=btn.getAttribute('data-name');"
        "var msg=action==='restore'?'确定要还原「'+name+'」吗？':'确定要彻底删除「'+name+'」吗？此操作不可恢复！';"
        "if(!confirm(msg))return;"
        "var r=await fetch('/api/trash?action='+action+'&mount='+encodeURIComponent(mount)+'&name='+encodeURIComponent(name),{method:'POST'});"
        "var j=await r.json();"
        "if(!j.ok){alert(j.error||'操作失败');return;}"
        "location.reload();"
        "}"
        "async function purgeAll(btn){"
        "var mount=btn.getAttribute('data-mount');"
        "if(!confirm('确定要清空「'+mount+'」的整个回收站吗？此操作不可恢复！'))return;"
        "var r=await fetch('/api/trash?action=purge_all&mount='+encodeURIComponent(mount),{method:'POST'});"
        "var j=await r.json();"
        "if(!j.ok){alert(j.error||'清空失败');return;}"
        "location.reload();"
        "}"
        "</script></div></body></html>");
    return 0;
}

/* Public read-only listing for a share link: /s/<token>/... */
int render_share_html(server_config_t *cfg, const share_entry_t *share,
                      const char *sub, const char *real_dir, strbuf_t *out) {
    sb_init(out, 16384);
    char title[192];
    snprintf(title, sizeof(title), "分享 · %s", cfg->title);
    append_html_head(out, title);

    sb_append_str(out, "<div class=\"topbar\"><span class=\"brand\">&#128279; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</span><div class=\"toolbar\">"
                       "<span class=\"btn\" style=\"cursor:default\">只读分享</span>"
                       "<a class=\"btn\" href=\"/s/");
    sb_append_html_escaped(out, share->token);
    sb_append_str(out, "\">分享根目录</a></div></div>");

    /* Breadcrumbs built from the sub path, each link back to its own level. */
    sb_append_str(out, "<div class=\"crumbs\">");
    for (size_t i = 0; i < strlen(sub); i++) (void)i;
    sb_append_str(out, "<a href=\"/s/");
    sb_append_html_escaped(out, share->token);
    sb_append_str(out, "\">&#128193; 根目录</a>");
    if (sub[0] != '\0') {
        char walked[CFFS_MAX_PATH] = {0};
        const char *p = sub;
        while (*p) {
            const char *slash = strchr(p, '/');
            size_t seglen = slash ? (size_t)(slash - p) : strlen(p);
            if (seglen == 0) { p = slash ? slash + 1 : p + seglen; continue; }
            if (walked[0] != '\0') {
                size_t wl = strlen(walked);
                if (wl + 1 + seglen + 1 < sizeof(walked)) {
                    walked[wl] = '/';
                    memcpy(walked + wl + 1, p, seglen);
                    walked[wl + 1 + seglen] = '\0';
                }
            } else {
                if (seglen + 1 < sizeof(walked)) {
                    memcpy(walked, p, seglen);
                    walked[seglen] = '\0';
                }
            }
            sb_append_str(out, " <span class=\"crumb-sep\">/</span> <a href=\"/s/");
            sb_append_html_escaped(out, share->token);
            sb_append_str(out, "/");
            sb_append_url_encoded_path(out, walked);
            sb_append_str(out, "\">");
            char seg[256];
            size_t copy = seglen < sizeof(seg) - 1 ? seglen : sizeof(seg) - 1;
            memcpy(seg, p, copy);
            seg[copy] = '\0';
            sb_append_html_escaped(out, seg);
            sb_append_str(out, "</a>");
            p = slash ? slash + 1 : p + seglen;
        }
    }
    sb_append_str(out, "</div>");

    fs_dir_t *dp = fs_opendir_utf8(real_dir);
    if (!dp) {
        sb_append_str(out, "<div class=\"card\" style=\"padding:28px;text-align:center;color:#64748b\">"
                           "无法读取该目录</div></div></body></html>");
        return 0;
    }

    sb_append_str(out, "<div class=\"card\" style=\"padding:6px 0\"><table><thead><tr>"
                       "<th>名称</th><th style=\"width:110px\">大小</th>"
                       "<th style=\"width:160px\">修改时间</th><th style=\"width:110px\">操作</th>"
                       "</tr></thead><tbody>");

    /* Collect names first so directories sort ahead of files. */
    char (*names)[CFFS_MAX_NAME] = (char (*)[CFFS_MAX_NAME])calloc(2048, CFFS_MAX_NAME);
    bool *dirs = (bool *)calloc(2048, sizeof(bool));
    uint64_t *sizes = (uint64_t *)calloc(2048, sizeof(uint64_t));
    int64_t *mts = (int64_t *)calloc(2048, sizeof(int64_t));
    size_t count = 0;
    if (names && dirs && sizes && mts) {
        fs_dirent_t ent;
        while (count < 2048 && fs_readdir_utf8(dp, &ent) > 0) {
            if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) continue;
            if (strcmp(ent.name, CFFS_TRASH_DIR_NAME) == 0) continue;
            snprintf(names[count], CFFS_MAX_NAME, "%s", ent.name);
            dirs[count] = ent.is_dir;
            sizes[count] = ent.size;
            mts[count] = ent.mtime;
            count++;
        }
    }
    fs_closedir_utf8(dp);

    for (size_t i = 0; i < count; i++) {
        if (!dirs[i]) continue;
        char link_sub[CFFS_MAX_PATH];
        if (sub[0] != '\0') snprintf(link_sub, sizeof(link_sub), "%s/%s", sub, names[i]);
        else snprintf(link_sub, sizeof(link_sub), "%s", names[i]);
        sb_append_str(out, "<tr class=\"frow\"><td><a class=\"fname\" href=\"/s/");
        sb_append_html_escaped(out, share->token);
        sb_append_str(out, "/");
        sb_append_url_encoded_path(out, link_sub);
        sb_append_str(out, "\">&#128193; ");
        sb_append_html_escaped(out, names[i]);
        sb_append_str(out, "</a></td><td class=\"meta\">-</td><td class=\"meta hide-sm\">");
        char tm[64];
        format_mtime(mts[i], tm, sizeof(tm));
        sb_append_html_escaped(out, tm);
        sb_append_str(out, "</td><td><div class=\"actions\"><a class=\"btn\" href=\"/s/");
        sb_append_html_escaped(out, share->token);
        sb_append_str(out, "/");
        sb_append_url_encoded_path(out, link_sub);
        sb_append_str(out, "?download=zip\">打包下载</a></div></td></tr>");
    }
    for (size_t i = 0; i < count; i++) {
        if (dirs[i]) continue;
        char link_sub[CFFS_MAX_PATH];
        if (sub[0] != '\0') snprintf(link_sub, sizeof(link_sub), "%s/%s", sub, names[i]);
        else snprintf(link_sub, sizeof(link_sub), "%s", names[i]);
        char sz[64];
        format_human_size(sizes[i], sz, sizeof(sz));
        sb_append_str(out, "<tr class=\"frow\"><td><a class=\"fname\" href=\"/s/");
        sb_append_html_escaped(out, share->token);
        sb_append_str(out, "/");
        sb_append_url_encoded_path(out, link_sub);
        sb_append_str(out, "?dl=1\">&#128196; ");
        sb_append_html_escaped(out, names[i]);
        sb_append_str(out, "</a></td><td class=\"meta\">");
        sb_append_html_escaped(out, sz);
        sb_append_str(out, "</td><td class=\"meta hide-sm\">");
        char tm[64];
        format_mtime(mts[i], tm, sizeof(tm));
        sb_append_html_escaped(out, tm);
        sb_append_str(out, "</td><td><div class=\"actions\"><a class=\"btn\" href=\"/s/");
        sb_append_html_escaped(out, share->token);
        sb_append_str(out, "/");
        sb_append_url_encoded_path(out, link_sub);
        sb_append_str(out, "?dl=1\">下载</a></div></td></tr>");
    }
    free(names); free(dirs); free(sizes); free(mts);

    if (count == 0) {
        sb_append_str(out, "<tr><td colspan=\"4\" style=\"text-align:center;color:#94a3b8;padding:28px\">"
                           "这个分享目录是空的</td></tr>");
    }
    sb_append_str(out, "</tbody></table></div>");

    if (share->expire_at > 0) {
        char tm[64];
        format_mtime(share->expire_at, tm, sizeof(tm));
        sb_append_str(out, "<div class=\"card\" style=\"padding:12px 16px;margin-top:12px;color:#64748b;font-size:13px\">"
                           "该分享链接有效期至 ");
        sb_append_html_escaped(out, tm);
        sb_append_str(out, "。</div>");
    }
    sb_append_str(out, "</div></body></html>");
    return 0;
}

/* Logged-in management page: list, create and revoke share links. */
int render_shares_page(server_config_t *cfg, const http_request_t *req, strbuf_t *out) {
    (void)req;
    sb_init(out, 16384);
    append_html_head(out, "分享链接");

    sb_append_str(out, "<div class=\"topbar\"><a class=\"brand\" href=\"/\">&#128187; ");
    sb_append_html_escaped(out, cfg->title);
    sb_append_str(out, "</a><div class=\"toolbar\">"
                       "<span style=\"font-weight:700\">&#128279; 分享链接</span>"
                       "<a class=\"btn\" href=\"/\">返回首页</a>"
                       "<button class=\"btn btn-danger\" onclick=\"revokeAll()\">全部撤销</button>"
                       "</div></div>");

    sb_append_str(out, "<div class=\"card\" style=\"padding:14px 18px;margin-bottom:14px;color:#64748b;font-size:13px\">"
                       "分享链接无需登录即可只读浏览与下载，适合把某个文件或文件夹临时发给别人。"
                       "可设置有效期和下载次数上限，撤销后立即失效；写入类操作在分享页一律禁止。</div>");

    share_entry_t *arr = NULL;
    int count = 0;
    if (share_list(cfg, &arr, &count) != 0) count = 0;

    sb_append_str(out, "<div class=\"card\" style=\"padding:16px\">");
    if (count == 0) {
        sb_append_str(out, "<div style=\"text-align:center;color:#64748b;padding:24px\">"
                           "还没有分享链接。在目录页对文件或文件夹点「分享」即可创建。</div>");
    } else {
        sb_append_str(out, "<table><thead><tr><th>内容路径</th><th style=\"width:150px\">备注</th>"
                           "<th style=\"width:120px\">创建时间</th><th style=\"width:120px\">有效期</th>"
                           "<th style=\"width:110px\">下载次数</th><th style=\"width:170px\">操作</th>"
                           "</tr></thead><tbody>");
        for (int i = 0; i < count; i++) {
            char created[64], expire[64];
            format_mtime(arr[i].created_at, created, sizeof(created));
            if (arr[i].expire_at > 0) format_mtime(arr[i].expire_at, expire, sizeof(expire));
            else snprintf(expire, sizeof(expire), "永久");
            sb_append_str(out, "<tr class=\"frow\"><td><a class=\"fname\" href=\"/s/");
            sb_append_html_escaped(out, arr[i].token);
            sb_append_str(out, "\" target=\"_blank\">&#128279; ");
            sb_append_html_escaped(out, arr[i].vpath);
            sb_append_str(out, "</a></td><td class=\"meta\">");
            sb_append_html_escaped(out, arr[i].note[0] ? arr[i].note : "-");
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, created);
            sb_append_str(out, "</td><td class=\"meta\">");
            sb_append_html_escaped(out, expire);
            sb_append_str(out, "</td><td class=\"meta\">");
            char dl[64];
            if (arr[i].max_downloads >= 0) {
                snprintf(dl, sizeof(dl), "%lld / %lld", (long long)arr[i].downloads,
                         (long long)arr[i].max_downloads);
            } else {
                snprintf(dl, sizeof(dl), "%lld / 不限", (long long)arr[i].downloads);
            }
            sb_append_html_escaped(out, dl);
            sb_append_str(out, "</td><td><div class=\"actions\">"
                               "<button class=\"btn\" data-token=\"");
            sb_append_html_escaped(out, arr[i].token);
            sb_append_str(out, "\" onclick=\"copyShare(this)\">复制链接</button>"
                               "<button class=\"btn btn-danger\" data-token=\"");
            sb_append_html_escaped(out, arr[i].token);
            sb_append_str(out, "\" onclick=\"revokeShare(this)\">撤销</button>"
                               "</div></td></tr>");
        }
        sb_append_str(out, "</tbody></table>");
    }
    free(arr);
    sb_append_str(out, "</div>");

    sb_append_str(out,
        "<script>"
        "function shareUrl(t){return location.origin+'/s/'+t;}"
        "async function copyShare(btn){"
        "var t=btn.getAttribute('data-token'),u=shareUrl(t);"
        "try{await navigator.clipboard.writeText(u);btn.textContent='已复制';}"
        "catch(e){prompt('复制下面的链接：',u);}"
        "setTimeout(function(){btn.textContent='复制链接';},1500);"
        "}"
        "async function revokeShare(btn){"
        "var t=btn.getAttribute('data-token');"
        "if(!confirm('撤销后该链接立即失效，确定吗？'))return;"
        "var r=await fetch('/api/share?action=revoke&token='+encodeURIComponent(t),{method:'POST'});"
        "var j=await r.json();"
        "if(!j.ok){alert(j.error||'撤销失败');return;}"
        "location.reload();"
        "}"
        "async function revokeAll(){"
        "if(!confirm('确定撤销全部分享链接吗？'))return;"
        "var r=await fetch('/api/share?action=revoke_all',{method:'POST'});"
        "var j=await r.json();"
        "if(!j.ok){alert(j.error||'操作失败');return;}"
        "location.reload();"
        "}"
        "</script></div></body></html>");
    return 0;
}
