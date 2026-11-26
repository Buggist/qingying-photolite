# test-slideshow.ps1 —— 幻灯片模式的回归（布局 + 键盘）
#
# 跑法（在 photo-lite 目录下）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-slideshow.ps1
# 前置：bin\PhotoLite.exe 已构建；tests\images 里至少有两张图。
#
# 两段：
#   A. 离屏布局自检：--uitest 的 mode 3（幻灯片）必须 result=ok，
#      而且胶囊要整个落在窗口内（曾经卡在窗口下边缘、只露一半）。
#   B. 真窗口黑盒：投递 WM_KEYDOWN，用窗口标题里的文件名判断到底有没有翻页 / 有没有退出。

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$pass = 0
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("PASS  {0,-32} {1}" -f $name, $detail) }
    else     { $script:fail++; Write-Host ("FAIL  {0,-32} {1}" -f $name, $detail) -ForegroundColor Red }
}

$exe = Join-Path (Get-Location) 'bin\PhotoLite.exe'
if (-not (Test-Path $exe)) { throw "缺少 $exe" }
$out = (Resolve-Path 'tests\out').Path
$img = (Resolve-Path 'tests\images\big.jpg').Path

Add-Type -Namespace SS -Name U -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(System.IntPtr h, System.Text.StringBuilder s, int n);
'@
function Get-Title($h) {
    $sb = New-Object System.Text.StringBuilder 512
    [SS.U]::GetWindowTextW($h, $sb, 512) | Out-Null
    return $sb.ToString()
}
function Send-Key($h, [int]$vk) { [SS.U]::PostMessageW($h, 0x0100, [IntPtr]$vk, [IntPtr]0) | Out-Null }

# ---- A. 离屏布局 ---------------------------------------------------------
foreach ($mode in 0, 1, 3) {
    $png = Join-Path $out "ss-mode$mode.png"
    Remove-Item $png, "$png.txt" -Force -ErrorAction SilentlyContinue
    & $exe --uitest $img $png 1100 760 $mode 1.0 | Out-Null
    $txt = Get-Content "$png.txt" -Encoding Unicode
    $res = ($txt | Where-Object { $_ -match 'result=' }) -join ''
    $bad = ($txt | Where-Object { $_ -match 'FAIL' } | Measure-Object).Count
    $label = switch ($mode) { 0 { '窗口态' } 1 { '全屏态' } 3 { '幻灯片' } }
    Check "layout-$label" ($res -match 'result=ok' -and $bad -eq 0) "$res FAIL=$bad"
}
# 幻灯片档的关键几何：胶囊必须整个在窗口里
$txt3 = Get-Content (Join-Path $out 'ss-mode3.png.txt') -Encoding Unicode
$barLine = ($txt3 | Where-Object { $_ -match '^toolbar=' })
$bar = $barLine -replace '^toolbar=', '' -split ','
$barTop = [double]$bar[1]; $barBottom = [double]$bar[3]
Check 'slideshow-bar-inside' ($barTop -ge 0 -and $barBottom -le 760) "top=$barTop bottom=$barBottom"
Check 'slideshow-three-buttons' (($txt3 | Where-Object { $_ -match 'slideshow_three_buttons' }) -match 'ok')

# ---- B. 真窗口 -----------------------------------------------------------
Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$p = Start-Process $exe -ArgumentList @($img) -PassThru
Start-Sleep -Milliseconds 1800
$h = (Get-Process -Id $p.Id).MainWindowHandle
$t0 = Get-Title $h

Send-Key $h 0x20          # 空格 = 进入幻灯片
Start-Sleep -Milliseconds 800
$t1 = Get-Title $h
Check 'space-enters' ($t1 -eq $t0) "标题未变：$t1"

Start-Sleep -Seconds 5    # 自动放映（4 秒一张）应当已经翻页
$t2 = Get-Title $h
Check 'autoplay-advances' ($t2 -ne $t1) "5 秒后：$t2"

Send-Key $h 0x58          # 'X'：别的键不该退出放映
Start-Sleep -Seconds 5
$t3 = Get-Title $h
Check 'other-keys-keep-playing' ($t3 -ne $t2) "按 X 后再等 5 秒：$t3"

Send-Key $h 0x27          # → ：手动翻页，且不退出
Start-Sleep -Milliseconds 700
$t4 = Get-Title $h
Check 'arrow-advances-in-slideshow' ($t4 -ne $t3) "按 → 后：$t4"

Send-Key $h 0x20          # 空格 = 退出
Start-Sleep -Seconds 5
$t5 = Get-Title $h
Check 'space-exits' ($t5 -eq $t4) "再按空格并等 5 秒（不再自动翻页）：$t5"

$p | Stop-Process -Force
Remove-Item (Join-Path $out 'ss-mode0.png'), (Join-Path $out 'ss-mode0.png.txt'), `
            (Join-Path $out 'ss-mode1.png'), (Join-Path $out 'ss-mode1.png.txt'), `
            (Join-Path $out 'ss-mode3.png'), (Join-Path $out 'ss-mode3.png.txt') -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
