# test-save.ps1 —— 「保存 / 另存为 / 粘贴 / 复制」的回归
#
# 跑法（在 photo-lite 目录下）：
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-save.ps1
# 前置：bin\PhotoLite.exe、tests\out\savecheck.exe、tests\out\menucmd.exe 已经编好
#   （savecheck: g++ -std=c++17 -O2 -municode tests\savecheck.cpp src\pixels.cpp -o tests\out\savecheck.exe -mconsole -static -lwindowscodecs -lole32 -luuid
#    menucmd  : g++ -std=c++17 -O1 -municode tests\menucmd.cpp -o tests\out\menucmd.exe -mconsole -static -luser32）
#
# 会短暂启动轻影窗口（不占前台太久），并在 tests\out 下生成临时图片。

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))

$pass = 0
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Host ("PASS  {0,-30} {1}" -f $name, $detail) }
    else     { $script:fail++; Write-Host ("FAIL  {0,-30} {1}" -f $name, $detail) -ForegroundColor Red }
}

$out = (Resolve-Path 'tests\out').Path
$exe = Join-Path (Get-Location) 'bin\PhotoLite.exe'
$menucmd = Join-Path $out 'menucmd.exe'
foreach ($need in @($exe, $menucmd, (Join-Path $out 'savecheck.exe'))) {
    if (-not (Test-Path $need)) { throw "缺少 $need" }
}

# ---- 0. 像素/EXIF 层的自检（不开窗口）------------------------------------
$raw = & (Join-Path $out 'savecheck.exe') 2>&1 | Out-String
Check 'savecheck' ($raw -match 'RESULT=ok') (($raw -split "`n" | Where-Object { $_ -match 'RESULT=' }) -join '')

# ---- 1. 抓手图：64x32，四色块，无 EXIF -----------------------------------
Add-Type -AssemblyName System.Drawing
$src = Join-Path $out 'tsrc.png'
$bmp = New-Object System.Drawing.Bitmap(64, 32)
for ($y = 0; $y -lt 32; $y++) {
    for ($x = 0; $x -lt 64; $x++) {
        $right = $x -ge 32; $bottom = $y -ge 16
        $c = [System.Drawing.Color]::FromArgb(255, 255, 255)
        if (-not $right -and -not $bottom) { $c = [System.Drawing.Color]::FromArgb(255, 0, 0) }
        elseif ($right -and -not $bottom)  { $c = [System.Drawing.Color]::FromArgb(0, 255, 0) }
        elseif (-not $right -and $bottom)  { $c = [System.Drawing.Color]::FromArgb(0, 0, 255) }
        $bmp.SetPixel($x, $y, $c)
    }
}
$bmp.Save($src, [System.Drawing.Imaging.ImageFormat]::Png)
$jpg = Join-Path $out 'tsrc.jpg'
$bmp.Save($jpg, [System.Drawing.Imaging.ImageFormat]::Jpeg)
$bmp.Dispose()

function Get-Pixel([string]$path, [int]$x, [int]$y) {
    $i = [System.Drawing.Image]::FromFile($path)
    $b = New-Object System.Drawing.Bitmap($i)
    $c = $b.GetPixel($x, $y)
    $i.Dispose(); $b.Dispose()
    return $c
}

# ---- 2. JPEG：转一次 + 保存 应当"零重编码"（只插入 EXIF 方向段）---------
Copy-Item $jpg (Join-Path $out 'tjpg.jpg') -Force
$before = [System.IO.File]::ReadAllBytes((Join-Path $out 'tjpg.jpg'))
& $menucmd $exe (Join-Path $out 'tjpg.jpg') '40016,40018' 4000 *> $null
Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$after = [System.IO.File]::ReadAllBytes((Join-Path $out 'tjpg.jpg'))
$grew = $after.Length - $before.Length
$samePixels = $false
if ($grew -eq 36) {
    $samePixels = $true
    for ($i = 2; $i -lt $before.Length; $i++) {
        if ($before[$i] -ne $after[$i + 36]) { $samePixels = $false; break }
    }
}
Check 'jpg-lossless-exif' ($grew -eq 36 -and $samePixels) "文件 +$grew 字节，像素未变=$samePixels"

# ---- 3. PNG：没有 EXIF，保存要把像素转过来 --------------------------------
Copy-Item $src (Join-Path $out 'tpng.png') -Force
& $menucmd $exe (Join-Path $out 'tpng.png') '40016,40018' 4000 *> $null
Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$pi = [System.Drawing.Image]::FromFile((Join-Path $out 'tpng.png'))
$dims = "$($pi.Width)x$($pi.Height)"
$pi.Dispose()
$tl = Get-Pixel (Join-Path $out 'tpng.png') 0 0
Check 'png-bake' ($dims -eq '32x64' -and $tl.G -gt 200 -and $tl.R -lt 60) "尺寸=$dims 左上=($($tl.R),$($tl.G),$($tl.B))"

# ---- 4. 粘贴：剪贴板里放一张位图，Ctrl+V 应当显示"剪贴板图片" ------------
Add-Type -AssemblyName System.Windows.Forms
$im = [System.Drawing.Image]::FromFile($src)
[System.Windows.Forms.Clipboard]::SetImage($im)
$im.Dispose()
$txt = & $menucmd $exe $src '40020' 4000 2>&1 | Out-String
Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
Check 'paste-bitmap' ($txt -match 'title-cp:\s*526A 8D34 677F 56FE 7247') (($txt -split "`n" | Where-Object { $_ -match 'final title' }) -join '')

# ---- 5. 复制：要按当前朝向复制 ------------------------------------------
[System.Windows.Forms.Clipboard]::Clear()
$p = Start-Process $exe -ArgumentList @($src) -PassThru
Start-Sleep -Milliseconds 1500
Add-Type -Namespace TS -Name U -MemberDefinition '[DllImport("user32.dll")] public static extern System.IntPtr PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);'
$main = (Get-Process -Id $p.Id).MainWindowHandle
[TS.U]::PostMessageW($main, 0x0111, [IntPtr]40015, [IntPtr]0) | Out-Null   # 顺时针 90
Start-Sleep -Milliseconds 400
[TS.U]::PostMessageW($main, 0x0111, [IntPtr]40002, [IntPtr]0) | Out-Null   # 复制
Start-Sleep -Milliseconds 1200
$p | Stop-Process -Force
$copied = $null
if ([System.Windows.Forms.Clipboard]::ContainsImage()) { $copied = [System.Windows.Forms.Clipboard]::GetImage() }
$copyDims = if ($copied) { "$($copied.Width)x$($copied.Height)" } else { 'none' }
$copyTr = $null
if ($copied) { $cb = New-Object System.Drawing.Bitmap($copied); $copyTr = $cb.GetPixel($copied.Width - 1, 0); $cb.Dispose(); $copied.Dispose() }
Check 'copy-rotated' ($copyDims -eq '32x64' -and $copyTr -and $copyTr.R -gt 200 -and $copyTr.B -lt 60) "尺寸=$copyDims 右上=($($copyTr.R),$($copyTr.G),$($copyTr.B))"

# ---- 6. 没转过就按保存：什么都不该发生（文件一个字节都不动）--------------
Copy-Item $jpg (Join-Path $out 'tnoop.jpg') -Force
$noopBefore = [System.IO.File]::ReadAllBytes((Join-Path $out 'tnoop.jpg'))
& $menucmd $exe (Join-Path $out 'tnoop.jpg') '40018' 2500 *> $null
Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
$noopAfter = [System.IO.File]::ReadAllBytes((Join-Path $out 'tnoop.jpg'))
Check 'save-noop' ($noopBefore.Length -eq $noopAfter.Length -and [System.Linq.Enumerable]::SequenceEqual($noopBefore, $noopAfter)) "尺寸 $($noopBefore.Length) -> $($noopAfter.Length)"
Remove-Item (Join-Path $out 'tnoop.jpg') -Force -ErrorAction SilentlyContinue
# ---- 清理 ---------------------------------------------------------------
Remove-Item (Join-Path $out 'tsrc.png'), (Join-Path $out 'tsrc.jpg'), (Join-Path $out 'tjpg.jpg'), (Join-Path $out 'tpng.png') -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
