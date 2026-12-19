# test-reload.ps1 -- "edit in Paint, save, the viewer follows" regression
#
# Run from the photo-lite directory:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-reload.ps1
#
# Checks:
#   1. While PhotoLite displays an image, another process can open the file for
#      writing (the viewer must not keep a handle that blocks Paint's Save).
#   2. Overwriting the file in place makes PhotoLite reload it automatically.
#   3. Replacing the file atomically (write temp + rename) does the same.
#   4. Same no-lock check for an animated GIF and an animated WebP (their
#      decoders used to hold the file open as well).
#
# ASCII only on purpose: PowerShell 5.1 reads BOM-less scripts as ANSI.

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
$log = Join-Path (Get-Location) 'bin\photolite-test.log'
if (-not (Test-Path $exe)) { throw "missing $exe" }

Add-Type -AssemblyName System.Drawing
function New-Png([string]$path, [int]$w, [int]$h, [int]$r, [int]$g, [int]$b) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $gr = [System.Drawing.Graphics]::FromImage($bmp)
    $gr.Clear([System.Drawing.Color]::FromArgb(255, $r, $g, $b))
    $gr.Dispose()
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

function Get-LogOffset {
    if (Test-Path $log) { (Get-Item $log).Length } else { 0 }
}

function Get-NewLog([long]$offset) {
    if (-not (Test-Path $log)) { return '' }
    try {
        $fs = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
        try {
            $len = $fs.Length
            if ($len -le $offset) { return '' }
            $fs.Position = $offset
            $buf = New-Object byte[] ([int]($len - $offset))
            $n = $fs.Read($buf, 0, $buf.Length)
            return [Text.Encoding]::UTF8.GetString($buf, 0, $n)
        } finally {
            $fs.Close()
        }
    } catch {
        return ''
    }
}

function Wait-Log([long]$offset, [string]$pattern, [int]$timeoutMs = 5000) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $txt = Get-NewLog $offset
        if ($txt -match $pattern) { return $txt }
        Start-Sleep -Milliseconds 150
    }
    return (Get-NewLog $offset)
}

function Try-WriteOpen([string]$path) {
    try {
        $fs = [IO.File]::Open($path, 'Open', 'Write', 'ReadWrite')
        $fs.Close()
        return $true
    } catch {
        return $false
    }
}

function Stop-Viewer {
    Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
}

Get-Process PhotoLite -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 200

$pngA = Join-Path $out 'tl-320x160.png'
$pngB = Join-Path $out 'tl-640x320.png'
$pngC = Join-Path $out 'tl-480x240.png'
New-Png $pngA 320 160 220 40 40
New-Png $pngB 640 320 40 200 40
New-Png $pngC 480 240 40 40 220

$work = Join-Path $out 'tl-live.png'
Copy-Item $pngA $work -Force

# ---- 1/2. static image: no lock, in-place overwrite reloads -----------------
$off = Get-LogOffset
$p = Start-Process $exe -ArgumentList @('--verbose', "`"$work`"") -PassThru
Start-Sleep -Milliseconds 1800

Check 'write-open-static' (Try-WriteOpen $work) 'Paint-style write open while displayed'

# in-place overwrite (what Paint's Save does)
$bytes = [IO.File]::ReadAllBytes($pngB)
$fs = [IO.File]::Open($work, 'Open', 'Write', 'ReadWrite')
$fs.SetLength(0)
$fs.Write($bytes, 0, $bytes.Length)
$fs.Close()
$txt = Wait-Log $off 'external: reloaded .* 320x160 -> 640x320'
Check 'reload-in-place' ($txt -match 'external: reloaded .* 320x160 -> 640x320') ((($txt -split "`n") | Where-Object { $_ -match 'external:' }) -join ' | ')

# ---- 3. atomic replace (write temp, rename over the original) --------------
$off2 = Get-LogOffset
$tmp = Join-Path $out 'tl-live.tmp'
[IO.File]::WriteAllBytes($tmp, [IO.File]::ReadAllBytes($pngC))
Move-Item $tmp $work -Force
$txt = Wait-Log $off2 'external: reloaded .* 640x320 -> 480x240'
Check 'reload-atomic-replace' ($txt -match 'external: reloaded .* 640x320 -> 480x240') ((($txt -split "`n") | Where-Object { $_ -match 'external:' }) -join ' | ')

if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
Start-Sleep -Milliseconds 300

# ---- 4. animated GIF / WebP: no lock held while playing --------------------
$fixtures = @(
    @{ name = 'anim-full.gif'; path = 'tests\fixtures\anim-full.gif' },
    @{ name = 'webp-anim.webp'; path = 'tests\fixtures\webp-anim.webp' }
)
foreach ($fx in $fixtures) {
    $src = Join-Path (Get-Location) $fx.path
    $copy = Join-Path $out ('tl-lock-' + $fx.name)
    Copy-Item $src $copy -Force
    $q = Start-Process $exe -ArgumentList @("`"$copy`"") -PassThru
    Start-Sleep -Milliseconds 1500
    Check ('write-open-' + $fx.name) (Try-WriteOpen $copy) 'decoder must not hold the file'
    if (-not $q.HasExited) { Stop-Process -Id $q.Id -Force }
    Start-Sleep -Milliseconds 200
    Remove-Item $copy -Force -ErrorAction SilentlyContinue
}

Remove-Item $pngA, $pngB, $pngC, $work, $tmp -Force -ErrorAction SilentlyContinue
Stop-Viewer

Write-Host ""
Write-Host ("RESULT={0}  (pass={1} fail={2})" -f ($(if ($fail -eq 0) { 'ok' } else { 'fail' })), $pass, $fail)
exit $(if ($fail -eq 0) { 0 } else { 1 })
