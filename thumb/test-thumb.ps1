# test-thumb.ps1 —— WebP 缩略图插件的回归（安装 / 生效 / 卸载 / 恢复）
#
# 跑法（photo-lite 目录下，需要管理员）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File thumb\test-thumb.ps1
#
# 思路：不看截图、不靠肉眼，直接问"资源管理器自己那条管线"要缩略图 ——
#   IShellItemImageFactory::GetImage(..., SIIGBF_THUMBNAILONLY) 就是 explorer 画缩略图时走的接口，
#   thumbprobe.exe 把它封装成可断言的文本输出：
#     thumbonly=ok w=.. h=.. tl=r,g,b,a mid=r,g,b,a   有提供程序并且解出来了
#     thumbonly=none / thumbonly_hr=0x....            没有提供程序（退回图标）
#
# 四段：
#   A. 卸载状态下基线：webp 拿不到缩略图（只能拿到图标），png 对照正常
#   B. 安装
#   C. 安装后：静态 / 动画 / 24MP 照片 / 带 alpha 四种 webp 的尺寸与像素都要对
#   D. 卸载后：又退回图标（确保卸载是真的干净）
#
# 每个断言都用**新拷贝的文件**（新目录 + 新文件名），避免命中 thumbcache 里的旧结果。

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$pass = 0
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("PASS  {0,-34} {1}" -f $name, $detail) }
    else     { $script:fail++; Write-Host ("FAIL  {0,-34} {1}" -f $name, $detail) -ForegroundColor Red }
}

$probe = Join-Path (Get-Location) 'thumb\bin\thumbprobe.exe'
$installer = Join-Path (Get-Location) 'thumb\install-thumbnail.ps1'
$dll = Join-Path (Get-Location) 'thumb\bin\WebpThumb.dll'
if (-not (Test-Path $probe)) { throw "缺少 $probe（先跑 thumb\build.bat）" }
if (-not (Test-Path $dll)) { throw "缺少 $dll（先跑 thumb\build.bat）" }

$fixtures = Join-Path (Get-Location) 'tests\fixtures'
$images = Join-Path (Get-Location) 'tests\images'
$outDir = Join-Path (Get-Location) 'tests\out'

# 每次测试都用新目录：缩略图是按路径缓存的，复用同名文件会命中旧结果
$work = Join-Path $env:TEMP ('thumbtest-' + [guid]::NewGuid().ToString('N').Substring(0, 10))
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Invoke-Probe([string]$file, [int]$size = 256) {
    $lines = & $probe $file $size 2>&1
    $text = ($lines | Out-String)
    $result = [ordered]@{ ok = $false; w = 0; h = 0; tl = ''; mid = ''; raw = $text }
    $m = [regex]::Match($text, 'thumbonly=ok w=(\d+) h=(\d+) tl=([\d,]+) mid=([\d,]+)')
    if ($m.Success) {
        $result.ok = $true
        $result.w = [int]$m.Groups[1].Value
        $result.h = [int]$m.Groups[2].Value
        $result.tl = $m.Groups[3].Value
        $result.mid = $m.Groups[4].Value
    }
    return $result
}

# 把素材复制成一个"没被缓存过"的文件
function New-Sample([string]$source, [string]$name) {
    $dest = Join-Path $work $name
    Copy-Item -LiteralPath $source -Destination $dest -Force
    return $dest
}

function Run-Installer([string]$action) {
    # 子进程的 stderr 在 $ErrorActionPreference='Stop' 下会被当成终止错误，
    # 这里把范围收紧成 Continue，并只认退出码（安装器自己会打印人话）
    $ErrorActionPreference = 'Continue'
    $log = Join-Path $env:TEMP "thumb-install-$action.log"
    & powershell -NoProfile -ExecutionPolicy Bypass -File $installer -Action $action *> $log
    return $LASTEXITCODE -eq 0
}

# ---- 记录初始状态，测试完要恢复 --------------------------------------------------

$wasInstalled = (Test-Path 'HKLM:\SOFTWARE\Classes\.webp\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}')
Write-Host ("初始状态：{0}" -f $(if ($wasInstalled) { '已安装' } else { '未安装' }))

try {
    # ---- A. 卸载状态下的基线 ---------------------------------------------------
    if ($wasInstalled) { Run-Installer 'Uninstall' | Out-Null }

    $base = New-Sample (Join-Path $fixtures 'webp-static.webp') 'baseline.webp'
    $r = Invoke-Probe $base 256
    Check 'baseline-webp-no-thumbnail' (-not $r.ok) '没有提供程序时拿不到缩略图'

    $png = New-Sample (Join-Path $images 'alpha.png') 'baseline.png'
    $r = Invoke-Probe $png 256
    Check 'baseline-png-works' ($r.ok -and $r.w -eq 256) ("系统自带提供程序仍工作 w=$($r.w) h=$($r.h)")

    # ---- B. 安装 ---------------------------------------------------------------
    Check 'install-succeeds' (Run-Installer 'Install') ''

    # ---- C. 安装后的四类素材 ---------------------------------------------------
    # 静态 64x48：左半不透明红、右下半透明绿（缩略图不做放大，所以原尺寸返回）
    $f = New-Sample (Join-Path $fixtures 'webp-static.webp') 'static.webp'
    $r = Invoke-Probe $f 256
    Check 'static-thumbnail-size' ($r.ok -and $r.w -eq 64 -and $r.h -eq 48) ("w=$($r.w) h=$($r.h)")
    Check 'static-thumbnail-pixels' ($r.tl -eq '220,40,40,255' -and $r.mid -eq '40,180,60,128') ("tl=$($r.tl) mid=$($r.mid)")

    # 动态 webp：缩略图取第一帧（红），不是空图
    $f = New-Sample (Join-Path $fixtures 'webp-anim.webp') 'anim.webp'
    $r = Invoke-Probe $f 256
    Check 'anim-thumbnail-first-frame' ($r.ok -and $r.w -eq 32 -and $r.tl -eq '220,40,40,255') ("w=$($r.w) tl=$($r.tl)")

    # 24MP 真照片：必须缩小到请求尺寸以内，且比例不变（6000x4000 → 256x170）
    $photoSrc = Join-Path $outDir 'real-photo.webp'
    if (Test-Path $photoSrc) {
        $f = New-Sample $photoSrc 'photo.webp'
        $r = Invoke-Probe $f 256
        $aspectOk = ($r.ok -and $r.w -eq 256 -and [math]::Abs($r.h - 170) -le 2)
        Check 'photo-thumbnail-downscaled' $aspectOk ("w=$($r.w) h=$($r.h)（期望 256x170 左右）")
    }
    else {
        Check 'photo-thumbnail-downscaled' $false "缺少 $photoSrc（跑 --test-gif 生成或用 ffmpeg 造一张）"
    }

    # 有损 + alpha：中心的 alpha 必须原样保留（128），别被填成 255
    $lossy = Join-Path $outDir 'lossy-alpha.webp'
    if (Test-Path $lossy) {
        $f = New-Sample $lossy 'lossy-alpha.webp'
        $r = Invoke-Probe $f 256
        $alphaKept = $r.ok -and ($r.mid -match ',128$')
        Check 'lossy-alpha-kept' $alphaKept ("mid=$($r.mid)")
    }
    else {
        Check 'lossy-alpha-kept' $false "缺少 $lossy"
    }

    # 注册表指向的是我们，且 DLL 在 Program Files
    $serverDll = (Get-ItemProperty 'HKLM:\SOFTWARE\Classes\CLSID\{8F2A6C4E-5B17-4E3D-9A21-7C4F0D5A9B63}\InprocServer32' -Name '(default)').'(default)'
    Check 'registered-dll-exists' (Test-Path $serverDll) $serverDll

    # ---- D. 卸载后恢复原状 -----------------------------------------------------
    Check 'uninstall-succeeds' (Run-Installer 'Uninstall') ''
    $f = New-Sample (Join-Path $fixtures 'webp-static.webp') 'after-uninstall.webp'
    $r = Invoke-Probe $f 256
    Check 'after-uninstall-no-thumbnail' (-not $r.ok) '卸载后又退回图标'
}
finally {
    # 恢复初始状态：本来装着的就装回去
    if ($wasInstalled) { Run-Installer 'Install' | Out-Null }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}

Write-Host ''
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
