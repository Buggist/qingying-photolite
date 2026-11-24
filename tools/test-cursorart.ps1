# Hand-cursor art regression. Pure file checks: no mouse, no keyboard, no window.
# 1) tools\cursor_art.py runs and produces both 32x32 PNGs
# 2) both PNGs pass tools\cursor_png2mask.py (black/white/transparent only)
# 3) the tables inside src\cursors.cpp match the generator output pixel for pixel
# 4) thumb rows are identical between open and grab (grab = same thumb, curled fingers)
# 5) a hollow (outline-only) image is rejected with exit code 2
# 6) --fill-holes restores exactly the original matrix
# ASCII only (PowerShell 5.1 reads .ps1 as ANSI without BOM).

$ErrorActionPreference = 'Stop'
$culture = [System.Globalization.CultureInfo]::InvariantCulture
[System.Threading.Thread]::CurrentThread.CurrentCulture = $culture

$root = Split-Path -Parent $PSScriptRoot
$py = 'C:\Users\Administrator\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe'
if (-not (Test-Path $py)) { Write-Host "FAIL  python-not-found  $py"; exit 1 }
$env:PYTHONIOENCODING = 'utf-8'
$art = Join-Path $root 'tools\cursor_art.py'
$mask = Join-Path $root 'tools\cursor_png2mask.py'
$src = Join-Path $root 'src\cursors.cpp'
$out = Join-Path $root 'tests\out'

$fail = 0
function Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) { Write-Host ("PASS  {0}  {1}" -f $name, $detail) }
    else { Write-Host ("FAIL  {0}  {1}" -f $name, $detail); $script:fail++ }
}

# ---- 1) generator
& $py $art --out $out *> $null
$genOk = ($LASTEXITCODE -eq 0)
$pngOpen = Join-Path $out 'art-open-32.png'
$pngGrab = Join-Path $out 'art-grab-32.png'
Check 'generator-runs' ($genOk -and (Test-Path $pngOpen) -and (Test-Path $pngGrab)) "exit=$LASTEXITCODE"

# ---- 2) both images pass validation
$m1 = Join-Path $out 'test-cursorart-open.txt'
$m2 = Join-Path $out 'test-cursorart-grab.txt'
& $py $mask $pngOpen --name kArtOpen32 --matrix-out $m1 *> $null
$e1 = $LASTEXITCODE
& $py $mask $pngGrab --name kArtGrab32 --matrix-out $m2 *> $null
$e2 = $LASTEXITCODE
Check 'images-validate' ($e1 -eq 0 -and $e2 -eq 0) "open=$e1 grab=$e2"

# ---- 3) cursors.cpp tables == generator output
function Strip-Num([string]$line) { return ($line -replace '^\s*\d+\s+', '') }
$toolRows = @()
$toolRows += (Get-Content $m1 -Encoding UTF8 | ForEach-Object { Strip-Num $_ })
$toolRows += (Get-Content $m2 -Encoding UTF8 | ForEach-Object { Strip-Num $_ })

$code = Get-Content $src -Encoding UTF8 -Raw
$codeRows = @()
foreach ($m in [regex]::Matches($code, '"([.#+]{32})",')) { $codeRows += $m.Groups[1].Value }
Check 'tables-in-sync' (($codeRows.Count -eq 64) -and (($codeRows -join '') -eq ($toolRows -join ''))) `
    "cpp=$($codeRows.Count) rows, png=$($toolRows.Count) rows"

# ---- 4) thumb identical between the two hands
# Below the fingers the only thing left of the palm (x <= 10) is the thumb, so rows 12..26
# of columns 0..10 must be byte-identical: "grab = same thumb, only the fingers curl".
$open = $toolRows[0..31]
$grab = $toolRows[32..63]
$diff = @()
for ($y = 12; $y -le 26; $y++) {
    $a = $open[$y].Substring(0, 11)
    $b = $grab[$y].Substring(0, 11)
    if ($a -ne $b) { $diff += ("y{0}: {1} vs {2}" -f $y, $a, $b) }
}
Check 'thumb-identical' ($diff.Count -eq 0) ($(if ($diff.Count) { $diff -join '; ' } else { 'rows 12..26, cols 0..10' }))

# ---- 5) hollow image rejected
$hollow = Join-Path $out 'test-cursorart-hollow.png'
& $py -c @"
from PIL import Image
import numpy as np, sys
a = np.array(Image.open(r'$pngOpen').convert('RGBA'))
white = (a[:,:,3] > 0) & (a[:,:,0] > 128)
a[white] = (0, 0, 0, 0)
Image.fromarray(a, 'RGBA').save(r'$hollow')
print(int(white.sum()))
"@ *> $null
$before = $LASTEXITCODE
& $py $mask $hollow --name kArtOpen32 *> $null
$eH = $LASTEXITCODE
Check 'hollow-rejected' ($before -eq 0 -and $eH -eq 2) "make=$before check=$eH"

# ---- 6) --fill-holes restores the original matrix
$fixed = Join-Path $out 'test-cursorart-hollow-fixed.txt'
& $py $mask $hollow --name kArtOpen32 --fill-holes --matrix-out $fixed *> $null
$eF = $LASTEXITCODE
$fixRows = @(Get-Content $fixed -Encoding UTF8 | ForEach-Object { Strip-Num $_ })
Check 'fill-holes-roundtrip' ($eF -eq 0 -and (($fixRows -join '') -eq ($open -join ''))) "exit=$eF"

if ($fail -eq 0) { Write-Host 'RESULT=ok' } else { Write-Host "RESULT=fail($fail)"; exit 1 }
