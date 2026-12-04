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
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,260px),1fr));gap:clamp(10px,1.5vw,14px)}"
    ".drive-card{background:#fff;border-radius:12px;padding:16px 18px;box-shadow:0 2px 10px rgba(15,23,42,.05);"
    "display:flex;flex-direction:column;justify-content:space-between;gap:10px;border:1px solid #e2e8f0;transition:.15s}"
    ".drive-card:hover{border-color:#93c5fd;transform:translateY(-1px)}"
    ".drive-title{font-size:17px;font-weight:700;color:#0f172a;text-decoration:none;display:flex;align-items:center;gap:8px}"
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
    ".actions .btn{padding:6px 8px}.drive-card>div:last-child{flex-wrap:wrap;gap:8px}.modal-head{gap:8px}}";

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
    "  if(!confirm('确定要永久删除选中的 '+sel.length+' 项吗？'))return;\n"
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
            sb_append_str(out, "\">&#128190; ");
            sb_append_html_escaped(out, m->name);
            sb_append_str(out, "</a><div class=\"drive-path\" style=\"margin-top:8px\">路径: ");
            sb_append_html_escaped(out, m->raw_path);
            sb_append_str(out, "</div></div><div style=\"display:flex;justify-content:space-between;align-items:center\">");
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
            "<button class=\"btn btn-primary\" onclick=\"document.getElementById('filePicker').click()\">&#11014; 上传文件</button>");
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
    sb_append_str(out, "</div></div>");

    render_breadcrumbs(out, dir_res->clean_vpath);

    /* Chunked Upload Progress Box */
    sb_append_str(out,
        "<div id=\"progBox\"><div id=\"progText\" style=\"font-size:13px;font-weight:600;color:#1d4ed8\">准备上传...</div>"
        "<div class=\"bar-bg\"><div class=\"bar-fg\" id=\"progBar\"></div></div></div>");

    /* Table */
    sb_append_str(out,
        "<div class=\"card\"><table><thead><tr>"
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
        sb_append_str(out, "<tr><td colspan=\"4\" style=\"text-align:center;color:#94a3b8;padding:28px\">此文件夹为空（可直接拖拽文件到网页上传）</td></tr>");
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
            sb_append_str(out, "<button class=\"btn btn-danger\" data-target=\"");
            sb_append_html_escaped(out, item_vpath);
            sb_append_str(out, "\" data-label=\"");
            sb_append_html_escaped(out, it->name);
            sb_append_str(out, "\" onclick=\"deleteItem(this)\">删除</button>");
        }
        sb_append_str(out, "</div></td></tr>");
    }

    free(items);
    sb_append_str(out, "</tbody></table></div>");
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
    sb_append_str(out, ";\nconst REQUIRE_POWER_PASS = ");
    sb_append_str(out, (cfg->power_password[0] != '\0') ? "true" : "false");
    sb_append_str(out,
        ";\n"
        "function filterRows(){\n"
        "  const q = document.getElementById('qFilter').value.toLowerCase();\n"
        "  document.querySelectorAll('.frow').forEach(tr => {\n"
        "    const n = (tr.getAttribute('data-name')||'').toLowerCase();\n"
        "    tr.style.display = n.includes(q) ? '' : 'none';\n"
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
        "  const label = btn.getAttribute('data-label');\n"
        "  if(!confirm('确定要永久删除「'+label+'」吗？')) return;\n"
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
        "}\n"
        "async function uploadSelected(files){\n"
        "  if(!files || !files.length) return;\n"
        "  const CHUNK = 20 * 1024 * 1024; /* 20MB 分片，轻松绕过 Cloudflare 100MB 单次请求限制 */\n"
        "  const box = document.getElementById('progBox');\n"
        "  const txt = document.getElementById('progText');\n"
        "  const bar = document.getElementById('progBar');\n"
        "  box.style.display = 'block';\n"
        "  for(let fi = 0; fi < files.length; fi++){\n"
        "    const f = files[fi];\n"
        "    let offset = 0;\n"
        "    const total = f.size;\n"
        "    const t0 = Date.now();\n"
        "    do {\n"
        "      const end = Math.min(offset + CHUNK, total);\n"
        "      const blob = f.slice(offset, end);\n"
        "      const url = '/api/upload?path='+encodeURIComponent(CUR_PATH)+'&name='+encodeURIComponent(f.name)+'&offset='+offset;\n"
        "      const r = await fetch(url, {method:'POST', body: blob});\n"
        "      const j = await r.json();\n"
        "      if(!j.ok){ alert('上传失败: '+(j.error||'未知错误')); return; }\n"
        "      offset = end;\n"
        "      const pct = total > 0 ? Math.round((offset / total) * 100) : 100;\n"
        "      const sec = Math.max((Date.now() - t0) / 1000, 0.1);\n"
        "      const spd = (offset / 1048576 / sec).toFixed(2);\n"
        "      bar.style.width = pct + '%';\n"
        "      txt.textContent = '['+(fi+1)+'/'+files.length+'] 正在上传 '+f.name+' ('+pct+'% · '+spd+' MB/s)';\n"
        "    } while(offset < total);\n"
        "  }\n"
        "  txt.textContent = '上传完成，正在刷新...';\n"
        "  location.reload();\n"
        "}\n"
        "document.addEventListener('dragover', e => e.preventDefault());\n"
        "document.addEventListener('drop', e => {\n"
        "  e.preventDefault();\n"
        "  if(e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files.length){\n"
        "    uploadSelected(e.dataTransfer.files);\n"
        "  }\n"
        "});\n");
    sb_append_str(out, BATCH_JS);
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
        "  const label = btn.getAttribute('data-label');\n"
        "  if(!confirm('确定要永久删除「'+label+'」吗？')) return;\n"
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
