@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

set "SRCS=src\platform.c src\util.c src\config.c src\path_guard.c src\http.c src\audit.c src\log.c src\auth.c src\trash.c src\share.c src\tls.c src\search.c src\render.c src\handlers.c src\server.c src\win_service.c src\zip_archive.c src\win_ui.c src\main.c"

where gcc >nul 2>&1
if %errorlevel% equ 0 (
    echo [编译] 检测到 MinGW GCC，正在编译...
    where windres >nul 2>&1
    if %errorlevel% neq 0 goto :FAIL
    windres -Iinclude resources\resource.rc -O coff -o app-resource.o
    if %errorlevel% neq 0 goto :FAIL
    gcc -O2 -Wall -Wextra -std=gnu11 -DCFFS_WIN_GUI -mwindows -Iinclude %SRCS% app-resource.o -o cf_file_server.exe -lws2_32 -lshell32 -lcomctl32 -ladvapi32 -s
    if %errorlevel% neq 0 goto :FAIL
    goto :DONE
)

where cl >nul 2>&1
if %errorlevel% equ 0 (
    echo [编译] 检测到 MSVC cl.exe，正在编译...
    rc /nologo /i include /fo app-resource.res resources\resource.rc
    if %errorlevel% neq 0 goto :FAIL
    cl /nologo /O2 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DCFFS_WIN_GUI /Iinclude %SRCS% app-resource.res /Fe:cf_file_server.exe ws2_32.lib shell32.lib user32.lib comctl32.lib advapi32.lib /link /SUBSYSTEM:WINDOWS
    if %errorlevel% neq 0 goto :FAIL
    del /q *.obj *.res >nul 2>&1
    goto :DONE
)

echo [错误] 未检测到 gcc (MinGW-w64) 或 cl.exe (Visual Studio)！
echo        你也可以直接前往 GitHub 仓库的 Actions 页面下载自动编译好的 Windows .exe 产物。
pause
exit /b 1

:DONE
echo.
echo [成功] 编译完成！已生成 cf_file_server.exe
echo 程序包含原生配置窗口、系统托盘、可自定义快捷键和开机启动开关。
pause
exit /b 0

:FAIL
echo [失败] 编译过程中出现错误，请检查上方输出。
pause
exit /b 1
