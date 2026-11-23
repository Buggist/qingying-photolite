# 生成 res\app.ico：多尺寸 PNG 封装的图标（Vista+ 支持）
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$icoPath = Join-Path $root 'res\app.ico'

function Add-RoundedRect {
    param(
        [System.Drawing.Drawing2D.GraphicsPath]$path,
        [System.Drawing.RectangleF]$rect,
        [single]$radius
    )
    $d = $radius * 2
    $path.AddArc($rect.X, $rect.Y, $d, $d, 180, 90)
    $path.AddArc($rect.Right - $d, $rect.Y, $d, $d, 270, 90)
    $path.AddArc($rect.Right - $d, $rect.Bottom - $d, $d, $d, 0, 90)
    $path.AddArc($rect.X, $rect.Bottom - $d, $d, $d, 90, 90)
    $path.CloseFigure()
}

function New-IconBitmap {
    param([int]$size)

    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = [single]$size
    $pad = [single]([math]::Max(0.5, $s * 0.03))
    $rect = New-Object System.Drawing.RectangleF($pad, $pad, ($s - 2 * $pad), ($s - 2 * $pad))

    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    Add-RoundedRect -path $path -rect $rect -radius ([single]($s * 0.22))

    $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $rect,
        [System.Drawing.Color]::FromArgb(255, 44, 48, 60),
        [System.Drawing.Color]::FromArgb(255, 18, 20, 26),
        90)
    $g.FillPath($brush, $path)
    $brush.Dispose()

    # 太阳
    $sunR = [single]([math]::Max(0.8, $s * 0.075))
    $sunBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 198, 108))
    $g.FillEllipse($sunBrush, [single]($s * 0.67 - $sunR), [single]($s * 0.27 - $sunR), $sunR * 2, $sunR * 2)
    $sunBrush.Dispose()

    # 远山
    $far = @(
        (New-Object System.Drawing.PointF([single]($s * 0.10), [single]($s * 0.79))),
        (New-Object System.Drawing.PointF([single]($s * 0.40), [single]($s * 0.43))),
        (New-Object System.Drawing.PointF([single]($s * 0.72), [single]($s * 0.79)))
    )
    $farBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 92, 138, 190))
    $g.FillPolygon($farBrush, [System.Drawing.PointF[]]$far)
    $farBrush.Dispose()

    # 近山
    $near = @(
        (New-Object System.Drawing.PointF([single]($s * 0.34), [single]($s * 0.85))),
        (New-Object System.Drawing.PointF([single]($s * 0.60), [single]($s * 0.52))),
        (New-Object System.Drawing.PointF([single]($s * 0.90), [single]($s * 0.85)))
    )
    $nearBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 232, 238, 246))
    $g.FillPolygon($nearBrush, [System.Drawing.PointF[]]$near)
    $nearBrush.Dispose()

    $g.Dispose()
    return $bmp
}

$sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
$images = @()
foreach ($sz in $sizes) {
    $bmp = New-IconBitmap -size $sz
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $images += [pscustomobject]@{ Size = $sz; Data = $ms.ToArray() }
    $ms.Dispose()
    $bmp.Dispose()
}

$fs = [System.IO.File]::Create($icoPath)
$bw = New-Object System.IO.BinaryWriter($fs)

# ICONDIR
$bw.Write([uint16]0)                 # reserved
$bw.Write([uint16]1)                 # type: icon
$bw.Write([uint16]$images.Count)

$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
    $dim = if ($img.Size -ge 256) { 0 } else { $img.Size }
    $bw.Write([byte]$dim)            # width
    $bw.Write([byte]$dim)            # height
    $bw.Write([byte]0)               # color count
    $bw.Write([byte]0)               # reserved
    $bw.Write([uint16]1)             # planes
    $bw.Write([uint16]32)            # bit count
    $bw.Write([uint32]$img.Data.Length)
    $bw.Write([uint32]$offset)
    $offset += $img.Data.Length
}

foreach ($img in $images) { $bw.Write($img.Data) }

$bw.Flush()
$bw.Close()
$fs.Close()

Write-Output "已生成: $icoPath"
Write-Output ("条目数: {0}，总大小: {1} 字节" -f $images.Count, (Get-Item $icoPath).Length)
