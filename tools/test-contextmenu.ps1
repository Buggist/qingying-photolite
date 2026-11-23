# Right-click context menu: end-to-end test.
#  1. opens the window, sets zoom to 100%
#  2. posts WM_CONTEXTMENU (real screen coordinates, as Windows does) to open the menu
#  3. screenshots the menu, then drives it with REAL keyboard input:
# (see HANDOFF)
#  4. verifies the image really rotated by measuring the drawn image's bounding box
#     and where the black half sits inside it
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class CtxW {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern uint SendInput(uint n, INPUT[] i, int cb);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int x, y; }
    [StructLayout(LayoutKind.Sequential)]
    public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Sequential)]
    public struct KEYBDINPUT { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Explicit)]
    public struct INPUTUNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)]
    public struct INPUT { public uint type; public INPUTUNION u; }
    public static void Key(ushort vk) {
        INPUT[] a = new INPUT[1];
        a[0].type = 1; a[0].u.ki.vk = vk; a[0].u.ki.flags = 0;
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
        System.Threading.Thread.Sleep(70);
        a[0].u.ki.flags = 2;
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'bin\PhotoLite.exe'
$tmp = Join-Path $env:TEMP 'photolite-ctxtest'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

# white left / black right: tells rotation direction from where the black half ends up
$img = Join-Path $tmp 'edge.png'
$bmp = New-Object System.Drawing.Bitmap(400, 300)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::White)
$black = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::Black)
$g.FillRectangle($black, 200, 0, 200, 300)
$g.Dispose(); $black.Dispose()
$bmp.Save($img, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()

function Shot($p, [string]$out) {
    $r = New-Object CtxW+RECT
    [void][CtxW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    $w = $r.right - $r.left; $h = $r.bottom - $r.top
    $b = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($r.left, $r.top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose(); $b.Save($out, [System.Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
}

# Measure the drawn image: bounding box of pixels that are not the canvas colour,
# plus the centroid of the dark half relative to that box centre.
function Measure-Image([string]$png) {
    $b = New-Object System.Drawing.Bitmap($png)
    $rect = New-Object System.Drawing.Rectangle(0, 0, $b.Width, $b.Height)
    $data = $b.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bytes = New-Object byte[] ($data.Stride * $b.Height)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
    $b.UnlockBits($data)
    $stride = $data.Stride
    # canvas is #EEF3FA; anything clearly darker/whiter inside the canvas band is the image
    $minX = 99999; $maxX = -1; $minY = 99999; $maxY = -1
    $darkX = 0.0; $darkY = 0.0; $darkN = 0
    for ($y = 60; $y -lt $b.Height - 160; $y++) {   # skip menu bar and toolbar row
        $row = $y * $stride
        for ($x = 20; $x -lt $b.Width - 20; $x++) {
            $i = $row + $x * 4
            $bl = $bytes[$i]; $gr = $bytes[$i + 1]; $rd = $bytes[$i + 2]
            # canvas = 238,243,250 ; image is pure white or pure black
            $isCanvas = ($rd -eq 238 -and $gr -eq 243 -and $bl -eq 250)
            if ($isCanvas) { continue }
            if ($x -lt $minX) { $minX = $x }
            if ($x -gt $maxX) { $maxX = $x }
            if ($y -lt $minY) { $minY = $y }
            if ($y -gt $maxY) { $maxY = $y }
            if ($rd -lt 64 -and $gr -lt 64 -and $bl -lt 64) { $darkX += $x; $darkY += $y; $darkN++ }
        }
    }
    $b.Dispose()
    if ($maxX -lt 0 -or $darkN -eq 0) { return $null }
    $cx = ($minX + $maxX) / 2.0
    $cy = ($minY + $maxY) / 2.0
    return [pscustomobject]@{
        W = $maxX - $minX + 1
        H = $maxY - $minY + 1
        DarkDX = ($darkX / $darkN) - $cx
        DarkDY = ($darkY / $darkN) - $cy
    }
}

$p = Start-Process -FilePath $exe -ArgumentList "`"$img`"" -PassThru
for ($i = 0; $i -lt 100; $i++) {
    Start-Sleep -Milliseconds 100
    $p.Refresh()
    if ($p.HasExited) { throw 'PhotoLite exited during startup' }
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
}
[void][CtxW]::SetForegroundWindow($p.MainWindowHandle)
Start-Sleep -Milliseconds 500

# 100% zoom so the drawn rectangle is exactly 400x300
[void][CtxW]::PostMessage($p.MainWindowHandle, 0x0100, [IntPtr]::new(0x31), [IntPtr]::Zero)
Start-Sleep -Milliseconds 80
[void][CtxW]::PostMessage($p.MainWindowHandle, 0x0101, [IntPtr]::new(0x31), [IntPtr]::Zero)
Start-Sleep -Milliseconds 500

$before = Join-Path $tmp 'before.png'
Shot $p $before
$m0 = Measure-Image $before

# real screen coordinates of the canvas centre (that is what WM_CONTEXTMENU carries)
$r = New-Object CtxW+RECT
[void][CtxW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
$pt = New-Object CtxW+POINT
$pt.x = [int](($r.right - $r.left) / 2) - 8
$pt.y = [int](($r.bottom - $r.top) / 2) - 31
[void][CtxW]::ClientToScreen($p.MainWindowHandle, [ref]$pt)
$lp = [IntPtr]::new(([int64]$pt.y -shl 16) -bor [int64]([uint16]$pt.x))
[void][CtxW]::PostMessage($p.MainWindowHandle, 0x007B, [IntPtr]::Zero, $lp)   # WM_CONTEXTMENU
Start-Sleep -Milliseconds 700
$menuShot = Join-Path $tmp 'menu.png'
Shot $p $menuShot

[void][CtxW]::SetCursorPos(3000, 200)     # keep the cursor out of the way
for ($i = 0; $i -lt 4; $i++) { [CtxW]::Key(0x28) }    # (see HANDOFF)
Start-Sleep -Milliseconds 200
$selShot = Join-Path $tmp 'menu-selected.png'
Shot $p $selShot
[CtxW]::Key(0x0D)                        # VK_RETURN
Start-Sleep -Milliseconds 600

$after = Join-Path $tmp 'after.png'
Shot $p $after
$m1 = Measure-Image $after

Write-Host ("before: {0}x{1} darkDX={2:F1} darkDY={3:F1}" -f $m0.W, $m0.H, $m0.DarkDX, $m0.DarkDY)
Write-Host ("after : {0}x{1} darkDX={2:F1} darkDY={3:F1}" -f $m1.W, $m1.H, $m1.DarkDX, $m1.DarkDY)

$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) { Write-Host ("PASS  {0}  {1}" -f $name, $detail) }
    else { Write-Host ("FAIL  {0}  {1}" -f $name, $detail); $script:fail++ }
}
Check 'before-landscape' ($m0.W -gt $m0.H) ("w={0} h={1}" -f $m0.W, $m0.H)
Check 'before-dark-on-right' ($m0.DarkDX -gt 40 -and [Math]::Abs($m0.DarkDY) -lt 30) ("dx={0:F1} dy={1:F1}" -f $m0.DarkDX, $m0.DarkDY)
Check 'after-portrait' ($m1.H -gt $m1.W) ("w={0} h={1}" -f $m1.W, $m1.H)
Check 'after-dark-on-bottom' ($m1.DarkDY -gt 40 -and [Math]::Abs($m1.DarkDX) -lt 30) ("dx={0:F1} dy={1:F1}" -f $m1.DarkDX, $m1.DarkDY)
Check 'rotate-is-cw' ($m1.DarkDY -gt 0) ("dark moved to the bottom, not the top")

# (see HANDOFF)
# Each one reopens the menu and picks the item by keyboard, then we look at the side effect.
function Open-Menu() {
    $r = New-Object CtxW+RECT
    [void][CtxW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    $pt = New-Object CtxW+POINT
    $pt.x = [int](($r.right - $r.left) / 2) - 8
    $pt.y = [int](($r.bottom - $r.top) / 2) - 31
    [void][CtxW]::ClientToScreen($p.MainWindowHandle, [ref]$pt)
    $lp = [IntPtr]::new(([int64]$pt.y -shl 16) -bor [int64]([uint16]$pt.x))
    [void][CtxW]::PostMessage($p.MainWindowHandle, 0x007B, [IntPtr]::Zero, $lp)
    Start-Sleep -Milliseconds 650
}
function Pick-Item([int]$downs) {
    [void][CtxW]::SetCursorPos(3000, 200)
    for ($i = 0; $i -lt $downs; $i++) { [CtxW]::Key(0x28) }
    Start-Sleep -Milliseconds 150
    [CtxW]::Key(0x0D)
    Start-Sleep -Milliseconds 900
}

# (see HANDOFF)
Open-Menu
Pick-Item 6
Add-Type -AssemblyName System.Windows.Forms
$formats = @()
try { $formats = [System.Windows.Forms.Clipboard]::GetDataObject().GetFormats() } catch { $formats = @() }
$hasDib = $formats -contains 'DeviceIndependentBitmap'
Check 'copy-to-clipboard' $hasDib ("clipboard formats: " + ($formats -join ','))

# (see HANDOFF)
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public class WinScan {
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    public static List<string[]> All() {
        List<string[]> r = new List<string[]>();
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            StringBuilder t = new StringBuilder(512); GetWindowTextW(h, t, 512);
            if (t.Length == 0) return true;
            StringBuilder c = new StringBuilder(256); GetClassNameW(h, c, 256);
            r.Add(new string[] { h.ToString(), t.ToString(), c.ToString() });
            return true;
        }, IntPtr.Zero);
        return r;
    }
}
"@
function Find-Window([string]$needle) {
    foreach ($w in [WinScan]::All()) { if ($w[1] -like "*$needle*") { return $w } }
    return $null
}

Open-Menu
Pick-Item 3
# Elevated test harness: the shell refuses (E_ACCESSDENIED) and the app falls back to
# an "explore" call or to an explanatory dialog. Accept either, but something must happen.
$expl = $null; $dlg = $null
for ($i = 0; $i -lt 12; $i++) {
    $expl = Find-Window 'photolite-ctxtest'
    if ($expl) { break }
    foreach ($w in [WinScan]::All()) { if ($w[2] -eq '#32770') { $dlg = $w; break } }
    if ($dlg) { break }
    Start-Sleep -Milliseconds 250
}
Check 'show-in-folder' (($null -ne $expl) -or ($null -ne $dlg)) ("window: " + $(if ($expl) { "explorer '$($expl[1])'" } elseif ($dlg) { "dialog '$($dlg[1])'" } else { '<none>' }))
if ($expl) {
    [void][WinScan]::PostMessage([IntPtr]::new([int64]$expl[0]), 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 800
}
if ($dlg) {
    [void][WinScan]::PostMessage([IntPtr]::new([int64]$dlg[0]), 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 800
}

# (see HANDOFF)
Open-Menu
Pick-Item 8
Start-Sleep -Milliseconds 1500
$prop = $null
foreach ($w in [WinScan]::All()) {
    if ($w[2] -eq '#32770' -and $w[1] -like '*edge.png*') { $prop = $w; break }
}
if (-not $prop) { $prop = Find-Window 'edge.png' }
Check 'file-properties' ($null -ne $prop) ("window: " + $(if ($prop) { "$($prop[1]) [$($prop[2])]" } else { '<none>' }))
if ($prop) {
    # the property sheet runs its own modal loop inside our process; WM_COMMAND/IDCANCEL is
    # what closes it (posting WM_CLOSE is ignored)
    [void][WinScan]::PostMessage([IntPtr]::new([int64]$prop[0]), 0x0111, [IntPtr]::new(2), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 1000
    $still = @([WinScan]::All() | Where-Object { $_[2] -eq '#32770' }).Count -gt 0
    if ($still) { Write-Host 'WARN  properties dialog did not close' }
}

Write-Host ("screens: {0}" -f $tmp)

[void][CtxW]::PostMessage($p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
$p.WaitForExit(4000) | Out-Null
if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
