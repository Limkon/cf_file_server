#!/usr/bin/env python3
"""Guard: a saved bind/port change must actually take effect.

The bug this pins: 用户把「监听地址」从 127.0.0.1 改成 0.0.0.0，点保存，
界面说「设置已保存并应用！」——而实际上服务进程还在用旧地址监听，局域网
依旧连不上。桌面窗口只是配置壳子（服务在跑时它根本不监听），所以「下次
启动生效」对这类用户是死路：他们重启界面程序一百次也不会生效。

契约：
  1. win_service 暴露「重启服务」动作，且重启会等旧进程真正退出再启动
     （否则 StartService 返回 ALREADY_RUNNING，新地址静默不生效）。
  2. 桌面界面有「重启服务」按钮，并真的接到该动作上。
  3. 保存设置时若 bind/port 变了且服务在跑，必须自动重启服务。
  4. 重启失败必须给出可手工执行的兜底命令，而不是静默失败。
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SVC_H = ROOT / "include" / "win_service.h"
SVC_C = ROOT / "src" / "win_service.c"
UI = ROOT / "src" / "win_ui.c"


def fail(msg: str) -> int:
    print(f"::error::{msg}")
    return 1


def main() -> int:
    for p in (SVC_H, SVC_C, UI):
        if not p.exists():
            return fail(f"缺少文件 {p}")

    hdr = SVC_H.read_text(encoding="utf-8")
    svc = SVC_C.read_text(encoding="utf-8")
    ui = UI.read_text(encoding="utf-8")

    # 1) the action exists end to end -------------------------------------
    if "WIN_SERVICE_ACTION_RESTART" not in hdr:
        return fail("头文件没有 WIN_SERVICE_ACTION_RESTART，界面无法请求重启服务")
    if "--restart-service" not in svc:
        return fail("win_service.c 没有 --restart-service 命令行分支")
    if "restart_service(void)" not in svc:
        return fail("win_service.c 缺少 restart_service() 实现")

    # 2) restart must wait for the old process ----------------------------
    body = svc[svc.index("static int restart_service(void)"):]
    body = body[: body.index("\nbool win_service_is_installed")]
    if "SERVICE_CONTROL_STOP" not in body:
        return fail("restart_service() 没有发送停止控制码，等于什么都没重启")
    # The stop must be followed by a wait loop that watches for SERVICE_STOPPED
    # *before* StartServiceW, otherwise the restart races the dying process.
    stop_at = body.find("ControlService")
    start_at = body.find("StartServiceW")
    if stop_at < 0 or start_at < 0:
        return fail("restart_service() 必须同时有 ControlService(STOP) 和 StartServiceW")
    between = body[stop_at:start_at]
    if "SERVICE_STOPPED" not in between:
        return fail("restart_service() 在 StartService 之前没有等待服务真正停止；"
                    "此时启动返回 ALREADY_RUNNING，新监听地址静默不生效")
    after = body[start_at:]
    if "SERVICE_RUNNING" not in after:
        return fail("restart_service() 没有在启动后确认服务真的进入运行状态，"
                    "失败会被当成成功上报")

    # 3) the button exists and is wired -----------------------------------
    if 'L"\u91cd\u542f\u670d\u52a1"' not in ui:
        return fail("界面上没有「重启服务」按钮")
    if "ID_SERVICE_RESTART" not in ui:
        return fail("「重启服务」按钮没有控件 ID")
    if not re.search(r"case ID_SERVICE_RESTART:\s*restart_service_now\(", ui):
        return fail("「重启服务」按钮没有接到任何处理函数上")

    # 4) saving a bind/port change must apply it --------------------------
    save = ui[ui.index("static void save_settings(void) {"):]
    save = save[: save.index("\n}\n") + 2]
    if "old_bind" not in save or "old_port" not in save:
        return fail("save_settings() 没有记录改动前的 bind/port，"
                    "无法判断是否需要重启服务")
    if "rebind" not in save:
        return fail("save_settings() 没有判断 bind/port 是否变化")
    # The call must sit inside a guard that actually runs: a `rebind &&` test,
    # not a `0 &&` placeholder that only satisfies a substring search.
    call = re.search(r"if\s*\(\s*rebind\b[^{]*\{", save)
    if not call or "restart_service_now" not in save[call.end():call.end() + 320]:
        return fail("save_settings() 改了 bind/port 却不真的重启服务——"
                    "这正是「改成 0.0.0.0 还是不行」的根因")

    # 5) failure must be actionable ---------------------------------------
    # the definition, not the forward declaration above save_settings()
    restart_fn = ui[ui.index("static bool restart_service_now(bool quiet_success) {"):]
    restart_fn = restart_fn[: restart_fn.index("\n}\n") + 2]
    if "Restart-Service" not in restart_fn:
        return fail("重启失败时没有给出手工兜底命令，用户会卡死在原地")

    print("ok: 「重启服务」按钮存在且已接线；保存 bind/port 会自动重启服务，"
          "重启会等旧进程退出并确认新进程起来，失败给出兜底命令")
    return 0


if __name__ == "__main__":
    sys.exit(main())
