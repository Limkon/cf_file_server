# CF File Server（专为 Cloudflare Tunnel 设计的纯 C 轻量多盘/目录访问服务）

纯 C11 模块化编写，**零第三方库依赖**（Windows 原生调用 `Winsock2` + `Win32 WideChar API`），编译后仅约 **60KB~90KB 单文件 `.exe`**，内存占用不足 2MB。

专为 **Cloudflare Tunnel 内网穿透 + 浏览器域名直连** 场景打造：无需建软链接，自由将 `C:\`、`D:\`、`Y:\`（含 ImDisk 内存盘）或任意指定文件夹加入网页访问。

---

## 核心特性

- **多盘/多目录虚拟挂载**：支持在 `config.ini`、命令行 `--add`，或**直接在网页端点击「+ 添加访问目录 / 磁盘」**动态添加本机任意盘符与目录。
- **原生 UTF-8 / 中文路径与超大文件支持**：底层全量使用 Windows 宽字符 API 与 64 位文件偏移（`_fseeki64`），完美支持中文文件名及 4GB/几十 GB 以上大文件。
- **自动 20MB 分片上传（突破 Cloudflare 100MB 限制）**：支持多选或拖拽文件到网页上传，前端自动按 20MB 切片传输，绕开 Cloudflare 免费版单次请求 100MB 限制。
- **可控下载与目录打包**：下载权限默认开启，可在 Windows 配置窗口或 `allow_download` 配置项中关闭；开启时支持下载当前目录或任意子目录，服务端递归生成 ZIP64 压缩包，并保留中文文件名和空目录。
- **文件多选批量操作**：目录页与搜索结果页均支持复选框多选（含表头全选），底部弹出操作条，可将所选文件/目录打包为一个 ZIP 下载（重名自动加序号），或批量删除（删除密码仅需输入一次，完成后汇总成功/失败）。
- **文件名搜索（范围仅限已挂载目录）**：首页可全盘搜索，目录页可搜本目录或搜全部；按文件名模糊匹配（英文不区分大小写，中文精确匹配），最多返回 200 条结果，搜索过程经过与浏览页相同的防穿越校验，绝不越界到未挂载路径。
- **删除密码**：在 `config.ini` 或 Windows 配置窗口中设置 `delete_password` 后即开启删除功能，但每次删除文件/空目录都必须输入该密码（网页端自动弹窗索取，经 `X-CFFS-Delete-Password` 请求头提交），留空则回退到 `allow_delete` / `allow_mkdir` 开关控制。
- **登录防暴破**：同一来源连续输错 3 次密码即封禁 10 分钟；解封后若再错一次封禁 30 分钟，再错封禁 60 分钟（成功登录立即清零）。删除密码与关机密码同样独立计数防暴破，封禁仅限制对应操作，不影响浏览。Cloudflare Tunnel 场景下通过 `CF-Connecting-IP` / `X-Forwarded-For` 识别真实来源，直连时仅信任 TCP 对端地址以防伪造；封禁期间返回 `429 Too Many Requests` 并携带 `Retry-After`。
- **多账号与分级权限**：除主账号外可在 `config.ini` 的 `[accounts]` 段配置最多 16 个其他账号（Windows 桌面程序主界面点「账号管理」另开独立窗口增删改，无需手写）。每个账号可独立勾选下载/上传/新建目录/删除/关机重启权限；浏览与搜索对所有激活账号可用，其余操作还受主界面全局开关进一步限制；未激活或密码为空的账号无法登录，与主账号同名时主账号优先。默认预置 `guest` 访客账号（仅浏览权限、默认未激活），激活并设密码后即可使用。审计日志会记录实际登录用户名。
- **操作审计日志**：默认开启（`enable_audit_log`，可在 Windows 配置窗口勾选关闭），将登录失败、上传、新建、删除、关机/重启、挂载变更、批量打包下载记录到配置文件同目录的 `audit.log`（超 4MB 自动轮转保留一份备份），普通浏览与下载不记录。
- **程序内回收站**：默认开启（`enable_trash`），删除的文件与文件夹不再直接销毁，而是移入各挂载根目录下的 `.cffs_trash`（网页浏览、搜索、打包下载与路径校验均自动隐藏/拦截该目录），在顶栏「回收站」页按挂载分组列出原路径、删除时间、操作人与大小，可一键还原到原位置（同名自动加序号、原目录不存在时回落到挂载根目录）或彻底删除/整盘清空；`trash_retention_days` 控制保留天数（默认 30 天，0 为永久），服务启动时自动清理超期条目。还原/彻底删除按条目类型分别要求账号的删除（文件）或新建目录（文件夹）权限。
- **远程关机 / 重启**：可在 Windows 配置窗口中显式开启，网页端经过账号密码验证和二次确认后，可让主机在 5 秒后关机或重启；高风险功能默认关闭。设置 `power_password` 后关机/重启都必须输入该密码（网页端自动弹窗索取，经 `X-CFFS-Power-Password` 请求头提交），留空则不设密码。
- **流媒体拖拽播放 (`HTTP 206 Range`)**：内置视频、音频、图片在线预览弹窗，支持手机/电脑浏览器直接拖动进度条观看本机视频。
- **严格防目录穿越保护**：基于 `GetFullPathNameW` 规范化绝对路径前缀边界校验，彻底拦截 `..`、`:`（NTFS 数据流）等越权访问。
- **单文件 Windows 桌面程序**：仅生成 `cf_file_server.exe`，内置原生配置窗口和系统托盘；窗口可隐藏，单击/双击托盘图标、再次双击程序图标或按自定义全局快捷键可重新显示，主界面另有「退出程序」按钮可彻底关闭。
- **Windows 服务 + 注册表启动兜底**：可从配置窗口以管理员权限安装 LocalSystem 自动服务；服务运行成功时注册表启动实例自动退出，服务未运行时则由桌面程序接管，避免端口冲突。

---

## 模块结构

```text
cf_file_server/
├── include/
│   ├── platform.h      # 跨平台 Socket / 线程 / 64位 UTF-8 文件系统抽象层
│   ├── util.h          # 动态字符串缓冲、URL编解码、Base64、MIME、Range解析
│   ├── config.h        # INI 配置读写与线程安全动态目录挂载管理
│   ├── path_guard.h    # 虚拟路径映射与目录穿越安全边界校验
│   ├── http.h          # HTTP/1.1 请求头解析、流式 Body 读取与响应封装
│   ├── auth.h          # HTTP Basic Auth 账号密码认证（防时序侧信道比对）、删除/关机密码校验与三通道防暴破
│   ├── audit.h         # 操作审计日志（开关可控，超 4MB 自动轮转）
│   ├── trash.h         # 程序内回收站（按挂载存放、元数据、还原/彻底删除、保留期清理）
│   ├── search.h        # 文件名递归搜索（范围严格限定在已挂载目录内）
│   ├── render.h        # 手机/电脑自适应中文 Web UI 与分片上传前端渲染
│   ├── handlers.h      # 路由分发（目录浏览、Range文件流、分片上传、搜索、删除、在线挂载API）
│   └── server.h        # 多线程 TCP 监听服务
├── src/
│   ├── platform.c
│   ├── util.c
│   ├── config.c
│   ├── path_guard.c
│   ├── http.c
│   ├── auth.c
│   ├── audit.c
│   ├── trash.c
│   ├── render.c
│   ├── handlers.c
│   ├── server.c
│   ├── win_ui.c        # Windows 原生配置窗口、托盘、全局快捷键与开机启动
│   └── main.c          # CLI / Windows GUI 入口
├── config.example.ini  # 配置文件模板
├── Makefile            # Linux / MinGW Make 构建脚本
└── build_win.bat       # Windows 一键编译脚本（支持 MinGW GCC 或 MSVC cl）
```

---

## 获取与编译方式

### 方式 A：直接从本仓库 GitHub Actions 下载编译好的 `.exe`（免装编译器）
代码推送或提交 Pull Request 后，GitHub Actions（`Online Build and Code Audit` 工作流）会自动执行严格编译、Cppcheck 与 CodeQL 安全审计，并生成 Linux / Windows 64 位程序：
1. 打开本仓库 GitHub 页面的 **Actions** 标签页。
2. 点进最新一次 **Online Build and Code Audit** 运行记录，在底部 **Artifacts** 下载 **`cf_file_server-windows-x64`** 或 **`cf_file_server-linux-x64`** 即可使用（产物保留 14 天）。
3. 也可以在 Actions 页面选择该工作流并点击 **Run workflow** 手动触发在线编译与审计。

### Cloudflare Tunnel 自动启动修复脚本

如果 `cloudflared service install` 安装成功但服务一直停在 `START_PENDING` 或无法启动，可在**管理员 PowerShell**中运行：

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\scripts\install-cloudflared-autostart.ps1
```

脚本会隐藏输入 Tunnel Token，依次尝试官方 Windows 服务、SYSTEM 开机计划任务；如果 Windows Event Log、Task Scheduler 等系统组件异常导致两者均失败，最终会配置不依赖这些组件的当前用户注册表登录启动，并通过隐藏的 VBS 启动器避免命令行窗口。可使用 `-ForceUserLogonFallback` 直接采用最后一种方式（需要用户登录 Windows）。脚本不会输出 Token。

### 方式 B：在本地自己编译
- **Windows**：装有 MinGW-w64 (`gcc`) 或 Visual Studio (`Developer Command Prompt`)，直接双击运行 **`build_win.bat`**，即可生成唯一的 `cf_file_server.exe`。
- **Linux / POSIX**：进入 `cf_file_server` 目录执行 `make`。

---

## 快速使用与搭配 Cloudflare 穿透

1. **首次运行**：
   双击运行 `cf_file_server.exe`，程序会自动扫描本机存在的盘符（`C:\`、`D:\`、`Y:\` 等）并在同目录生成 **`config.ini`**，默认监听 **`127.0.0.1:8080`**。
2. **修改密码与目录**：
   - 打开同目录生成的 `config.ini`，将 `password = admin123456` 修改为你自己的强密码，重启程序生效。
   - 想增加特定文件夹？可以直接在网页右上角点 **「+ 添加访问目录 / 磁盘」**，或在 `config.ini` 的 `[mounts]` 下添加一行（如 `电影 = E:\Movies`），或执行：
     ```bat
     cf_file_server.exe --add 电影=E:\Movies
     ```
3. **Cloudflare 隧道绑定域名**：
   进入 Cloudflare Zero Trust ➔ **Tunnels** ➔ **添加路由** ➔ 选择 **【已发布的应用程序】**：
   - **子域**：填 `pan`（例如 `pan.example.com`）
   - **域**：选择你的域名
   - **服务类型**：选 **`HTTP`**
   - **URL**：填 **`127.0.0.1:8080`**
   保存后，手机或任意电脑浏览器打开 `https://pan.你的域名` 输入账号密码即可直接访问各盘文件！
4. **配置窗口、快捷键与开机启动**：
   Windows 首次运行会显示原生配置窗口并常驻系统托盘。关闭窗口只会隐藏 UI，单击/双击托盘图标、再次双击程序图标或按默认快捷键 **`Ctrl + Alt + F`** 可重新显示；快捷键可在窗口中点击按钮录制修改或关闭。如需彻底退出请点击主界面「退出程序」按钮（会二次确认）。程序默认勾选“开机自动启动（当前用户）”，无需管理员权限，也可随时取消。
5. **可选 Windows 服务模式**：
   在配置窗口“系统服务”一栏点击“安装”，同意 UAC 管理员授权后会安装 LocalSystem 自动服务。重启电脑后服务优先运行；注册表启动项检测到服务正常后会直接退出。若服务未运行，桌面程序会自动兜底启动服务器。卸载服务后重新运行桌面程序即可恢复普通模式。
