# PhotoLite F2 rename dialog end-to-end test (real window, needs desktop access).
# Drives the modal dialog through SendKeys so the real keyboard path is exercised:
#   F2 -> dialog opens -> ESC cancels -> F2 -> type -> Enter -> file renamed.
# ASCII only on purpose: PowerShell 5.1 reads BOM-less scripts as ANSI.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$SrcImage,
    [string]$WorkDir = (Join-Path $env:TEMP 'photolite-rename-test'),
    [string]$ShotDir = (Join-Path $env:TEMP 'photolite-rename-shots'),
    [string]$NewBase = 'renamed-by-test'
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class W {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);

    // NOTE: FindWindow does not locate classes registered by another process on this
    // machine (EnumWindows does see them), so windows are looked up by enumeration.
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, StringBuilder l);
    public static string CtrlText(IntPtr h) {
        StringBuilder sb = new StringBuilder(1024);
        SendMessage(h, 0x000D, (IntPtr)1024, sb);
        return sb.ToString();
    }
    public static IntPtr ChildByClass(IntPtr parent, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(parent, (h, l) => {
            StringBuilder sb = new StringBuilder(128);
            GetClassName(h, sb, 128);
            if (string.Equals(sb.ToString(), cls, StringComparison.OrdinalIgnoreCase)) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static IntPtr FindByClass(string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            StringBuilder sb = new StringBuilder(256);
            GetClassName(h, sb, 256);
            if (string.Equals(sb.ToString(), cls, StringComparison.OrdinalIgnoreCase)) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
"@

function Get-Title([IntPtr]$h) {
    $sb = New-Object System.Text.StringBuilder 512
    [void][W]::GetWindowText($h, $sb, 512)
    $sb.ToString()
}

function Get-WinText([IntPtr]$h) { Get-Title $h }

# GetWindowText cannot read the text of a control owned by another process
# (documented Win32 behaviour); WM_GETTEXT is marshalled, so use that instead.
function Get-CtrlText([IntPtr]$h) { [W]::CtrlText($h) }

function Shot([string]$path) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.X, $b.Y, 0, 0, $bmp.Size)
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    $bmp.Dispose()
    return $path
}

function Fail([string]$msg) {
    Write-Output "RESULT=fail reason=$msg"
    exit 1
}

# Capture just one window (dialog boxes are GDI, so a rect copy is enough)
function Shot-Window([IntPtr]$h, [string]$path) {
    $r = New-Object W+RECT
    [void][W]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left
    $hh = $r.Bottom - $r.Top
    $bmp = New-Object System.Drawing.Bitmap $w, $hh
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size $w, $hh))
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    $bmp.Dispose()
    return "$path (${w}x${hh})"
}

# Bring the target window to the foreground. SetForegroundWindow alone often fails
# because of the foreground lock; the usual workaround is a temporary thread attach.
function Focus([IntPtr]$h) {
    if ([W]::GetForegroundWindow() -eq $h) { return $true }
    [void][W]::ShowWindow($h, 9)
    [void][W]::SetForegroundWindow($h)
    Start-Sleep -Milliseconds 200
    if ([W]::GetForegroundWindow() -eq $h) { return $true }

    $cur = [W]::GetCurrentThreadId()
    $fgThread = [W]::GetWindowThreadProcessId([W]::GetForegroundWindow(), [IntPtr]::Zero)
    [void][W]::AttachThreadInput($cur, $fgThread, $true)
    [void][W]::BringWindowToTop($h)
    [void][W]::SetForegroundWindow($h)
    [void][W]::AttachThreadInput($cur, $fgThread, $false)
    Start-Sleep -Milliseconds 250
    return ([W]::GetForegroundWindow() -eq $h)
}

# ---- prepare an isolated folder so a rename never touches real files ----
if (Test-Path $WorkDir) { Remove-Item $WorkDir -Recurse -Force }
New-Item -ItemType Directory -Path $WorkDir -Force | Out-Null
if (-not (Test-Path $ShotDir)) { New-Item -ItemType Directory -Path $ShotDir -Force | Out-Null }

$ext = [System.IO.Path]::GetExtension($SrcImage)
$origName = 'a' + $ext
Copy-Item $SrcImage (Join-Path $WorkDir $origName)
Copy-Item $SrcImage (Join-Path $WorkDir ('b' + $ext))
Copy-Item $SrcImage (Join-Path $WorkDir ('c' + $ext))
$origPath = Join-Path $WorkDir $origName
$newPath = Join-Path $WorkDir ($NewBase + $ext)
Write-Output "SETUP files=$((Get-ChildItem $WorkDir -File).Count) orig=$origName"

# ---- launch ----
$p = Start-Process -FilePath $Exe -ArgumentList "`"$origPath`"" -PassThru -WorkingDirectory (Split-Path $Exe)
$deadline = (Get-Date).AddSeconds(15)
while ($p.MainWindowHandle -eq 0 -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 100
    $p.Refresh()
}
if ($p.MainWindowHandle -eq 0) { Fail 'no main window' }
$hwnd = $p.MainWindowHandle
$dpi = [W]::GetDpiForWindow($hwnd)
Write-Output "APP hwnd=$hwnd dpi=$dpi title=$(Get-Title $hwnd)"

if (-not (Focus $hwnd)) { Fail 'cannot bring window to foreground' }
Start-Sleep -Milliseconds 400
Write-Output "FOCUS ok foreground=$([W]::GetForegroundWindow())"
Write-Output "SHOT1 $(Shot (Join-Path $ShotDir '1-opened.png'))"

# ---- F2 opens the rename dialog ----
[System.Windows.Forms.SendKeys]::SendWait('{F2}')
Start-Sleep -Milliseconds 700
$dlg = [W]::FindByClass('PhotoLiteRename')
if ($dlg -eq [IntPtr]::Zero) { Fail 'rename dialog did not open' }
$r = New-Object W+RECT
[void][W]::GetWindowRect($dlg, [ref]$r)
$dw = $r.Right - $r.Left
$dh = $r.Bottom - $r.Top
Write-Output "DIALOG hwnd=$dlg size=${dw}x${dh} title=$(Get-Title $dlg)"
Write-Output "SHOT2 $(Shot (Join-Path $ShotDir '2-dialog.png'))"

# NOTE: the dialog's own DPI layout cannot be exercised from here. Windows refuses
# WM_DPICHANGED from another process (PostMessage -> ERROR_MESSAGE_SYNC_ONLY, and a
# synchronous SendMessage is dropped without reaching the window proc). The dialog's
# per-DPI geometry is instead verified numerically by:
#     PhotoLite.exe --test-dpi 144 <image>   (log line: "renameDialog: ...")
Write-Output "SHOT2B $(Shot-Window $dlg (Join-Path $ShotDir '2b-dialog.png'))"

# ---- cancel path: ESC must leave the file alone ----
[System.Windows.Forms.SendKeys]::SendWait('{ESC}')
Start-Sleep -Milliseconds 500
if ([W]::FindByClass('PhotoLiteRename') -ne [IntPtr]::Zero) { Fail 'dialog survived ESC' }
if (-not (Test-Path $origPath)) { Fail 'ESC deleted the file' }
Write-Output 'CANCEL ok dialog-closed file-intact'

# ---- rename path: F2, type the new base name, Enter ----
if (-not (Focus $hwnd)) { Fail 'lost foreground before second F2' }
Start-Sleep -Milliseconds 300
[System.Windows.Forms.SendKeys]::SendWait('{F2}')
Start-Sleep -Milliseconds 700
$dlg = [W]::FindByClass('PhotoLiteRename')
if ($dlg -eq [IntPtr]::Zero) { Fail 'rename dialog did not reopen' }
$edit = [W]::ChildByClass($dlg, 'Edit')
if ($edit -eq [IntPtr]::Zero) { Fail 'rename dialog has no edit box' }
$initial = Get-CtrlText $edit
Write-Output "EDIT initial=[$initial]"
Write-Output "SHOT3 $(Shot (Join-Path $ShotDir '3-edit.png'))"

# Characters are injected as WM_CHAR: SendKeys would be eaten by an active Chinese
# IME composition window (the keystrokes never reach the edit control).
foreach ($ch in $NewBase.ToCharArray()) {
    [void][W]::SendMessage($edit, 0x0102, [IntPtr][int]$ch, [IntPtr]1)
}
Start-Sleep -Milliseconds 200
Write-Output "EDIT typed=[$(Get-CtrlText $edit)]"

# Enter goes to the dialog as a real key message: the modal loop feeds it through
# IsDialogMessageW, which turns VK_RETURN into the default button (确定).
[void][W]::PostMessage($dlg, 0x0100, [IntPtr]0x000D, [IntPtr]0)
[void][W]::PostMessage($dlg, 0x0101, [IntPtr]0x000D, [IntPtr]0)
Start-Sleep -Milliseconds 900

$renamed = Test-Path $newPath
$gone = -not (Test-Path $origPath)
$title = Get-Title $hwnd
Write-Output "RENAME renamed=$renamed origGone=$gone title=$title"
Write-Output "SHOT4 $(Shot (Join-Path $ShotDir '4-renamed.png'))"
if (-not $renamed) { Fail "target file missing: $NewBase" }
if (-not $gone) { Fail 'original name still exists' }
if ($title -notlike "*$NewBase*") { Fail "window title not updated: $title" }

# ---- cleanup: close the window like a user would ----
[void][W]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
if ($p.WaitForExit(5000)) { Write-Output "CLOSED code=$($p.ExitCode)" } else { $p.Kill(); Write-Output 'CLOSED killed' }
Write-Output 'RESULT=ok'
