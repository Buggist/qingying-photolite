# Hand-cursor art regression. Pure file checks: no mouse, no keyboard, no window.
# Source of truth is art\hand-open-32.png / art\hand-grab-32.png (user's hand-drawn
# 32x32 pixel art, standardised by tools\cursor_standardize.py). checks:
# 1) art source files exist
# 2) both art files pass tools\cursor_png2mask.py (black / white / transparent only, no hollow hand)
# 3) the tables inside src\cursors.cpp match art\*.png pixel for pixel
# 4) both frames are aligned: bottom row identical, wrist centre on the hotspot column
# 5) hotspot sits on the palm (h * 22 / 32)
# 6) a hollow (outline-only) image is rejected with exit code 2
# 7) --fill-holes restores exactly the original matrix
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
$culture = [System.Globalization.CultureInfo]::InvariantCulture
[System.Threading.Thread]::CurrentThread.CurrentCulture = $culture

$root = Split-Path -Parent $PSScriptRoot
# python：优先用 $env:PYTHON 或 PATH 里的 python
$py = if ($env:PYTHON) { $env:PYTHON } else { (Get-Command python -ErrorAction SilentlyContinue).Source }
if (-not $py) { Write-Host 'FAIL  python-not-found  （装个 python 或设 $env:PYTHON）'; exit 1 }
if (-not (Test-Path $py)) { Write-Host "FAIL  python-not-found  $py"; exit 1 }
$env:PYTHONIOENCODING = 'utf-8'
$mask = Join-Path $root 'tools\cursor_png2mask.py'
$src = Join-Path $root 'src\cursors.cpp'
$out = Join-Path $root 'tests\out'
$artOpen = Join-Path $root 'art\hand-open-32.png'
$artGrab = Join-Path $root 'art\hand-grab-32.png'

$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) { Write-Host ("PASS  {0}  {1}" -f $name, $detail) }
    else { Write-Host ("FAIL  {0}  {1}" -f $name, $detail); $script:fail++ }
}

# ---- 1) art sources
Check 'art-present' ((Test-Path $artOpen) -and (Test-Path $artGrab)) `
    ("open={0} grab={1}" -f (Test-Path $artOpen), (Test-Path $artGrab))

# ---- 2) both images pass validation
$m1 = Join-Path $out 'test-cursorart-open.txt'
$m2 = Join-Path $out 'test-cursorart-grab.txt'
& $py $mask $artOpen --name kArtOpen32 --matrix-out $m1 *> $null
$e1 = $LASTEXITCODE
& $py $mask $artGrab --name kArtGrab32 --matrix-out $m2 *> $null
$e2 = $LASTEXITCODE
Check 'images-validate' ($e1 -eq 0 -and $e2 -eq 0) "open=$e1 grab=$e2"

# ---- 3) cursors.cpp tables == art
function Strip-Num([string]$line) { return ($line -replace '^\s*\d+\s+', '') }
$open = @(Get-Content $m1 -Encoding UTF8 | ForEach-Object { Strip-Num $_ })
$grab = @(Get-Content $m2 -Encoding UTF8 | ForEach-Object { Strip-Num $_ })
$toolRows = $open + $grab

$code = Get-Content $src -Encoding UTF8 -Raw
$codeRows = @()
foreach ($m in [regex]::Matches($code, '"([.#+]{32})",')) { $codeRows += $m.Groups[1].Value }
Check 'tables-in-sync' (($codeRows.Count -eq 64) -and (($codeRows -join '') -eq ($toolRows -join ''))) `
    "cpp=$($codeRows.Count) rows, art=$($toolRows.Count) rows"

# ---- 4) frame alignment: same bottom row and the same wrist centre
# The wrist band is a fixed 6 rows (24..29) so this does not depend on the silhouette height:
# the fist is 9 rows shorter on top, but its wrist must sit exactly where the open hand's does.
function BottomRow($rows) {
    for ($y = 31; $y -ge 0; $y--) { if ($rows[$y] -match '[#+]') { return $y } }
    return -1
}
function WristCentre($rows) {
    $xs = @()
    for ($y = 24; $y -le 29; $y++) {
        for ($x = 0; $x -lt 32; $x++) {
            if ($rows[$y][$x] -ne '.') { $xs += $x }
        }
    }
    if ($xs.Count -eq 0) { return -1 }
    return (($xs | Measure-Object -Minimum).Minimum + ($xs | Measure-Object -Maximum).Maximum) / 2.0
}
$bOpen = BottomRow $open
$bGrab = BottomRow $grab
$cOpen = WristCentre $open
$cGrab = WristCentre $grab
$aligned = ($bOpen -eq $bGrab) -and ([Math]::Abs($cOpen - $cGrab) -le 0.5) -and `
           ($cOpen -ge 15) -and ($cOpen -le 18)
Check 'frames-aligned' $aligned `
    ("bottom open={0} grab={1}; wrist centre open={2} grab={3} (want equal, 15..18)" -f $bOpen, $bGrab, $cOpen, $cGrab)

# ---- 5) hotspot on the palm
Check 'hotspot-palm' ($code -match 'h \* 22 / 32') 'h * 22 / 32'

# ---- 6) hollow image rejected
$hollow = Join-Path $out 'test-cursorart-hollow.png'
& $py -c @"
from PIL import Image
import numpy as np
a = np.array(Image.open(r'$artOpen').convert('RGBA'))
white = (a[:,:,3] > 0) & (a[:,:,0] > 128)
a[white] = (0, 0, 0, 0)
Image.fromarray(a, 'RGBA').save(r'$hollow')
"@ *> $null
$before = $LASTEXITCODE
& $py $mask $hollow --name kArtOpen32 *> $null
$eH = $LASTEXITCODE
Check 'hollow-rejected' ($before -eq 0 -and $eH -eq 2) "make=$before check=$eH"

# ---- 7) --fill-holes restores the original matrix
$fixed = Join-Path $out 'test-cursorart-hollow-fixed.txt'
& $py $mask $hollow --name kArtOpen32 --fill-holes --matrix-out $fixed *> $null
$eF = $LASTEXITCODE
$fixRows = @(Get-Content $fixed -Encoding UTF8 | ForEach-Object { Strip-Num $_ })
Check 'fill-holes-roundtrip' ($eF -eq 0 -and (($fixRows -join '') -eq ($open -join ''))) "exit=$eF"

if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
