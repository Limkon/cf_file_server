#requires -Version 5.1
<#
.SYNOPSIS
  安装 Cloudflare Tunnel 自动启动：官方服务失败时回退到 SYSTEM 计划任务；计划任务失败时回退到用户登录启动。

.EXAMPLE
  PowerShell（管理员）中运行：
  Set-ExecutionPolicy -Scope Process Bypass
  .\scripts\install-cloudflared-autostart.ps1

.NOTES
  脚本不会输出 Token。官方安装阶段会把 Token 传给 cloudflared；持久化 Token 文件仅允许 SYSTEM/Administrators 读取。
#>

[CmdletBinding()]
param(
    [string]$CloudflaredPath = "",
    [int]$ServiceWaitSeconds = 35,
    [switch]$ForceTaskFallback,
    [switch]$ForceUserLogonFallback
)

$ErrorActionPreference = "Stop"
$ServiceName = "Cloudflared"
$TaskName = "CloudflaredTunnel"
$DataDir = Join-Path $env:ProgramData "cloudflared"
$TokenFile = Join-Path $DataDir "token"

function Write-Step([string]$Message) {
    Write-Host "`n==> $Message" -ForegroundColor Cyan
}

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Find-Cloudflared([string]$RequestedPath) {
    if ($RequestedPath -and (Test-Path -LiteralPath $RequestedPath)) {
        return (Resolve-Path -LiteralPath $RequestedPath).Path
    }
    $command = Get-Command cloudflared.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $candidates = @(
        "${env:ProgramFiles(x86)}\cloudflared\cloudflared.exe",
        "$env:ProgramFiles\cloudflared\cloudflared.exe",
        "$env:ProgramFiles\Cloudflare\Cloudflared\cloudflared.exe"
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) { return $candidate }
    }
    throw "未找到 cloudflared.exe。请通过 -CloudflaredPath 指定完整路径。"
}

function Read-TunnelToken {
    $secure = Read-Host "请输入 Cloudflare Tunnel Token（输入内容不会显示）" -AsSecureString
    if ($secure.Length -eq 0) { throw "Token 不能为空。" }
    $ptr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
    }
    finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)
    }
}

function Save-TokenFile([string]$Token) {
    New-Item -ItemType Directory -Path $DataDir -Force | Out-Null
    [IO.File]::WriteAllText($TokenFile, $Token, [Text.Encoding]::ASCII)
    & icacls.exe $TokenFile /inheritance:r | Out-Null
    & icacls.exe $TokenFile /grant:r "SYSTEM:(F)" "Administrators:(F)" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "无法设置 Token 文件权限。" }
}

function Get-ServiceState {
    $service = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if (-not $service) { return "Missing" }
    return $service.Status.ToString()
}

function Stop-BrokenServiceProcess {
    $service = Get-CimInstance Win32_Service -Filter "Name='$ServiceName'" -ErrorAction SilentlyContinue
    if ($service -and $service.ProcessId -gt 0) {
        Stop-Process -Id $service.ProcessId -Force -ErrorAction SilentlyContinue
    }
    Stop-Service -Name $ServiceName -Force -ErrorAction SilentlyContinue
}

function Try-OfficialService([string]$Exe, [string]$Token) {
    Write-Step "尝试安装官方 Cloudflared Windows 服务"
    $existing = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($existing) {
        Stop-BrokenServiceProcess
        & $Exe service uninstall | Out-Host
        Start-Sleep -Seconds 2
    }

    & $Exe service install $Token | Out-Host
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "官方服务安装命令返回错误码 $LASTEXITCODE。"
        return $false
    }

    Set-Service -Name $ServiceName -StartupType Automatic -ErrorAction SilentlyContinue
    Start-Service -Name $ServiceName -ErrorAction SilentlyContinue

    $deadline = (Get-Date).AddSeconds($ServiceWaitSeconds)
    do {
        Start-Sleep -Seconds 2
        if ((Get-ServiceState) -eq "Running") {
            Write-Host "Cloudflared 官方服务已正常运行。" -ForegroundColor Green
            return $true
        }
    } while ((Get-Date) -lt $deadline)

    Write-Warning "官方服务未在 $ServiceWaitSeconds 秒内进入 Running，将使用计划任务兜底。"
    return $false
}

function Install-UserLogonFallback([string]$Exe, [string]$Token) {
    Write-Step "配置不依赖 Windows 日志服务的用户登录启动兜底"
    Stop-BrokenServiceProcess
    $service = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($service) { Set-Service -Name $ServiceName -StartupType Disabled }
    Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
    Save-TokenFile -Token $Token

    $launcher = Join-Path $DataDir "start-cloudflared.vbs"
    $exeVbs = $Exe.Replace('"', '""')
    $tokenVbs = $TokenFile.Replace('"', '""')
    $vbs = @"
Set shell = CreateObject("WScript.Shell")
command = Chr(34) & "$exeVbs" & Chr(34) & " tunnel --protocol http2 run --token-file " & Chr(34) & "$tokenVbs" & Chr(34)
shell.Run command, 0, False
"@
    [IO.File]::WriteAllText($launcher, $vbs, [Text.UTF8Encoding]::new($true))
    $runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
    New-Item -Path $runKey -Force | Out-Null
    Set-ItemProperty -Path $runKey -Name "CloudflaredTunnel" -Value ('wscript.exe "{0}"' -f $launcher)

    Start-Process -FilePath "wscript.exe" -ArgumentList ('"{0}"' -f $launcher) -WindowStyle Hidden
    Start-Sleep -Seconds 10
    $process = Get-CimInstance Win32_Process -Filter "Name='cloudflared.exe'" -ErrorAction SilentlyContinue
    if (-not $process) { throw "用户登录启动命令已创建，但 cloudflared 进程未保持运行。" }
    Write-Host "Cloudflared 已通过当前用户登录启动运行。" -ForegroundColor Green
    Write-Warning "此模式不依赖 Windows Event Log/Task Scheduler，但必须有用户登录 Windows。"
    return "UserLogon"
}

function Install-TaskFallback([string]$Exe, [string]$Token) {
    Write-Step "配置 SYSTEM 开机计划任务兜底"
    Stop-BrokenServiceProcess
    $service = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($service) { Set-Service -Name $ServiceName -StartupType Disabled }

    Save-TokenFile -Token $Token

    Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
    $arguments = 'tunnel --protocol http2 run --token-file "{0}"' -f $TokenFile
    $action = New-ScheduledTaskAction -Execute $Exe -Argument $arguments
    $trigger = New-ScheduledTaskTrigger -AtStartup
    $principal = New-ScheduledTaskPrincipal -UserId "SYSTEM" -LogonType ServiceAccount -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet `
        -RestartCount 999 `
        -RestartInterval (New-TimeSpan -Minutes 1) `
        -MultipleInstances IgnoreNew `
        -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -StartWhenAvailable

    Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger `
        -Principal $principal -Settings $settings -Description "Cloudflare Tunnel automatic startup fallback" -Force | Out-Null
    Start-ScheduledTask -TaskName $TaskName
    Start-Sleep -Seconds 10

    $task = Get-ScheduledTask -TaskName $TaskName
    $process = Get-CimInstance Win32_Process -Filter "Name='cloudflared.exe'" -ErrorAction SilentlyContinue
    if ($task.State -eq "Running" -and $process) {
        Write-Host "Cloudflared 已通过 SYSTEM 计划任务运行。" -ForegroundColor Green
        Write-Host "任务名称: $TaskName"
        return "Task"
    }

    $info = Get-ScheduledTaskInfo -TaskName $TaskName
    throw "计划任务未保持运行。状态=$($task.State)，LastTaskResult=$($info.LastTaskResult)"
}

if (-not (Test-Administrator)) {
    Write-Error "请右键 PowerShell 选择“以管理员身份运行”，然后重新执行此脚本。"
    exit 1
}

$token = $null
try {
    $exe = Find-Cloudflared -RequestedPath $CloudflaredPath
    Write-Host "cloudflared: $exe"
    & $exe --version

    $token = Read-TunnelToken
    Save-TokenFile -Token $token

    $serviceOk = $false
    $fallbackMode = $null
    if (-not $ForceTaskFallback -and -not $ForceUserLogonFallback) {
        $serviceOk = Try-OfficialService -Exe $exe -Token $token
    }
    if (-not $serviceOk) {
        if ($ForceUserLogonFallback) {
            $fallbackMode = Install-UserLogonFallback -Exe $exe -Token $token
        } else {
            try {
                $fallbackMode = Install-TaskFallback -Exe $exe -Token $token
            }
            catch {
                Write-Warning "SYSTEM 计划任务启动失败：$($_.Exception.Message)"
                $fallbackMode = Install-UserLogonFallback -Exe $exe -Token $token
            }
        }
    }

    Write-Step "安装完成"
    if ($serviceOk) {
        Write-Host "启动方式: Windows 服务（自动）" -ForegroundColor Green
    } elseif ($fallbackMode -eq "Task") {
        Write-Host "启动方式: SYSTEM 开机计划任务" -ForegroundColor Yellow
    } else {
        Write-Host "启动方式: 当前用户注册表登录启动（不依赖 Windows 日志服务）" -ForegroundColor Yellow
    }
    Write-Host "请等待约 20 秒后在 Cloudflare 后台确认 Tunnel 状态。"
}
catch {
    Write-Error $_
    exit 1
}
finally {
    $token = $null
    [GC]::Collect()
}
