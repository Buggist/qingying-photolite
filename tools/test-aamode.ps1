# Anti-aliasing three-mode verification (auto / smooth / off).
# For each mode+zoom: write PhotoLite.ini, launch, press '1' (actual size), wheel up N notches,
# screenshot the window, then count "gray" pixels along the vertical edge of the test image.
#   nearest neighbour -> edge is a hard 0/255 step -> 0 gray pixels
#   linear            -> edge has intermediate ramps  -> many gray pixels
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class AaW {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left, top, right, bottom; }
}
"@

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'bin\PhotoLite.exe'
$ini = Join-Path $root 'bin\PhotoLite.ini'
$tmp = Join-Path $env:TEMP 'photolite-aatest'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

# test image: left half pure white, right half pure black -> one hard vertical edge
function New-EdgeImage([string]$path, [int]$w, [int]$h) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.Clear([System.Drawing.Color]::White)
    $black = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::Black)
    $g.FillRectangle($black, [int]($w / 2), 0, [int]($w / 2), $h)
    $g.Dispose(); $black.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}

$imgPath = Join-Path $tmp 'edge.png'
New-EdgeImage $imgPath 400 300
# big image for the "below 100%" side: at fit scale classic mode must still be smooth
$bigPath = Join-Path $tmp 'edge-big.png'
New-EdgeImage $bigPath 3600 2400

# 1px checkerboard: the robust probe for the *shrink* side.
# bilinear averages the 2x2 neighbourhood -> almost uniform mid grey;
# nearest neighbour keeps pure black/white noise.
$checkerPath = Join-Path $tmp 'checker.png'
$small = New-Object System.Drawing.Bitmap(2, 2)
$small.SetPixel(0, 0, [System.Drawing.Color]::Black)
$small.SetPixel(1, 0, [System.Drawing.Color]::White)
$small.SetPixel(0, 1, [System.Drawing.Color]::White)
$small.SetPixel(1, 1, [System.Drawing.Color]::Black)
$bmp = New-Object System.Drawing.Bitmap(3000, 2400)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::None
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
$tex = New-Object System.Drawing.TextureBrush($small, [System.Drawing.Drawing2D.WrapMode]::Tile)
$g.FillRectangle($tex, 0, 0, 3000, 2400)
$g.Dispose(); $tex.Dispose(); $small.Dispose()
$bmp.Save($checkerPath, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()

$WM_CLOSE = 0x0010; $WM_KEYDOWN = 0x0100; $WM_KEYUP = 0x0101; $WM_MOUSEWHEEL = 0x020A

function Set-IniMode([string]$mode) {
    # keep the window section, replace/insert the [view] section
    $lines = @()
    if (Test-Path $ini) {
        $lines = Get-Content $ini | Where-Object { $_ -notmatch '^\[view\]$' -and $_ -notmatch '^antialias=' }
    }
    $out = @('[view]')
    if ($mode) { $out += "antialias=$mode" }
    $out += $lines
    [IO.File]::WriteAllLines($ini, $out, (New-Object Text.UTF8Encoding($false)))
}

function Start-Shot([string]$image) {
    if (-not $image) { $image = $imgPath }
    $p = Start-Process -FilePath $exe -ArgumentList "`"$image`"" -PassThru
    for ($i = 0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        if ($p.HasExited) { throw 'PhotoLite exited during startup' }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
    }
    [void][AaW]::SetForegroundWindow($p.MainWindowHandle)
    Start-Sleep -Milliseconds 500
    return $p
}

function Get-Pct($p) {
    $p.Refresh()
    if ($p.MainWindowTitle -match '\((\d+)%\)') { return [int]$Matches[1] }
    return -1
}

function Send-Key($p, [int]$vk) {
    [void][AaW]::PostMessage($p.MainWindowHandle, $WM_KEYDOWN, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [void][AaW]::PostMessage($p.MainWindowHandle, $WM_KEYUP, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

function Send-Wheel($p, [int]$n) {
    $r = New-Object AaW+RECT
    [void][AaW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    $cx = [int](($r.left + $r.right) / 2); $cy = [int](($r.top + $r.bottom) / 2)
    $lp = [IntPtr]::new(([int64]$cy -shl 16) -bor [int64]$cx)
    $d = if ($n -lt 0) { -120 } else { 120 }
    $wp = [IntPtr]::new([int64]$d -shl 16)
    for ($i = 0; $i -lt [Math]::Abs($n); $i++) {
        [void][AaW]::PostMessage($p.MainWindowHandle, $WM_MOUSEWHEEL, $wp, $lp)
        Start-Sleep -Milliseconds 45
    }
    Start-Sleep -Milliseconds 450
}

function Save-Shot($p, [string]$out) {
    $r = New-Object AaW+RECT
    [void][AaW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    $w = $r.right - $r.left; $h = $r.bottom - $r.top
    $b = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($r.left, $r.top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose()
    $b.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
    $b.Dispose()
}

# Count interpolation-ramp pixels *at the image edge only*.
# For each sampled row: find the white->black transition, then look at the few pixels around it.
#   nearest          -> the step is hard, 0 gray pixels
#   linear/bilinear  -> a gray ramp of 1+ pixels per row
function Count-Ramp([string]$png) {
    $b = New-Object System.Drawing.Bitmap($png)
    $rect = New-Object System.Drawing.Rectangle(0, 0, $b.Width, $b.Height)
    $data = $b.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bytes = New-Object byte[] ($data.Stride * $b.Height)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
    $b.UnlockBits($data)
    $stride = $data.Stride
    $w = $b.Width
    $count = 0
    $rows = 0
    # inside the canvas only: skip menu bar (top 40) and toolbar row (bottom 140), and window shadow (20px)
    for ($y = 40; $y -lt $b.Height - 140; $y += 2) {
        $row = $y * $stride
        $edge = -1
        for ($x = 20; $x -lt $w - 20; $x++) {
            $i = $row + $x * 4
            if ($bytes[$i] -lt 128 -and $bytes[$i + 1] -lt 128 -and $bytes[$i + 2] -lt 128) { $edge = $x; break }
        }
        if ($edge -lt 8) { continue }
        # the pixel just before the transition must be light, otherwise this is not our edge
        $j = $row + ($edge - 6) * 4
        if ($bytes[$j] -lt 230 -or $bytes[$j + 1] -lt 230) { continue }
        $rows++
        for ($x = $edge - 5; $x -le $edge + 3; $x++) {
            $i = $row + $x * 4
            $bl = $bytes[$i]; $gr = $bytes[$i + 1]; $rd = $bytes[$i + 2]
            $mx = [Math]::Max($rd, [Math]::Max($gr, $bl))
            $mn = [Math]::Min($rd, [Math]::Min($gr, $bl))
            if (($mx - $mn) -le 6 -and $rd -gt 25 -and $rd -lt 230) { $count++ }
        }
    }
    $b.Dispose()
    $script:lastRows = $rows
    return $count
}

# fraction of canvas pixels that are mid grey (60..200, near-neutral).
# On a 1px checkerboard: bilinear -> almost all pixels grey, nearest -> black/white only.
function Count-GrayFraction([string]$png) {
    $b = New-Object System.Drawing.Bitmap($png)
    $rect = New-Object System.Drawing.Rectangle(0, 0, $b.Width, $b.Height)
    $data = $b.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bytes = New-Object byte[] ($data.Stride * $b.Height)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
    $b.UnlockBits($data)
    $stride = $data.Stride
    $grey = 0; $total = 0
    for ($y = 40; $y -lt $b.Height - 140; $y += 3) {
        $row = $y * $stride
        for ($x = 20; $x -lt $b.Width - 20; $x += 2) {
            $i = $row + $x * 4
            $bl = $bytes[$i]; $gr = $bytes[$i + 1]; $rd = $bytes[$i + 2]
            $mx = [Math]::Max($rd, [Math]::Max($gr, $bl))
            $mn = [Math]::Min($rd, [Math]::Min($gr, $bl))
            $total++
            if (($mx - $mn) -le 10 -and $rd -ge 60 -and $rd -le 200) { $grey++ }
        }
    }
    $b.Dispose()
    if ($total -eq 0) { return 0.0 }
    return [double]$grey / [double]$total
}

function Run-Checker([string]$mode, [string]$label) {
    Set-IniMode $mode
    $p = Start-Shot $checkerPath
    Send-Key $p 0x31                 # 100%
    Send-Wheel $p -1                 # 85% (shrink side)
    $pct = Get-Pct $p
    $png = Join-Path $tmp ("{0}.png" -f $label)
    Save-Shot $p $png
    [void][AaW]::PostMessage($p.MainWindowHandle, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    $p.WaitForExit(4000) | Out-Null
    Start-Sleep -Milliseconds 200
    $frac = Count-GrayFraction $png
    $kind = if ($frac -gt 0.6) { 'smooth' } else { 'nearest' }
    Write-Host ("{0,-18} ini={1,-7} pct={2,-4} greyFrac={3:F3} -> {4}" -f $label, $mode, $pct, $frac, $kind)
    return [pscustomobject]@{ Label = $label; Mode = $mode; Pct = $pct; Ramp = $frac; Kind = $kind }
}

function Run-Case([string]$mode, [int]$notches, [string]$label, [switch]$fit, [string]$image) {
    Set-IniMode $mode
    $p = Start-Shot $image
    if ($fit) { Send-Key $p 0x30 } else { Send-Key $p 0x31 }   # '0' fit / '1' actual size
    if ($notches -ne 0) { Send-Wheel $p $notches }
    $pct = Get-Pct $p
    $png = Join-Path $tmp ("{0}.png" -f $label)
    Save-Shot $p $png
    [void][AaW]::PostMessage($p.MainWindowHandle, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    $p.WaitForExit(4000) | Out-Null
    Start-Sleep -Milliseconds 200
    $ramp = Count-Ramp $png
    $shot = if ($ramp -gt 20) { 'smooth' } else { 'nearest' }
    Write-Host ("{0,-18} ini={1,-7} pct={2,-4} rampPx={3,-6} rows={4,-4} -> {5}" -f $label, $mode, $pct, $ramp, $script:lastRows, $shot)
    return [pscustomobject]@{ Label = $label; Mode = $mode; Pct = $pct; Ramp = $ramp; Kind = $shot }
}

$results = @()
$results += Run-Case 'auto' 2 'auto-139'
$results += Run-Case 'auto' 5 'auto-229'
$results += Run-Case 'smooth' 5 'smooth-229'
$results += Run-Case 'smooth' 2 'smooth-139'
$results += Run-Case 'off' 2 'off-139'
$results += Run-Case 'off' 5 'off-229'
$results += Run-Case '' 2 'default-139'      # no [view] value -> must fall back to auto
# classic = original viewer style: smooth up to 100%, hard off above that
$results += Run-Checker 'classic' 'classic-85c'          # shrink side via checkerboard
$results += Run-Case 'classic' 2 'classic-139'
$results += Run-Case 'classic' 5 'classic-229'
$results += Run-Checker 'auto' 'auto-85c'
$results += Run-Checker 'off' 'off-85c'                   # control: the probe must be able to say 'nearest'
$results += Run-Checker 'smooth' 'smooth-85c'

# restore a sane ini for real use
Set-IniMode 'auto'

$fail = 0
function Expect([string]$label, [string]$want) {
    $r = $results | Where-Object { $_.Label -eq $label }
    if ($r.Kind -ne $want) { Write-Host ("FAIL  {0}: want {1}, got {2} (rampPx={3})" -f $label, $want, $r.Kind, $r.Ramp); $script:fail++ }
    else { Write-Host ("PASS  {0}: {1}" -f $label, $want) }
}
Expect 'auto-139' 'smooth'
Expect 'auto-229' 'nearest'
Expect 'smooth-139' 'smooth'
Expect 'smooth-229' 'smooth'
Expect 'off-139' 'nearest'
Expect 'off-229' 'nearest'
Expect 'default-139' 'smooth'
Expect 'classic-85c' 'smooth'      # below 100% must stay smooth
Expect 'classic-139' 'nearest'     # above 100% must switch off
Expect 'classic-229' 'nearest'
Expect 'auto-85c' 'smooth'
Expect 'off-85c' 'nearest'       # control
Expect 'smooth-85c' 'smooth'

if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
