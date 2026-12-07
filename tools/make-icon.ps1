# Renders the WinIsland robot icon (black circle + robot) into res\island.ico
param([string]$Out = (Join-Path $PSScriptRoot "..\res\island.ico"))
Add-Type -AssemblyName System.Drawing

function New-RoundRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

function Render([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.Clear([System.Drawing.Color]::Transparent)
    $k = $size / 34.0
    $g.FillEllipse((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::Black)), 0, 0, $size - 0.5, $size - 0.5)
    $cx = 17 * $k; $cy = 18.5 * $k; $s = 1.05 * $k
    $text = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(245, 245, 247))
    $sub = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(152, 152, 159))
    $coral = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(217, 119, 87))
    $top = $cy - 4.5 * $s
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(152, 152, 159)), ([float](1.3 * $s))
    $g.DrawLine($pen, $cx, $top, $cx, $top - 3.6 * $s)
    $g.FillEllipse($coral, $cx - 2.1 * $s, $top - 6.8 * $s, 4.2 * $s, 4.2 * $s)
    $g.FillPath($sub, (New-RoundRect ($cx - 10.6 * $s) ($cy - 0.5 * $s) (2 * $s) (5 * $s) (0.8 * $s)))
    $g.FillPath($sub, (New-RoundRect ($cx + 8.6 * $s) ($cy - 0.5 * $s) (2 * $s) (5 * $s) (0.8 * $s)))
    $g.FillPath($text, (New-RoundRect ($cx - 9 * $s) $top (18 * $s) (13 * $s) (4.2 * $s)))
    $eye = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::Black)
    $ey = $cy + 2 * $s
    $g.FillPath($eye, (New-RoundRect ($cx - 5.4 * $s) ($ey - 2.1 * $s) (2.8 * $s) (4.2 * $s) (1.3 * $s)))
    $g.FillPath($eye, (New-RoundRect ($cx + 2.6 * $s) ($ey - 2.1 * $s) (2.8 * $s) (4.2 * $s) (1.3 * $s)))
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return ,$ms.ToArray()
}

$sizes = 16, 24, 32, 48, 64, 256
$images = foreach ($sz in $sizes) { ,(Render $sz) }
$fs = [System.IO.File]::Create((Resolve-Path -LiteralPath (Split-Path $Out)).Path + "\" + (Split-Path $Out -Leaf))
$w = New-Object System.IO.BinaryWriter $fs
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $sz = $sizes[$i]; $data = $images[$i]
    $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$data.Length); $w.Write([uint32]$offset)
    $offset += $data.Length
}
foreach ($data in $images) { $w.Write($data) }
$w.Close()
"Wrote $Out"
