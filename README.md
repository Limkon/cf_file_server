# CF File Server（专为 Cloudflare Tunnel 设计的纯 C 轻量多盘/目录访问服务）

纯 C11 模块化编写，**零第三方库依赖**（Windows 原生调用 `Winsock2` + `Win32 WideChar API`），编译后仅约 **60KB~90KB 单文件 `.exe`**，内存占用不足 2MB。

专为 **Cloudflare Tunnel 内网穿透 + 浏览器域名直连** 场景打造：无需建软链接，自由将 `C:\`、`D:\`、`Y:\`（含 ImDisk 内存盘）或任意指定文件夹加入网页访问。

---

## 核心特性

- **多盘/多目录虚拟挂载**：支持在 `config.ini`、命令行 `--add`，或**直接在网页端点击「+ 添加访问目录 / 磁盘」**动态添加本机任意盘符与目录。
- **原生 UTF-8 / 中文路径与超大文件支持**：底层全量使用 Windows 宽字符 API 与 64 位文件偏移（`_fseeki64`），完美支持中文文件名及 4GB/几十 GB 以上大文件。
- **自动 20MB 分片上传（突破 Cloudflare 100MB 限制）**：支持多选或拖拽文件到网页上传，前端自动按 20MB 切片传输，绕开 Cloudflare 免费版单次请求 100MB 限制。
- **可控下载与目录打包**：下载权限默认开启，可在 Windows 配置窗口或 `allow_download` 配置项中关闭；开启时支持下载当前目录或任意子目录，服务端递归生成 ZIP64 压缩包，并保留中文文件名和空目录。
- **远程关机 / 重启**：可在 Windows 配置窗口中显式开启，网页端经过账号密码验证和二次确认后，可让主机在 5 秒后关机或重启；高风险功能默认关闭。
- **流媒体拖拽播放 (`HTTP 206 Range`)**：内置视频、音频、图片在线预览弹窗，支持手机/电脑浏览器直接拖动进度条观看本机视频。
- **严格防目录穿越保护**：基于 `GetFullPathNameW` 规范化绝对路径前缀边界校验，彻底拦截 `..`、`:`（NTFS 数据流）等越权访问。
- **单文件 Windows 桌面程序**：仅生成 `cf_file_server.exe`，内置原生配置窗口和系统托盘；窗口可隐藏，并可通过自定义全局快捷键重新显示。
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
│   ├── auth.h          # HTTP Basic Auth 账号密码认证（防时序侧信道比对）
│   ├── render.h        # 手机/电脑自适应中文 Web UI 与分片上传前端渲染
│   ├── handlers.h      # 路由分发（目录浏览、Range文件流、分片上传、在线挂载API）
│   └── server.h        # 多线程 TCP 监听服务
├── src/
│   ├── platform.c
│   ├── util.c
│   ├── config.c
│   ├── path_guard.c
│   ├── http.c
│   ├── auth.c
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
   Windows 首次运行会显示原生配置窗口并常驻系统托盘。关闭窗口只会隐藏 UI，双击托盘图标或按默认快捷键 **`Ctrl + Alt + F`** 可重新显示；快捷键可在窗口中修改。程序默认勾选“开机自动启动（当前用户）”，无需管理员权限，也可随时取消。
5. **可选 Windows 服务模式**：
   在配置窗口“系统服务”一栏点击“安装”，同意 UAC 管理员授权后会安装 LocalSystem 自动服务。重启电脑后服务优先运行；注册表启动项检测到服务正常后会直接退出。若服务未运行，桌面程序会自动兜底启动服务器。卸载服务后重新运行桌面程序即可恢复普通模式。
