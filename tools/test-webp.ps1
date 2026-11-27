# test-webp.ps1 —— WebP 的回归（静态解码 / 预乘 / 动画合成 / 真窗口会不会自己动）
#
# 跑法（在 photo-lite 目录下）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-webp.ps1
# 前置：bin\PhotoLite.exe 已构建。
#   素材：tests\fixtures\webp-static.webp、webp-anim.webp —— 随仓库入库，
#         出处和每个像素的期望值见 tools\make-webp-fixtures.py（改了预期就要重跑并同步改这里）。
#
# 为什么这几个格式值得单测：
#   1. Windows 自带的 WIC WebP 解码器在很多机器上只是空壳（本机 35KB，任何 webp 都报
#      0x88982F8B），所以轻影自带 libwebp —— 自带的东西必须自己验，不能靠系统兜底。
#   2. WebP 的 alpha 是"非预乘"的，交给 Direct2D 之前必须预乘。半透明像素的通道值
#      如果翻倍（没预乘）或变暗（预乘两次），肉眼在小图上不一定看得出来，所以这里断言到具体数值。
#   3. 动画的帧延时是逐帧从文件里读的（GetNext 的时间戳是"帧结束时刻"），
#      这一层最容易写成"写死 100ms"或"整体偏移一帧"，所以四个延时故意互不相同。
#
# 四段：
#   A. 静态 webp：不是动画 → 必须能当静态图打开；alpha 三种情况（不透明/全透明/半透明）逐点断言。
#   B. 动画 webp：帧数、画布、每帧延时、每帧五个采样点（四个角+中心）都要对。
#   C. 真窗口：跑 1.5 秒，用 photolite-test.log 里的帧序号与时间戳确认定时器真的在换帧。
#   D. 渲染层：--uitest 把静态 webp 走一遍真实的 Direct2D 上传路径，布局自检不能有 FAIL。

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$pass = 0
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("PASS  {0,-34} {1}" -f $name, $detail) }
    else     { $script:fail++; Write-Host ("FAIL  {0,-34} {1}" -f $name, $detail) -ForegroundColor Red }
}

$exe = Join-Path (Get-Location) 'bin\PhotoLite.exe'
if (-not (Test-Path $exe)) { throw "缺少 $exe" }
$out = (Resolve-Path 'tests\out').Path
$fixDir = (Resolve-Path 'tests\fixtures').Path

# --test-gif 是"把素材当动画/静态图打开并自检"的那套离屏运行时（GIF 与 WebP 共用）
function Run-ImageTest([string]$name) {
    $img = Join-Path $fixDir $name
    if (-not (Test-Path $img)) { throw "缺少素材 $img（跑 python tools\make-webp-fixtures.py 生成）" }
    $report = Join-Path $out ("webp-" + $name + ".txt")
    Remove-Item $report -Force -ErrorAction SilentlyContinue
    & $exe --test-gif $img $report | Out-Null
    if (-not (Test-Path $report)) { throw "自检没有产出报告：$report" }
    # 拼成一个多行字符串：PowerShell 里数组 -match 得到的是"匹配到的元素"，不是布尔值
    return ((Get-Content $report -Encoding Unicode) -join "`n")
}

function Sample([string]$text, [int]$frame, [int]$x, [int]$y) {
    $m = [regex]::Match($text, '(?m)^sample=' + $frame + ';' + $x + ',' + $y + '=(.*)$')
    if (-not $m.Success) { return 'missing' }
    return $m.Groups[1].Value
}

function StaticSample([string]$text, [int]$x, [int]$y) {
    $m = [regex]::Match($text, '(?m)^sample=static;' + $x + ',' + $y + '=(.*)$')
    if (-not $m.Success) { return 'missing' }
    return $m.Groups[1].Value
}

function LineOf([string]$text, [string]$prefix) {
    $m = [regex]::Match($text, '(?m)^' + $prefix + '.*$')
    if ($m.Success) { return $m.Value }
    return ''
}

# ---- A. 静态 webp --------------------------------------------------------

# 64x48：左半不透明红 (220,40,40)，右上整块 alpha=0，右下半透明绿 (40,180,60,128)
$t = Run-ImageTest 'webp-static.webp'
Check 'static-not-animated'     ($t -match 'animated=0') ''
Check 'static-size'             ($t -match 'static=64x48') (LineOf $t 'static=')
Check 'static-opens'            ($t -match 'check=ok\s+static_fallback_loads') ''
Check 'static-samples-readable' ($t -match 'check=ok\s+static_samples_readable') ''
Check 'static-opaque-red'       ((StaticSample $t 0 0) -eq '220,40,40,255' -and (StaticSample $t 0 47) -eq '220,40,40,255') (StaticSample $t 0 0)
# alpha=0 的区域必须整块归零，不能留着底下的颜色（预乘后 0,0,0,0）
Check 'static-fully-transparent' ((StaticSample $t 63 0) -eq '0,0,0,0') (StaticSample $t 63 0)
# alpha=128 的半透明绿：预乘后必须是 (40*128/255, 180*128/255, 60*128/255) = (20,90,30)，
# 如果看到 40,180,60 就是没预乘；如果看到更暗的就是预乘了两次。
$semiOk = ((StaticSample $t 32 24) -eq '20,90,30,128') -and ((StaticSample $t 63 47) -eq '20,90,30,128')
Check 'static-premultiplied'    $semiOk ((StaticSample $t 32 24) + ' / ' + (StaticSample $t 63 47))
Check 'static-result'           ($t -match 'result=ok') ''

# ---- B. 动画 webp --------------------------------------------------------

# 32x24，4 帧整屏纯色（红/绿/蓝/白），延时 250/100/300/150 毫秒
$t = Run-ImageTest 'webp-anim.webp'
Check 'anim-detected'           ($t -match 'animated=1') ''
Check 'anim-canvas'             ($t -match 'canvas=32x24') (LineOf $t 'canvas=')
Check 'anim-frames'             ($t -match 'frames=4') ''
# 延时逐帧读：四个值互不相同，且末帧不复用上一帧
$delaysOk = ($t -match 'frame0=.*delay=250') -and ($t -match 'frame1=.*delay=100') -and
            ($t -match 'frame2=.*delay=300') -and ($t -match 'frame3=.*delay=150')
Check 'anim-delays-from-file'   $delaysOk ((LineOf $t 'frame0=') + ' | ' + (LineOf $t 'frame3='))

# 每帧查四个角 + 中心：libwebp 编码器会自己做帧间优化（生成子矩形帧 / no-blend），
# 只要合成错了，未覆盖到的角落立刻会露出上一帧的颜色。
$expect = @{ 0 = '220,40,40,255'; 1 = '40,180,60,255'; 2 = '40,80,220,255'; 3 = '245,245,245,255' }
$names = @{ 0 = 'red'; 1 = 'green'; 2 = 'blue'; 3 = 'white' }
$allOk = $true
$bad = ''
for ($f = 0; $f -lt 4; $f++) {
    foreach ($pt in @(@(0, 0), @(31, 0), @(16, 12), @(0, 23), @(31, 23))) {
        $got = Sample $t $f $pt[0] $pt[1]
        if ($got -ne $expect[$f]) { $allOk = $false; $bad += ("f{0}({1},{2})={3} " -f $f, $pt[0], $pt[1], $got) }
    }
}
Check 'anim-every-frame-solid'  $allOk ($(if ($allOk) { '4 帧 × 5 点全对' } else { $bad }))
Check 'anim-composites'         ($t -match 'check=ok\s+every_frame_composites') ''
Check 'anim-backward-replay'    ($t -match 'check=ok\s+backward_jump_replays') ''
Check 'anim-direct-jump'        ($t -match 'check=ok\s+direct_jump_matches_sequential') ''
Check 'anim-renderer-upload'    ($t -match 'check=ok\s+renderer_shows_composited_frame') ''
Check 'anim-result'             ($t -match 'result=ok') ''

# ---- C. 真窗口：定时器真的在按帧延时换帧 ---------------------------------

Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$log = Join-Path (Get-Location) 'bin\photolite-test.log'
Remove-Item $log -Force -ErrorAction SilentlyContinue
$p = Start-Process $exe -ArgumentList @('--verbose', (Join-Path $fixDir 'webp-anim.webp')) -PassThru
Start-Sleep -Milliseconds 1500
$p | Stop-Process -Force
Start-Sleep -Milliseconds 300

$lines = @()
if (Test-Path $log) {
    $lines = @(Get-Content $log -Encoding UTF8 | Where-Object { $_ -match '^anim: frame=' })
}
Check 'live-timer-fires'        ($lines.Count -ge 4) ("换帧日志 " + $lines.Count + " 行")

$frames = @()
$elapsed = @()
foreach ($l in $lines) {
    if ($l -match 'frame=(\d+)/') { $frames += [int]$Matches[1] }
    if ($l -match 'elapsed=(\d+)') { $elapsed += [int]$Matches[1] }
}
# 首帧延时 250ms。日志里的 elapsed 从动画启动时刻算，而定时器按 15.6ms 的节拍走，
# 实测首个换帧会落在 234ms 左右（早十几毫秒），所以这里留 30ms 的提前量。
Check 'live-first-delay-respected' ($elapsed.Count -ge 1 -and $elapsed[0] -ge 220) ("首个换帧 elapsed=" + $(if ($elapsed.Count -gt 0) { $elapsed[0] } else { 'n/a' }))
# 最短的一帧是 100ms；日志时刻本身有几十毫秒抖动，所以留到 90ms 才算
$gapsOk = $true
for ($i = 1; $i -lt $elapsed.Count; $i++) {
    if (($elapsed[$i] - $elapsed[$i - 1]) -lt 90) { $gapsOk = $false }
}
Check 'live-gaps-respect-delay' $gapsOk ($elapsed -join ',')
$distinct = @($frames | Select-Object -Unique)
$tooBig = @($frames | Where-Object { $_ -gt 3 })
Check 'live-frames-cycle'       ($distinct.Count -ge 2 -and $tooBig.Count -eq 0) ($frames -join ',')

# ---- D. 渲染层：静态 webp 走一遍真实的 Direct2D 上传 ---------------------

$png = Join-Path $out 'webp-uitest.png'
Remove-Item $png, "$png.txt" -Force -ErrorAction SilentlyContinue
& $exe --uitest (Join-Path $fixDir 'webp-static.webp') $png 800 600 0 1.0 | Out-Null
$txt = @()
if (Test-Path "$png.txt") { $txt = Get-Content "$png.txt" -Encoding Unicode }
$res = ($txt | Where-Object { $_ -match 'result=' }) -join ''
$badCount = ($txt | Where-Object { $_ -match 'FAIL' } | Measure-Object).Count
Check 'uitest-static-webp'      ($res -match 'result=ok' -and $badCount -eq 0) "$res FAIL=$badCount"

# ---- 收尾 ----------------------------------------------------------------
Get-ChildItem $out -Filter 'webp-*.txt' | Remove-Item -Force -ErrorAction SilentlyContinue
Remove-Item $png -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
