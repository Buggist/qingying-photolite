# set-default-apps.ps1 —— 把图片格式的默认打开程序指向「轻影」
#
# 跑法（在 photo-lite 目录下，管理员权限）：
#   ... -Action Status     看看每个格式现在双击会开什么
#   ... -Action Register   把轻影登记成图片处理器（不改任何默认值）
#   ... -Action Settings   打开 Windows 的「默认应用」页面（最后一步只能在这里点）
#   ... -Action Undo       撤掉本脚本加的所有注册项
#
# ============================================================================
# 为什么没有「一键全改」这个动作 —— 实测结论（2026-11-27，本机 Win10 1809）
#
# 默认打开方式存在 HKCU\...\Explorer\FileExts\<ext>\UserChoice，这个键：
#   1) 带保护 DACL：普通用户连 SET_VALUE / DELETE 都被拒（`reg delete` 直接"拒绝访问"）；
#   2) 里面只有 ProgId + Hash，Hash 与时间戳绑定，写错就被丢弃。
# 三条路都试过了：
#   a. 以 SYSTEM 身份删掉 UserChoice（DACL 允许 SYSTEM）→ 键确实没了，
#      但几秒内 Windows 就自己按"推荐应用"重新指派并写回一个合法哈希
#      （本机 .jpg/.jpeg/.jpe/.jfif/.png/.bmp/.dib/.gif 被指派成了「画图」PBrush）。
#   b. 以 SYSTEM 把原来的 ProgId+Hash 原样写回 → Hash 校验不过，立刻又被改回去。
#   c. 老 API IApplicationAssociationRegistration::SetAppAsDefaultAll（一次设全部）→
#      Win10 上 COM 类根本没注册，CoCreateInstance 返回 0x80040154 (REGDB_E_CLASSNOTREG)。
# 结论：Windows 10 只接受"它自己（设置界面）写出来的 UserChoice"，程序改不了，
# 这不是权限问题，是系统设计。所以本脚本只做它能做的两件事：
#   · 把轻影登记成**合法的图片处理器**（「默认应用」和「打开方式」里能看到它）；
#   · 对**没有竞争者**的格式（.webp/.ico/.heic/.heif 这类）直接用 HKCU 类默认值生效。
# 剩下有竞争者的（.jpg/.png/.gif/.bmp/…）必须在设置里点一次 —— 那是 Windows 唯一认的写法。
# ============================================================================

[CmdletBinding()]
param(
    [ValidateSet('Status', 'Register', 'Settings', 'Undo')]
    [string]$Action = 'Status',
    [string]$ExePath,
    [string[]]$Ext,
    [string]$BackupFile
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repo

$ProgId = 'PhotoLite.Image'
$AppName = '轻影'
$CapKey = 'Software\PhotoLite\Capabilities'
$BackupDir = Join-Path $env:LOCALAPPDATA '轻影'

# 轻影能打开的图片格式（.avif 不在里面：本机没有 AVIF 解码器，抢过来只会打不开）
$DefaultExts = @('.jpg', '.jpeg', '.jpe', '.jfif', '.png', '.bmp', '.dib', '.gif',
                 '.tif', '.tiff', '.ico', '.webp', '.heic', '.heif')

$Probe = Join-Path $repo 'tests\out\assocprobe.exe'

function Say($text, $color = 'Gray') { Write-Host $text -ForegroundColor $color }
function Head($text) { Write-Host ""; Write-Host "=== $text" -ForegroundColor Cyan }

function Resolve-Exe {
    if ($ExePath) { return (Resolve-Path $ExePath).Path }
    # 优先用 -ExePath 指定的；否则用本仓库的 bin\PhotoLite.exe；最后才找「安装位置」那个默认路径
if ($ExePath -and (Test-Path $ExePath)) {
    $installed = (Resolve-Path $ExePath).Path
} elseif (Test-Path (Join-Path $PSScriptRoot '..\bin\PhotoLite.exe')) {
    $installed = (Resolve-Path (Join-Path $PSScriptRoot '..\bin\PhotoLite.exe')).Path
} else {
    $installed = 'F:\#Standalone Software\轻影\PhotoLite.exe'
}
    if (Test-Path $installed) { return $installed }
    $local = Join-Path $repo 'bin\PhotoLite.exe'
    if (Test-Path $local) { return $local }
    throw "找不到 PhotoLite.exe（既没有 $installed，也没有 $local）"
}

function Get-UserChoice([string]$ext) {
    $cu = [Microsoft.Win32.Registry]::CurrentUser
    $k = $cu.OpenSubKey("Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$ext\UserChoice")
    if (-not $k) { return $null }
    $values = @{}
    foreach ($name in $k.GetValueNames()) { $values[$name] = [string]$k.GetValue($name) }
    $k.Close()
    if ($values.Count -eq 0) { return $null }
    return $values
}

function Get-ClassDefault([string]$ext) {
    $cu = [Microsoft.Win32.Registry]::CurrentUser
    $k = $cu.OpenSubKey("Software\Classes\$ext")
    if (-not $k) { return $null }
    $value = $k.GetValue('')
    $k.Close()
    return $value
}

function Save-Backup([string[]]$exts) {
    if (-not (Test-Path $BackupDir)) { New-Item -ItemType Directory -Force -Path $BackupDir | Out-Null }
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $file = Join-Path $BackupDir "assoc-backup-$stamp.json"
    $items = @()
    foreach ($e in $exts) {
        $items += [pscustomobject]@{
            ext            = $e
            userChoice     = Get-UserChoice $e
            userClassValue = Get-ClassDefault $e
            resolvedBefore = (& $Probe --query $e | Out-String).Trim()
        }
    }
    [pscustomobject]@{
        createdAt = (Get-Date).ToString('s')
        exePath   = $ExePath
        progId    = $ProgId
        exts      = $items
    } | ConvertTo-Json -Depth 8 | Set-Content -Path $file -Encoding UTF8
    return $file
}

function Install-Handler([string]$exe, [string[]]$exts) {
    $cu = [Microsoft.Win32.Registry]::CurrentUser

    $k = $cu.CreateSubKey("Software\Classes\$ProgId"); $k.SetValue('', '图片文件（轻影）'); $k.Close()
    $k = $cu.CreateSubKey("Software\Classes\$ProgId\DefaultIcon"); $k.SetValue('', "`"$exe`",0"); $k.Close()
    $k = $cu.CreateSubKey("Software\Classes\$ProgId\shell\open\command"); $k.SetValue('', "`"$exe`" `"%1`""); $k.Close()
    $k = $cu.CreateSubKey("Software\Classes\$ProgId\Application"); $k.SetValue('ApplicationName', $AppName); $k.Close()
    $sup = $cu.CreateSubKey("Software\Classes\$ProgId\Application\SupportedTypes")
    foreach ($e in $exts) { $sup.SetValue($e, '') }
    $sup.Close()

    # 「设置 → 默认应用」和「打开方式」靠这两处才能看到轻影
    $cap = $cu.CreateSubKey($CapKey)
    $cap.SetValue('ApplicationName', $AppName)
    $cap.SetValue('ApplicationDescription', '轻影 —— 轻快、开源、能自己加功能的图片查看器')
    $cap.SetValue('ApplicationIcon', "`"$exe`",0")
    $cap.Close()
    $fa = $cu.CreateSubKey("$CapKey\FileAssociations")
    foreach ($e in $exts) { $fa.SetValue($e, $ProgId) }
    $fa.Close()
    $k = $cu.CreateSubKey('Software\RegisteredApplications'); $k.SetValue($AppName, $CapKey); $k.Close()

    $app = $cu.CreateSubKey('Software\Classes\Applications\PhotoLite.exe')
    $app.SetValue('FriendlyAppName', $AppName)
    $app.Close()
    $st = $cu.CreateSubKey('Software\Classes\Applications\PhotoLite.exe\SupportedTypes')
    foreach ($e in $exts) { $st.SetValue($e, '') }
    $st.Close()
    $k = $cu.CreateSubKey('Software\Classes\Applications\PhotoLite.exe\shell\open\command')
    $k.SetValue('', "`"$exe`" `"%1`"")
    $k.Close()

    Say "已登记：ProgId=$ProgId、Capabilities=$CapKey、RegisteredApplications=$AppName（仅当前用户）"
}

# 对没有 UserChoice 的格式（.webp/.ico/.heic/.heif 这类），HKCU 类默认值就是最终答案；
# 对有 UserChoice 的，写进去也不会生效（UserChoice 优先），但无害，留着当回退。
function Point-ExtTo([string]$ext) {
    $cu = [Microsoft.Win32.Registry]::CurrentUser
    $k = $cu.CreateSubKey("Software\Classes\$ext"); $k.SetValue('', $ProgId); $k.Close()
    $ow = $cu.CreateSubKey("Software\Classes\$ext\OpenWithProgids")
    $ow.SetValue($ProgId, [byte[]]::new(0), [Microsoft.Win32.RegistryValueKind]::None)
    $ow.Close()
}

function Show-Table([string[]]$exts) {
    Head '每个格式双击会开什么（AssocQueryString，和双击走同一条路）'
    $rows = @()
    foreach ($e in $exts) {
        $text = (& $Probe --query $e | Out-String)
        $progid = ''; $app = ''
        if ($text -match 'progid=([^|]*)\|') { $progid = $Matches[1].Trim() }
        if ($text -match 'app=([^|]*)\|') { $app = $Matches[1].Trim() }
        $uc = Get-UserChoice $e
        $rows += [pscustomobject]@{
            格式       = $e
            程序       = $app
            ProgId     = $progid
            UserChoice = $(if ($uc) { $uc['ProgId'] } else { '(无)' })
        }
    }
    $rows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
}

# ---- 入口 ----------------------------------------------------------------

if (-not (Test-Path $Probe)) {
    throw "缺少 $Probe（编译方法见 tests\assocprobe.cpp 顶部注释）"
}
$ExePath = Resolve-Exe
if (-not $Ext) { $Ext = $DefaultExts }
$Ext = $Ext | ForEach-Object { if ($_ -notmatch '^\.') { ".$_" } else { $_ } } | Select-Object -Unique

Say "轻影：$ExePath"
Say "动作：$Action`n"

switch ($Action) {
    'Status' { Show-Table $Ext }

    'Register' {
        $backup = Save-Backup $Ext
        Install-Handler $ExePath $Ext
        foreach ($e in $Ext) { Point-ExtTo $e }
        Add-Type -Namespace PhotoLiteAssoc -Name Shell -MemberDefinition @'
[DllImport("shell32.dll")] public static extern void SHChangeNotify(int eventId, uint flags, System.IntPtr a, System.IntPtr b);
'@ -ErrorAction SilentlyContinue
        [PhotoLiteAssoc.Shell]::SHChangeNotify(0x08000000, 0x0000, [IntPtr]::Zero, [IntPtr]::Zero)
        Say "备份：$backup" 'Yellow'
        Show-Table $Ext
        Say @'
登记完成。现在去 Windows 里把它设成默认（这一步只能由系统自己写）：
  设置 → 应用 → 默认应用 → 先看「照片查看器」那一行能不能直接选到「轻影」（能的话一下设好全部）；
  没有就往下点「按文件类型指定默认应用」，把 .jpg/.png/.gif/... 逐个选成「轻影」。
'@ 'Green'
    }

    'Settings' {
        Say '正在打开 Windows 的「默认应用」页面…'
        Start-Process 'ms-settings:defaultapps'
    }

    'Undo' {
        if (-not $BackupFile) {
            $BackupFile = Get-ChildItem $BackupDir -Filter 'assoc-backup-*.json' -ErrorAction SilentlyContinue |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
        }
        if (-not $BackupFile -or -not (Test-Path $BackupFile)) { throw "找不到备份文件（$BackupDir\assoc-backup-*.json）" }
        Say "使用备份：$BackupFile" 'Yellow'
        $doc = Get-Content $BackupFile -Raw -Encoding UTF8 | ConvertFrom-Json
        $cu = [Microsoft.Win32.Registry]::CurrentUser

        foreach ($item in $doc.exts) {
            $e = $item.ext
            if ($item.userClassValue) {
                $k = $cu.CreateSubKey("Software\Classes\$e"); $k.SetValue('', $item.userClassValue); $k.Close()
            } else {
                $k = $cu.OpenSubKey("Software\Classes\$e", $true)
                if ($k) { $k.DeleteValue('', $false); $k.Close() }
            }
            $ow = $cu.OpenSubKey("Software\Classes\$e\OpenWithProgids", $true)
            if ($ow) { $ow.DeleteValue($ProgId, $false); $ow.Close() }
        }
        foreach ($sub in @('Software\Classes\PhotoLite.Image',
                           'Software\PhotoLite',
                           'Software\Classes\Applications\PhotoLite.exe')) {
            $cu.DeleteSubKeyTree($sub, $false)
        }
        $ra = $cu.OpenSubKey('Software\RegisteredApplications', $true)
        if ($ra) { $ra.DeleteValue($AppName, $false); $ra.Close() }
        Show-Table (@($doc.exts | ForEach-Object { $_.ext }))
        Say '已撤掉轻影的登记。注意：被删掉的 UserChoice 无法程序化还原（Windows 只认它自己写的哈希），' 'Yellow'
        Say '如果某个格式现在指向的不是你想要的，请到「默认应用」里点一次即可。' 'Yellow'
    }
}
