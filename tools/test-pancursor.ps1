# Hand-cursor behaviour test.
# 1) fit mode (image smaller than canvas)   -> plain arrow
# 2) 100% zoom (image bigger than canvas)   -> custom hand cursor
# 3) while holding the left button          -> a different (grab) cursor
# 4) released again                          -> back to the hand
# Reads GetCursorInfo and compares handles with the shared arrow cursor.
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class CurW {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr LoadCursorW(IntPtr inst, IntPtr name);
    [DllImport("user32.dll")] public static extern bool GetCursorInfo(ref CURSORINFO ci);
    [DllImport("user32.dll")] public static extern uint SendInput(uint n, INPUT[] i, int cb);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int x, y; }
    [StructLayout(LayoutKind.Sequential)] public struct CURSORINFO {
        public int cbSize; public int flags; public IntPtr hCursor; public POINT ptScreenPos; }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Explicit)] public struct INPUTUNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public INPUTUNION u; }

    public static IntPtr Arrow() { return LoadCursorW(IntPtr.Zero, (IntPtr)32512); }

    public static IntPtr Current() {
        CURSORINFO ci = new CURSORINFO();
        ci.cbSize = Marshal.SizeOf(typeof(CURSORINFO));
        if (!GetCursorInfo(ref ci)) return IntPtr.Zero;
        return ci.hCursor;
    }
    public static void MouseDown() {
        INPUT[] a = new INPUT[1];
        a[0].type = 0; a[0].u.mi.dwFlags = 0x0002;   // LEFTDOWN
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }
    public static void MouseUp() {
        INPUT[] a = new INPUT[1];
        a[0].type = 0; a[0].u.mi.dwFlags = 0x0004;   // LEFTUP
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'bin\PhotoLite.exe'
$tmp = Join-Path $env:TEMP 'photolite-curtest'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$img = Join-Path $tmp 'big.png'
$bmp = New-Object System.Drawing.Bitmap(1600, 1200)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::FromArgb(240, 244, 250))
$pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(33, 66, 84), 8)
for ($i = 0; $i -lt 10; $i++) {
    $x = [int](1600 * ($i + 1) / 11.0)
    $g.DrawLine($pen, $x, 0, $x, 1200)
}
$g.Dispose(); $pen.Dispose()
$bmp.Save($img, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()

function Key($p, [int]$vk) {
    [void][CurW]::PostMessage($p.MainWindowHandle, 0x0100, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 70
    [void][CurW]::PostMessage($p.MainWindowHandle, 0x0101, [IntPtr]::new($vk), [IntPtr]::Zero)
    Start-Sleep -Milliseconds 350
}

$p = Start-Process -FilePath $exe -ArgumentList "`"$img`"" -PassThru
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 100
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
}
[void][CurW]::SetForegroundWindow($p.MainWindowHandle)
Start-Sleep -Milliseconds 700

$r = New-Object CurW+RECT
[void][CurW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
$pt = New-Object CurW+POINT
$pt.x = [int]((($r.right - $r.left) / 2) - 8)
$pt.y = [int]((($r.bottom - $r.top) / 2) - 31)
[void][CurW]::ClientToScreen($p.MainWindowHandle, [ref]$pt)

$arrow = [IntPtr]::Zero   # filled in below: handle of the arrow actually shown
$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) { Write-Host ("PASS  {0}  {1}" -f $name, $detail) }
    else { Write-Host ("FAIL  {0}  {1}" -f $name, $detail); $script:fail++ }
}

# baseline: hovering the toolbar always shows the plain arrow in this process's own handle space
[void][CurW]::SetCursorPos($pt.x, $r.bottom - 30)
Start-Sleep -Milliseconds 400
$arrow = [CurW]::Current()

Key $p 0x30                                   # '0' = fit
[void][CurW]::SetCursorPos($pt.x, $pt.y)
Start-Sleep -Milliseconds 350
$cFit = [CurW]::Current()
Check 'fit-shows-arrow' ($cFit -eq $arrow) ("fit cursor={0:X} arrow={1:X}" -f $cFit.ToInt64(), $arrow.ToInt64())

Key $p 0x31                                   # '1' = 100% (image now bigger than the window)
Start-Sleep -Milliseconds 300
[void][CurW]::SetCursorPos($pt.x + 1, $pt.y)
Start-Sleep -Milliseconds 350
$cPan = [CurW]::Current()
Check 'pannable-shows-hand' (($cPan -ne $arrow) -and ($cPan -ne [IntPtr]::Zero)) ("100% cursor={0:X}" -f $cPan.ToInt64())

[CurW]::MouseDown()
Start-Sleep -Milliseconds 350
$cGrab = [CurW]::Current()
Check 'drag-shows-grab' (($cGrab -ne $cPan) -and ($cGrab -ne $arrow)) ("drag cursor={0:X} (hand was {1:X})" -f $cGrab.ToInt64(), $cPan.ToInt64())

[CurW]::MouseUp()
Start-Sleep -Milliseconds 350
[void][CurW]::SetCursorPos($pt.x + 2, $pt.y)
Start-Sleep -Milliseconds 350
$cBack = [CurW]::Current()
Check 'release-back-to-hand' ($cBack -eq $cPan) ("after release cursor={0:X}" -f $cBack.ToInt64())

# toolbar area must stay an arrow even while pannable
[void][CurW]::SetCursorPos($pt.x, $r.bottom - 30)
Start-Sleep -Milliseconds 350
$cBar = [CurW]::Current()
Check 'toolbar-stays-arrow' (($cBar -ne $cPan) -and ($cBar -ne $cGrab)) ("toolbar cursor={0:X} (hand={1:X})" -f $cBar.ToInt64(), $cPan.ToInt64())

[void][CurW]::PostMessage($p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
$p.WaitForExit(4000) | Out-Null

if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
 