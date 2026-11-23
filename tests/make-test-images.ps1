# 生成测试图片：覆盖大图降采样、透明通道、多格式、EXIF 方向
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $root 'tests\images'
if (Test-Path $dir) { Get-ChildItem $dir | Remove-Item -Force } else { New-Item -ItemType Directory -Path $dir | Out-Null }

function New-Picture {
    param([int]$w, [int]$h, [string]$label, [bool]$grid = $true)

    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::ClearTypeGridFit

    $rect = [System.Drawing.Rectangle]::new(0, 0, $w, $h)
    $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 24, 60, 120),
        [System.Drawing.Color]::FromArgb(255, 210, 120, 40),
        35)
    $g.FillRectangle($brush, $rect)
    $brush.Dispose()

    if ($grid) {
        # 细密网格：用于肉眼判断缩放是否走样（摩尔纹 / 锯齿）
        $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(70, 255, 255, 255), [single]([math]::Max(1, $w / 1200)))
        $step = [int]([math]::Max(8, $w / 60))
        for ($x = 0; $x -lt $w; $x += $step) { $g.DrawLine($pen, $x, 0, $x, $h) }
        for ($y = 0; $y -lt $h; $y += $step) { $g.DrawLine($pen, 0, $y, $w, $y) }
        $pen.Dispose()
    }

    # 彩色圆点，检查颜色与几何
    $colors = @(
        [System.Drawing.Color]::FromArgb(255, 235, 80, 80),
        [System.Drawing.Color]::FromArgb(255, 80, 210, 120),
        [System.Drawing.Color]::FromArgb(255, 90, 150, 250),
        [System.Drawing.Color]::White)
    for ($i = 0; $i -lt 4; $i++) {
        $r = [single]($w * 0.05)
        $b = New-Object System.Drawing.SolidBrush($colors[$i])
        $g.FillEllipse($b, [single]($w * (0.12 + 0.22 * $i) - $r), [single]($h * 0.55 - $r), $r * 2, $r * 2)
        $b.Dispose()
    }

    $fSize = [single]([math]::Max(12, $w / 26))
    $font = New-Object System.Drawing.Font('Microsoft YaHei UI', $fSize, [System.Drawing.FontStyle]::Bold)
    $fmt = New-Object System.Drawing.StringFormat
    $fmt.Alignment = [System.Drawing.StringAlignment]::Center
    $labelBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(235, 255, 255, 255))
    $g.DrawString($label, $font, $labelBrush, ([System.Drawing.RectangleF]::new(0, [single]($h * 0.18), $w, [single]($fSize * 2))), $fmt)
    $sub = "{0} x {1}" -f $w, $h
    $g.DrawString($sub, $font, $labelBrush, ([System.Drawing.RectangleF]::new(0, [single]($h * 0.86), $w, [single]($fSize * 2))), $fmt)
    $labelBrush.Dispose()
    $fmt.Dispose()
    $font.Dispose()

    $g.Dispose()
    return $bmp
}

# 1. 大图 JPEG：检验缩小显示的质量与性能
$bmp = New-Picture -w 6000 -h 4000 -label 'BIG 6000x4000'
$bmp.Save((Join-Path $dir 'big.jpg'), [System.Drawing.Imaging.ImageFormat]::Jpeg)
$bmp.Dispose()

# 2. 带透明通道的 PNG
$bmp = New-Picture -w 1200 -h 800 -label 'ALPHA PNG'
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
$clear = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(0, 0, 0, 0))
$g.FillEllipse($clear, 200, 150, 500, 500)
$clear.Dispose()
$g.Dispose()
$bmp.Save((Join-Path $dir 'alpha.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()

# 3. 小尺寸 BMP
$bmp = New-Picture -w 320 -h 240 -label 'SMALL BMP'
$bmp.Save((Join-Path $dir 'small.bmp'), [System.Drawing.Imaging.ImageFormat]::Bmp)
$bmp.Dispose()

# 4. TIFF
$bmp = New-Picture -w 2400 -h 1600 -label 'TIFF'
$bmp.Save((Join-Path $dir 'photo.tif'), [System.Drawing.Imaging.ImageFormat]::Tiff)
$bmp.Dispose()

# 5. GIF
$bmp = New-Picture -w 640 -h 480 -label 'GIF'
$bmp.Save((Join-Path $dir 'flat.gif'), [System.Drawing.Imaging.ImageFormat]::Gif)
$bmp.Dispose()

# 6. 带 EXIF 方向标签（6 = 顺时针旋转 90°）的 JPEG
$bmp = New-Picture -w 900 -h 600 -label 'EXIF ROTATE'
try {
    $pi = [System.Runtime.Serialization.FormatterServices]::GetUninitializedObject([System.Drawing.Imaging.PropertyItem])
    $pi.Id = 274
    $pi.Type = 3
    $pi.Len = 2
    $pi.Value = [byte[]](0x06, 0x00)
    $bmp.SetPropertyItem($pi)
    $bmp.Save((Join-Path $dir 'rotated.jpg'), [System.Drawing.Imaging.ImageFormat]::Jpeg)
    Write-Output 'EXIF 方向图已生成（orientation=6）'
} catch {
    Write-Output ("EXIF 方向图生成失败: " + $_.Exception.Message)
    $bmp.Save((Join-Path $dir 'rotated.jpg'), [System.Drawing.Imaging.ImageFormat]::Jpeg)
}
$bmp.Dispose()

Get-ChildItem $dir | Sort-Object Name | Select-Object Name, @{N = 'KB'; E = { [math]::Round($_.Length / 1KB, 1) } } | Format-Table -AutoSize
