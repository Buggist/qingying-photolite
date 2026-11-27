# install-thumbnail.ps1 —— 安装 / 卸载 / 查看「WebP 资源管理器缩略图」插件
#
# 这个插件是**独立的 shell 扩展**，不是轻影的一部分：
#   WebpThumb.dll 被 explorer.exe 加载到自己进程里，负责把 .webp 解成缩略图位图。
#   轻影（PhotoLite.exe）完全不参与，也不需要它。
#
# 跑法（本目录下，需要管理员）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File install-thumbnail.ps1 -Action Status
#   powershell -NoProfile -ExecutionPolicy Bypass -File install-thumbnail.ps1 -Action Install
#   powershell -NoProfile -ExecutionPolicy Bypass -File install-thumbnail.ps1 -Action Uninstall
#
# 为什么写 HKLM 而不是 HKCU（实测结论，别改回去）：
#   同一个 DLL / 同一个 CLSID，注册在 HKCU\Software\Classes 下时，
#   IShellItemImageFactory::GetImage(SIIGBF_THUMBNAILONLY) 返回 0x80040154（REGDB_E_CLASSNOTREG），
#   但同一进程里 CoCreateInstance 直接调那个 CLSID 却返回 S_OK —— 说明这条 shell codepath
#   不采信每用户注册。把完全相同的键搬到 HKLM\SOFTWARE\Classes 下，同一个测试立刻返回
#   S_OK + 正确的缩略图。所以：必须 HKLM（= 需要管理员），DLL 也跟着放到 Program Files。
#
# 装完怎么生效：新打开/刷新一个文件夹（F5）。不需要重启 explorer.exe。

param(
    [ValidateSet('Status', 'Install', 'Uninstall', 'ClearCache')]
    [string]$Action = 'Status',
    [switch]$Force,
    [string]$DllDir = (Join-Path $env:ProgramFiles 'WebpThumb')
)

$ErrorActionPreference = 'Stop'

# 与 WebpThumb.dll 里的 CLSID_WebpThumb 必须一致，改一处就要改另一处
$Clsid = '{8F2A6C4E-5B17-4E3D-9A21-7C4F0D5A9B63}'
$FriendlyName = 'WebP 缩略图（开源，独立插件）'
# IThumbnailProvider 的接口 GUID，也是它在 HKCR 里的 ShellEx 键名
$ThumbIID = '{E357FCCD-A995-4576-B01F-234630154E96}'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$sourceDll = Join-Path $here 'bin\WebpThumb.dll'
$installedDll = Join-Path $DllDir 'WebpThumb.dll'

$clsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$Clsid"
$inprocKey = Join-Path $clsidKey 'InprocServer32'
$extKey = "HKLM:\SOFTWARE\Classes\.webp\ShellEx\$ThumbIID"
# 早期实验留下的每用户注册：卸载时一并清掉，免得两套并存
$legacyClsidKey = "HKCU:\Software\Classes\CLSID\$Clsid"
$legacyExtKey = "HKCU:\Software\Classes\.webp\ShellEx\$ThumbIID"

function Get-ValueOrEmpty([string]$path, [string]$name) {
    if (-not (Test-Path $path)) { return '' }
    $v = (Get-ItemProperty -Path $path -Name $name -ErrorAction SilentlyContinue).$name
    if ($null -eq $v) { return '' }
    return [string]$v
}

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Show-Status {
    Write-Host '=== WebP 缩略图插件状态 ==='

    # 以注册表里实际指向的路径为准（升级时可能装成带哈希的文件名）
    $server = Get-ValueOrEmpty $inprocKey '(default)'
    if ($server) {
        $dllOk = Test-Path -LiteralPath $server
        Write-Host ("DLL 位置     : {0}{1}" -f $server, $(if ($dllOk) { '' } else { '  （文件不存在！）' }))
        if ($dllOk) {
            Write-Host ("DLL 大小     : {0} 字节" -f (Get-Item -LiteralPath $server).Length)
        }
    }
    else {
        $dllOk = $false
        Write-Host 'DLL 位置     : 未注册'
    }

    Write-Host ("COM 注册     : {0}" -f $(if ($server) { $Clsid } else { '未注册（HKLM）' }))

    $mine = Get-ValueOrEmpty $extKey '(default)'
    if (-not $mine) {
        Write-Host '.webp 缩略图: 未注册（资源管理器只会显示通用图标）'
    }
    elseif ($mine -eq $Clsid) {
        Write-Host ".webp 缩略图: 已指向本插件（$Clsid）"
    }
    else {
        Write-Host ".webp 缩略图: 被别的程序占用 —— $mine" -ForegroundColor Yellow
        Write-Host '                （安装会被拒绝，除非加 -Force 覆盖）' -ForegroundColor Yellow
    }

    if ((Test-Path $legacyClsidKey) -or (Test-Path $legacyExtKey)) {
        Write-Host '注意         : HKCU 里还有旧版残留（不影响功能），跑一次 Uninstall 会清掉' -ForegroundColor Yellow
    }

    if ($dllOk -and $mine -eq $Clsid -and $server) {
        Write-Host ''
        Write-Host '结论：已安装。资源管理器里应该能看到 .webp 缩略图（新开或刷新文件夹）。' -ForegroundColor Green
    }
    else {
        Write-Host ''
        Write-Host '结论：未生效。' -ForegroundColor Yellow
    }
}

function Install-Plugin {
    if (-not (Test-Admin)) {
        throw '需要管理员权限（注册在 HKLM）。请用管理员身份运行 PowerShell。'
    }
    if (-not (Test-Path $sourceDll)) {
        throw "缺少 $sourceDll（先在 photo-lite 目录跑 thumb\build.bat）"
    }

    # 不抢别人的注册：已经指向别的 CLSID 就停下来问
    $current = Get-ValueOrEmpty $extKey '(default)'
    if ($current -and $current -ne $Clsid -and -not $Force) {
        throw ".webp 的缩略图提供程序已经被占用（$current）。确认要替换请加 -Force。"
    }
    if ($current -and $current -ne $Clsid -and $Force) {
        Write-Host "注意：覆盖了原有的提供程序 $current" -ForegroundColor Yellow
    }

    New-Item -ItemType Directory -Force -Path $DllDir | Out-Null
    # 升级时旧的 DLL 往往正被 explorer 加载着（文件锁），原地覆盖会失败。
    # 这种情况装成带哈希的新文件名，注册指向新文件，旧文件留着下次清理。
    $target = $installedDll
    try {
        Copy-Item -LiteralPath $sourceDll -Destination $target -Force -ErrorAction Stop
    }
    catch {
        $hash = (Get-FileHash -LiteralPath $sourceDll -Algorithm SHA256).Hash.Substring(0, 8)
        $target = Join-Path $DllDir "WebpThumb-$hash.dll"
        Copy-Item -LiteralPath $sourceDll -Destination $target -Force -ErrorAction Stop
        Write-Host "原 DLL 正被资源管理器占用，这次装成 $target（旧文件稍后清理）" -ForegroundColor Yellow
    }
    Write-Host "已复制 DLL -> $target"

    New-Item -Path $inprocKey -Force | Out-Null
    Set-ItemProperty -Path $clsidKey -Name '(default)' -Value $FriendlyName
    Set-ItemProperty -Path $inprocKey -Name '(default)' -Value $target
    # 缩略图请求来自 explorer 的 STA 线程，必须声明 Apartment
    Set-ItemProperty -Path $inprocKey -Name 'ThreadingModel' -Value 'Apartment'

    New-Item -Path $extKey -Force | Out-Null
    Set-ItemProperty -Path $extKey -Name '(default)' -Value $Clsid

    # 清掉早期实验留下的每用户注册，避免两套并存
    if (Test-Path $legacyExtKey) { Remove-Item -Path $legacyExtKey -Force }
    if (Test-Path $legacyClsidKey) { Remove-Item -Path $legacyClsidKey -Recurse -Force }

    Write-Host '已注册到 HKLM\SOFTWARE\Classes（系统级）'
    Write-Host ''
    Write-Host '现在去资源管理器里打开一个有 .webp 的文件夹；已有的视图按 F5 刷新。' -ForegroundColor Green
    Write-Host '不想要了就跑：-Action Uninstall'
}

function Uninstall-Plugin {
    if (-not (Test-Admin)) {
        throw '需要管理员权限（注册在 HKLM）。请用管理员身份运行 PowerShell。'
    }

    # 先记下注册表里指向的 DLL，键删掉之后就查不到了
    $serverDll = Get-ValueOrEmpty $inprocKey '(default)'

    $current = Get-ValueOrEmpty $extKey '(default)'
    if (Test-Path $extKey) {
        if ($current -eq $Clsid) {
            Remove-Item -Path $extKey -Force
            Write-Host '已移除 .webp 的 ShellEx 注册'
        }
        else {
            Write-Host ".webp 的 ShellEx 不指向本插件（$current），保持原样" -ForegroundColor Yellow
        }
    }

    if (Test-Path $clsidKey) {
        Remove-Item -Path $clsidKey -Recurse -Force
        Write-Host "已移除 COM 注册 $clsidKey"
    }

    # 旧版每用户注册
    if (Test-Path $legacyExtKey) { Remove-Item -Path $legacyExtKey -Force; Write-Host '已清理 HKCU 旧注册' }
    if (Test-Path $legacyClsidKey) { Remove-Item -Path $legacyClsidKey -Recurse -Force }

    # 删所有我们这个插件留下的 DLL（包括升级时留下的带哈希的旧文件）
    $victims = @()
    if ($serverDll) { $victims += $serverDll }
    if (Test-Path $DllDir) {
        $victims += @(Get-ChildItem -Path $DllDir -Filter 'WebpThumb*.dll' -ErrorAction SilentlyContinue |
                      ForEach-Object { $_.FullName })
    }
    foreach ($path in ($victims | Select-Object -Unique)) {
        if (-not (Test-Path -LiteralPath $path)) { continue }
        try {
            # 如果 explorer 还加载着这个 DLL，文件会被占用；提示一下就好
            Remove-Item -LiteralPath $path -Force -ErrorAction Stop
            Write-Host "已删除 $path"
        }
        catch {
            Write-Host "DLL 正被占用，删不掉：$path" -ForegroundColor Yellow
            Write-Host '（重启资源管理器后再跑一次 Uninstall 即可）' -ForegroundColor Yellow
        }
    }

    if ((Test-Path $DllDir) -and -not (Get-ChildItem $DllDir -Force)) {
        Remove-Item -Path $DllDir -Force
    }

    Write-Host ''
    Write-Host '已卸载。资源管理器会在下一次刷新时退回通用图标。' -ForegroundColor Green
}

function Clear-ThumbnailCache {
    if (-not (Test-Admin)) {
        throw '需要管理员权限（要结束并重启资源管理器）。请用管理员身份运行 PowerShell。'
    }

    # thumbcache_*.db 被 explorer 一直拷着，必须让它先退出才能删。
    # 删完再把 explorer 叫回来；万一没起来就再叫一次并给出提示。
    $cacheDir = Join-Path $env:LOCALAPPDATA 'Microsoft\Windows\Explorer'
    Write-Host '正在结束资源管理器...'
    Get-Process explorer -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 1200

    $deleted = 0
    $failed = 0
    if (Test-Path $cacheDir) {
        Get-ChildItem -Path $cacheDir -Filter 'thumbcache_*.db' -ErrorAction SilentlyContinue | ForEach-Object {
            try {
                Remove-Item -LiteralPath $_.FullName -Force -ErrorAction Stop
                $deleted++
            }
            catch { $failed++ }
        }
    }
    Write-Host ("已删除缩略图缓存 {0} 个文件{1}" -f $deleted, $(if ($failed) { "，$failed 个删不掉" } else { '' }))

    Write-Host '正在重启资源管理器...'
    Start-Process explorer.exe
    Start-Sleep -Milliseconds 1500
    if (-not (Get-Process explorer -ErrorAction SilentlyContinue)) {
        Start-Sleep -Milliseconds 1500
        Start-Process explorer.exe
        Write-Host '资源管理器第一次没起来，已经再启动一次；如果桌面还是空的，按 Ctrl+Shift+Esc 手动启动 explorer.exe' -ForegroundColor Yellow
    }

    Write-Host ''
    Write-Host '缓存已清空。第一次浏览文件夹会慢一点（要重建缓存），之后正常。' -ForegroundColor Green
    Write-Host '注意：这也清掉了别的格式的缩略图缓存 —— 它们会自己重建，不影响任何文件。' -ForegroundColor Yellow
}
switch ($Action) {
    'Status' { Show-Status }
    'Install' { Install-Plugin; Write-Host ''; Show-Status }
    'Uninstall' { Uninstall-Plugin; Write-Host ''; Show-Status }
    'ClearCache' { Clear-ThumbnailCache }
}
