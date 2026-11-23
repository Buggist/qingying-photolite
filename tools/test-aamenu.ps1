# Settings -> anti-aliasing submenu: end-to-end test through the real popup menu.
# Opens the 设置 menu with a posted WM_LBUTTONDOWN/UP (client coords), then drives the popup
# with REAL keyboard input (menus own their own modal loop, so posted WM_KEYDOWN would go to
# our window proc instead). Verifies the radio submenu renders and that picking an item
# writes the right value into PhotoLite.ini.
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class MenuW {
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
        a[0].type = 1;
        a[0].u.ki.vk = vk;
        a[0].u.ki.flags = 0;
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
        System.Threading.Thread.Sleep(60);
        a[0].u.ki.flags = 2;   // KEYEVENTF_KEYUP
        SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'bin\PhotoLite.exe'
$ini = Join-Path $root 'bin\PhotoLite.ini'
$tmp = Join-Path $env:TEMP 'photolite-aatest'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$img = Join-Path $tmp 'edge.png'

function Set-IniMode([string]$mode) {
    $lines = @()
    if (Test-Path $ini) { $lines = Get-Content $ini | Where-Object { $_ -notmatch '^\[view\]$' -and $_ -notmatch '^antialias=' } }
    [IO.File]::WriteAllLines($ini, (@('[view]', "antialias=$mode") + $lines), (New-Object Text.UTF8Encoding($false)))
}
function Get-IniMode {
    if (-not (Test-Path $ini)) { return '<none>' }
    $m = Select-String -Path $ini -Pattern '^antialias=(.*)$'
    if ($m) { return $m.Matches[0].Groups[1].Value.Trim() }
    return '<none>'
}
function Shot($p, [string]$out) {
    $r = New-Object MenuW+RECT
    [void][MenuW]::GetWindowRect($p.MainWindowHandle, [ref]$r)
    $w = $r.right - $r.left; $h = $r.bottom - $r.top
    $b = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($r.left, $r.top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose(); $b.Save($out, [System.Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
}

Set-IniMode 'auto'
$p = Start-Process -FilePath $exe -ArgumentList "`"$img`"" -PassThru
for ($i = 0; $i -lt 100; $i++) {
    Start-Sleep -Milliseconds 100
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
}
[void][MenuW]::SetForegroundWindow($p.MainWindowHandle)
Start-Sleep -Milliseconds 500

# keep the physical cursor away from the window so it cannot steal the menu highlight
[void][MenuW]::SetCursorPos(3000, 200)

# 设置 menu item: client (122, 11) at 96 dpi (menu bar is 22 px tall)
$pt = New-Object MenuW+POINT
$pt.x = 122; $pt.y = 11
[void][MenuW]::ClientToScreen($p.MainWindowHandle, [ref]$pt)
$lp = [IntPtr]::new(([int64]11 -shl 16) -bor [int64]122)
[void][MenuW]::PostMessage($p.MainWindowHandle, 0x0201, [IntPtr]::new(1), $lp)   # WM_LBUTTONDOWN
Start-Sleep -Milliseconds 80
[void][MenuW]::PostMessage($p.MainWindowHandle, 0x0202, [IntPtr]::Zero, $lp)     # WM_LBUTTONUP
Start-Sleep -Milliseconds 500
Shot $p (Join-Path $tmp 'menu-settings.png')

[MenuW]::Key(0x28)                 # VK_DOWN  -> highlight 抗锯齿(A)
Start-Sleep -Milliseconds 250
[MenuW]::Key(0x27)                 # VK_RIGHT -> open the submenu
Start-Sleep -Milliseconds 400
Shot $p (Join-Path $tmp 'menu-submenu.png')

[MenuW]::Key(0x28)                 # VK_DOWN
Start-Sleep -Milliseconds 200
[MenuW]::Key(0x28)                 # VK_DOWN -> third item (关闭)
Start-Sleep -Milliseconds 200
Shot $p (Join-Path $tmp 'menu-third.png')
[MenuW]::Key(0x0D)                 # VK_RETURN -> commit
Start-Sleep -Milliseconds 600

$mode = Get-IniMode
Shot $p (Join-Path $tmp 'after-menu.png')
$p.Refresh()
$title = $p.MainWindowTitle
[void][MenuW]::PostMessage($p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
$p.WaitForExit(4000) | Out-Null

Write-Host ("ini mode after picking third item = '{0}'" -f $mode)
Write-Host ("title = {0}" -f $title)
if ($mode -eq 'off') { Write-Host 'RESULT=ok' } else { Write-Host 'RESULT=fail'; exit 1 }
