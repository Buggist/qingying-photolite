# test-gif.ps1 —— GIF 动画的回归（合成结果对不对 + 真窗口会不会自己动）
#
# 跑法（在 photo-lite 目录下）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-gif.ps1
# 前置：bin\PhotoLite.exe 已构建。
#   素材：tests\fixtures\anim-*.gif —— 手工构造、随仓库入库（出处见 tools\make-gif-fixtures.py）；
#   另外用一个现成的真实文件 tests\images\flat.gif（单帧 640x480，由 tools\make-test-images.ps1 生成）。
#
# 两段：
#   A. 离屏自检（--test-gif）：逐帧合成结果按采样点逐一断言。
#      素材是手工构造的，期望颜色写在 tools\make-gif-fixtures.py 的注释里。
#      重点是最容易做错的三件事：子矩形帧贴哪儿、disposal 该清什么、透明像素要不要盖住底下。
#   B. 真窗口：拿三帧 ×300ms 的 anim-slow.gif 跑一会儿，用 photolite-test.log 里的
#      帧序号与时间戳确认"定时器真的在按帧延时换帧"，而不是只画了第一帧就不管了。

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$pass = 0
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("PASS  {0,-36} {1}" -f $name, $detail) }
    else     { $script:fail++; Write-Host ("FAIL  {0,-36} {1}" -f $name, $detail) -ForegroundColor Red }
}

$exe = Join-Path (Get-Location) 'bin\PhotoLite.exe'
if (-not (Test-Path $exe)) { throw "缺少 $exe" }
$out = (Resolve-Path 'tests\out').Path
$fixDir = (Resolve-Path 'tests\fixtures').Path
$imgDir = (Resolve-Path 'tests\images').Path

# 动画素材来自 tests\fixtures（随仓库入库）；其余真实图片来自 tests\images（生成的）
function Run-GifTest([string]$name) {
    $gif = Join-Path $fixDir $name
    if (-not (Test-Path $gif)) { $gif = Join-Path $imgDir $name }
    if (-not (Test-Path $gif)) { throw "缺少素材 $gif（跑 python tools\make-gif-fixtures.py 生成）" }
    $report = Join-Path $out ("gif-" + $name + ".txt")
    Remove-Item $report -Force -ErrorAction SilentlyContinue
    & $exe --test-gif $gif $report | Out-Null
    if (-not (Test-Path $report)) { throw "自检没有产出报告：$report" }
    # 拼成一个多行字符串：PowerShell 里数组 -match 得到的是"匹配到的元素"，不是布尔值
    return ((Get-Content $report -Encoding Unicode) -join "`n")
}

# 取某个采样点：报告里的行是 sample=<帧>;<x>,<y>=r,g,b,a
function Sample([string]$text, [int]$frame, [int]$x, [int]$y) {
    $m = [regex]::Match($text, '(?m)^sample=' + $frame + ';' + $x + ',' + $y + '=(.*)$')
    if (-not $m.Success) { return 'missing' }
    return $m.Groups[1].Value
}

# 取报告里某一类行，失败时当作可见证据打出来
function LineOf([string]$text, [string]$prefix) {
    $m = [regex]::Match($text, '(?m)^' + $prefix + '.*$')
    if ($m.Success) { return $m.Value }
    return ''
}

# ---- A. 离屏自检 ---------------------------------------------------------

# 子矩形 + disposal=2：第 2 帧只画左上 16x16，画完要"恢复背景"（清成透明）
$t = Run-GifTest 'anim-partial.gif'
Check 'partial-animated'          ($t -match 'animated=1') ''
Check 'partial-frames'            ($t -match 'frames=3') ''
Check 'partial-subrect-rect'      ($t -match 'frame1=rect=0,0,16,16') (LineOf $t 'frame1=')
Check 'partial-frame0-all-red'    ((Sample $t 0 0 0) -eq '220,40,40,255' -and (Sample $t 0 31 31) -eq '220,40,40,255') (Sample $t 0 0 0)
Check 'partial-frame1-patched'    ((Sample $t 1 0 0) -eq '40,180,60,255') (Sample $t 1 0 0)
Check 'partial-frame1-rest-kept'  ((Sample $t 1 31 0) -eq '220,40,40,255') (Sample $t 1 31 0)
Check 'partial-disposal-clears'   ((Sample $t 2 0 0) -eq '0,0,0,0') (Sample $t 2 0 0)
Check 'partial-frame2-offset-ok'  ((Sample $t 2 16 16) -eq '40,80,220,255' -and (Sample $t 2 31 31) -eq '40,80,220,255') (Sample $t 2 31 31)
Check 'partial-result'            ($t -match 'result=ok') ''

# 透明索引：棋盘格里的白格必须露出第 1 帧的红，而不是被白色糊掉
$t = Run-GifTest 'anim-transparent.gif'
Check 'transparent-opaque-block'  ((Sample $t 1 0 0) -eq '40,80,220,255') (Sample $t 1 0 0)
Check 'transparent-hole-transparent' ((Sample $t 1 31 0) -eq '220,40,40,255' -and (Sample $t 1 0 31) -eq '220,40,40,255') ((Sample $t 1 31 0) + ' / ' + (Sample $t 1 0 31))
Check 'transparent-second-block'  ((Sample $t 1 16 16) -eq '40,80,220,255') (Sample $t 1 16 16)
Check 'transparent-result'        ($t -match 'result=ok') ''

# 帧延时：25 厘秒=250ms、10=100ms、3=30ms、0 属于"尽快"要当 100ms
$t = Run-GifTest 'anim-full.gif'
Check 'full-frames'               ($t -match 'frames=4') ''
Check 'full-delay-250ms'          ($t -match 'frame0=.*delay=250') (LineOf $t 'frame0=')
Check 'full-delay-100ms'          ($t -match 'frame1=.*delay=100') (LineOf $t 'frame1=')
Check 'full-delay-30ms'           ($t -match 'frame2=.*delay=30') (LineOf $t 'frame2=')
Check 'full-delay-0-bumped'       ($t -match 'frame3=.*delay=100') (LineOf $t 'frame3=')
Check 'full-result'               ($t -match 'result=ok') ''

# 单帧 GIF：不能当动画，必须还能按静态图打开
$t = Run-GifTest 'anim-single.gif'
Check 'single-not-animated'       ($t -match 'animated=0') ''
Check 'single-static-fallback'    ($t -match 'check=ok\s+static_fallback_loads') ''
Check 'single-result'             ($t -match 'result=ok') ''

# 现成的真实文件（640x480 单帧 GIF）：不是动画的 .gif 照样能看
$t = Run-GifTest 'flat.gif'
Check 'flat-gif-static'           ($t -match 'animated=0' -and $t -match 'result=ok') ''

# ---- B. 真窗口 -----------------------------------------------------------

Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$log = Join-Path (Get-Location) 'bin\photolite-test.log'
Remove-Item $log -Force -ErrorAction SilentlyContinue
$p = Start-Process $exe -ArgumentList @('--verbose', (Join-Path $fixDir 'anim-slow.gif')) -PassThru
Start-Sleep -Milliseconds 1500
$p | Stop-Process -Force
Start-Sleep -Milliseconds 300

$lines = @()
if (Test-Path $log) {
    $lines = @(Get-Content $log -Encoding UTF8 | Where-Object { $_ -match '^anim: frame=' })
}
Check 'live-timer-fires' ($lines.Count -ge 3) ("换帧日志 " + $lines.Count + " 行")

$frames = @()
$elapsed = @()
foreach ($l in $lines) {
    if ($l -match 'frame=(\d+)/') { $frames += [int]$Matches[1] }
    if ($l -match 'elapsed=(\d+)') { $elapsed += [int]$Matches[1] }
}
$firstElapsed = if ($elapsed.Count -gt 0) { $elapsed[0] } else { 'n/a' }
Check 'live-first-delay-respected' ($elapsed.Count -ge 1 -and $elapsed[0] -ge 250) ("首个换帧 elapsed=" + $firstElapsed)
$gapsOk = $true
for ($i = 1; $i -lt $elapsed.Count; $i++) {
    if (($elapsed[$i] - $elapsed[$i - 1]) -lt 250) { $gapsOk = $false }
}
Check 'live-gaps-respect-delay' $gapsOk ($elapsed -join ',')
$distinct = @($frames | Select-Object -Unique)
$tooBig = @($frames | Where-Object { $_ -gt 2 })
Check 'live-frames-cycle' ($distinct.Count -ge 2 -and $tooBig.Count -eq 0) ($frames -join ',')

Remove-Item (Join-Path $out 'gif-anim-partial.gif.txt'), (Join-Path $out 'gif-anim-transparent.gif.txt'), `
            (Join-Path $out 'gif-anim-full.gif.txt'), (Join-Path $out 'gif-anim-single.gif.txt'), `
            (Join-Path $out 'gif-anim-slow.gif.txt'), (Join-Path $out 'gif-flat.gif.txt') -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
