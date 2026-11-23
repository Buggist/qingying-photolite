# Zoom-out floor end-to-end test.
# Sends real window messages (no synthetic mouse input) and reads the title percentage.
# Checks:
#   1. big image  : zooming out stops exactly at the "fit to window" percentage, and stays there
#   2. big image  : one wheel-up step from the floor still works (not stuck)
#   3. small image: never goes below 100%
# ASCII only on purpose (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class PlW {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll", SetLastError=true)] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left, top, right, bottom; }
}
"@

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'bin\PhotoLite.exe'
$tmp = Join-Path $env:TEMP 'photolite-zoomtest'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

function New-TestImage([string]$path, [int]$w, [int]$h) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.Clear([System.Drawing.Color]::FromArgb(240, 244, 250))
    $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(33, 66, 84), 6)
    for ($i = 0; $i -lt 12; $i++) {
        $x = [int]($w * ($i + 1) / 13.0)
        $g.DrawLine($pen, $x, 0, $x, $h)
        $g.DrawLine($pen, 0, [int]($h * ($i + 1) / 13.0), $w, [int]($h * ($i + 1) / 13.0))
    }
    $g.Dispose(); $pen.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

$bigPath = Join-Path $tmp 'big.png'
$smallPath = Join-Path $tmp 'small.png'
New-TestImage $bigPath 2400 1600
New-TestImage $smallPath 320 240

$WM_CLOSE = 0x0010
$WM_KEYDOWN = 0x0100
$WM_KEYUP = 0x0101
$WM_MOUSEWHEEL = 0x020A

function Start-Shot([string]$image) {
    $p = Start-Process -FilePath $exe -ArgumentList "`"$image`"" -PassThru
    for ($i = 0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 100
        $p.Refresh()
        if ($p.HasExited) { throw "PhotoLite exited during startup" }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
    }
    $p.Refresh()
    if ($p.MainWindowHandle -eq [IntPtr]::Zero) { throw "no main window" }
    [void][PlW]::SetForegroundWindow($p.MainWindowHandle)
    Start-Sleep -Milliseconds 500
    return $p
}

function Get-Pct($p) {
    $p.Refresh()
    $t = $p.MainWindowTitle
    if ($t -match '\((\d+)%\)') { return [int]$Matches[1] }
    return -1
}

function Get-Center($p) {
    $r = New-Object PlW+RECT
    [void][PlW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    return @([int](($r.left + $r.right) / 2), [int](($r.top + $r.bottom) / 2))
}

function Send-Key($p, [int]$vk) {
    [void][PlW]::PostMessage($p.MainWindowHandle, $WM_KEYDOWN, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [void][PlW]::PostMessage($p.MainWindowHandle, $WM_KEYUP, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 200
}

function Send-Wheel($p, [int]$steps) {
    $c = Get-Center $p
    $lp = [IntPtr]::new(([int64]$c[1] -shl 16) -bor [int64]$c[0])
    $delta = if ($steps -lt 0) { -120 } else { 120 }
    $wp = [IntPtr]::new(([int64]($delta -band 0xFFFF)) -shl 16)
    $n = [Math]::Abs($steps)
    for ($i = 0; $i -lt $n; $i++) {
        [void][PlW]::PostMessage($p.MainWindowHandle, $WM_MOUSEWHEEL, $wp, $lp)
        Start-Sleep -Milliseconds 45
    }
    Start-Sleep -Milliseconds 450
}

function Stop-Shot($p) {
    [void][PlW]::PostMessage($p.MainWindowHandle, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not $p.WaitForExit(4000)) { $p.Kill() }
    Start-Sleep -Milliseconds 250
}

$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) { Write-Host ("PASS  {0}  {1}" -f $name, $detail) }
    else { Write-Host ("FAIL  {0}  {1}" -f $name, $detail); $script:fail++ }
}

# ---- case 1: big image, zoom out must stop at fit ----
$p = Start-Shot $bigPath
Send-Key $p 0x30                 # '0' = fit to window
$fit = Get-Pct $p
Check 'big/fit-known' ($fit -gt 0) "fitPct=$fit"

Send-Wheel $p -24                # way more wheel-downs than needed
$afterDown = Get-Pct $p
Check 'big/floor-equals-fit' ($afterDown -eq $fit) "fitPct=$fit afterWheelDown=$afterDown"

Send-Wheel $p -10
$afterMore = Get-Pct $p
Check 'big/floor-stable' ($afterMore -eq $fit) "fitPct=$fit afterMoreDown=$afterMore"

Send-Wheel $p 1                  # one notch up must still work
$afterUp = Get-Pct $p
Check 'big/not-stuck' ($afterUp -gt $fit) "fitPct=$fit afterOneUp=$afterUp"

# floor is also reachable from below-1.0 manual zoom: fit again, zoom in, then out
Send-Key $p 0x30
Send-Wheel $p 2
Send-Wheel $p -6
$again = Get-Pct $p
Check 'big/roundtrip' ($again -eq $fit) "fitPct=$fit afterInOut=$again"
Stop-Shot $p

# ---- case 2: small image, floor is 100% ----
$p = Start-Shot $smallPath
Send-Key $p 0x31                 # '1' = actual size
$p100 = Get-Pct $p
Check 'small/actual-size' ($p100 -eq 100) "pct=$p100"
Send-Wheel $p -16
$smallAfter = Get-Pct $p
Check 'small/floor-100' ($smallAfter -eq 100) "afterWheelDown=$smallAfter"
Stop-Shot $p

if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
