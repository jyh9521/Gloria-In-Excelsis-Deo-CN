param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria",
    [string]$OrigDataDir = ""
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

$repoRoot    = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$assetDir    = Join-Path $repoRoot "assets"
$origBmpDir  = Join-Path $repoRoot "work\orig_bmp"
$outData     = Join-Path $repoRoot "build\full_patch\data"
New-Item -ItemType Directory -Force -Path $assetDir, $outData | Out-Null

if (-not $OrigDataDir) { $OrigDataDir = Join-Path $repoRoot "work\orig_game\data" }
# Always draw on ORIGINAL images: pristine CD2 extraction, work\orig_bmp, then the installer's backup, then data\
function Resolve-OrigBmp([string]$name) {
    foreach ($p in @((Join-Path $OrigDataDir $name), (Join-Path $origBmpDir $name), (Join-Path $GameDir "backup_orig_data\$name"))) {
        if (Test-Path $p) { return $p }
    }
    return (Join-Path $GameDir "data\$name")
}

# Load SIL OFL 1.1 open-source Chinese font (LXGW WenKai Mono GB Screen) if present
$pfc = New-Object System.Drawing.Text.PrivateFontCollection
$fontFile = Join-Path $assetDir "LXGWWenKaiMonoGBScreen.ttf"
$customFamily = $null
if (Test-Path $fontFile) {
    $pfc.AddFontFile($fontFile)
    $customFamily = $pfc.Families[0]
}
function New-MenuFont([float]$size, [System.Drawing.FontStyle]$style) {
    if ($customFamily) {
        return New-Object System.Drawing.Font($customFamily, $size, $style)
    }
    return New-Object System.Drawing.Font("Microsoft YaHei", $size, $style)
}

# 1. Prepare transparent-background Chinese logo PNG from generated logo_cn_src.jpg
$srcLogoJpg = Join-Path $assetDir "logo_cn_src.jpg"
if (-not (Test-Path $srcLogoJpg)) {
    throw "Source logo not found at $srcLogoJpg"
}

$logoSrc = New-Object System.Drawing.Bitmap($srcLogoJpg)
$minX = $logoSrc.Width; $minY = $logoSrc.Height; $maxX = 0; $maxY = 0
for ($y = 0; $y -lt $logoSrc.Height; $y += 2) {
    for ($x = 0; $x -lt $logoSrc.Width; $x += 2) {
        $c = $logoSrc.GetPixel($x, $y)
        if ($c.R -gt 24 -or $c.G -gt 24 -or $c.B -gt 24) {
            if ($x -lt $minX) { $minX = $x }
            if ($y -lt $minY) { $minY = $y }
            if ($x -gt $maxX) { $maxX = $x }
            if ($y -gt $maxY) { $maxY = $y }
        }
    }
}
$pad = 8
$minX = [Math]::Max(0, $minX - $pad); $minY = [Math]::Max(0, $minY - $pad)
$maxX = [Math]::Min($logoSrc.Width - 1, $maxX + $pad); $maxY = [Math]::Min($logoSrc.Height - 1, $maxY + $pad)
$cw = $maxX - $minX + 1; $ch = $maxY - $minY + 1

$crop = New-Object System.Drawing.Bitmap($cw, $ch, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$visited = New-Object 'bool[,]' $cw, $ch
$q = New-Object System.Collections.Generic.Queue[System.Drawing.Point]

for ($x = 0; $x -lt $cw; $x++) {
    $q.Enqueue([System.Drawing.Point]::new($x, 0))
    $q.Enqueue([System.Drawing.Point]::new($x, $ch - 1))
}
for ($y = 0; $y -lt $ch; $y++) {
    $q.Enqueue([System.Drawing.Point]::new(0, $y))
    $q.Enqueue([System.Drawing.Point]::new(($cw - 1), $y))
}

$isBg = New-Object 'bool[,]' $cw, $ch
$dx = @(1, -1, 0, 0)
$dy = @(0, 0, 1, -1)
while ($q.Count -gt 0) {
    $pt = $q.Dequeue()
    if ($visited[$pt.X, $pt.Y]) { continue }
    $visited[$pt.X, $pt.Y] = $true
    $c = $logoSrc.GetPixel($minX + $pt.X, $minY + $pt.Y)
    $lum = [Math]::Max($c.R, [Math]::Max($c.G, $c.B))
    if ($lum -le 58) {
        $isBg[$pt.X, $pt.Y] = $true
        for ($d = 0; $d -lt 4; $d++) {
            $nx = $pt.X + $dx[$d]; $ny = $pt.Y + $dy[$d]
            if ($nx -ge 0 -and $nx -lt $cw -and $ny -ge 0 -and $ny -lt $ch -and -not $visited[$nx, $ny]) {
                $q.Enqueue([System.Drawing.Point]::new($nx, $ny))
            }
        }
    }
}

for ($y = 0; $y -lt $ch; $y++) {
    for ($x = 0; $x -lt $cw; $x++) {
        $c = $logoSrc.GetPixel($minX + $x, $minY + $y)
        if ($isBg[$x, $y]) {
            $crop.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(0, 0, 0, 0))
        } else {
            $lum = [Math]::Max($c.R, [Math]::Max($c.G, $c.B))
            $nearBg = $false
            for ($oy = -2; $oy -le 2 -and -not $nearBg; $oy++) {
                for ($ox = -2; $ox -le 2 -and -not $nearBg; $ox++) {
                    $nx = $x + $ox; $ny = $y + $oy
                    if ($nx -ge 0 -and $nx -lt $cw -and $ny -ge 0 -and $ny -lt $ch -and $isBg[$nx, $ny]) {
                        $nearBg = $true
                    }
                }
            }
            if ($nearBg -and $lum -le 105) {
                $a = [Math]::Max(0, [Math]::Min(255, [int](($lum - 45) * 4.25)))
                $crop.SetPixel($x, $y, [System.Drawing.Color]::FromArgb($a, $c.R, $c.G, $c.B))
            } else {
                $crop.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $c.R, $c.G, $c.B))
            }
        }
    }
}
$logoSrc.Dispose()
$logoPngPath = Join-Path $assetDir "logo_cn_alpha.png"
$crop.Save($logoPngPath, [System.Drawing.Imaging.ImageFormat]::Png)
Write-Host "[OK] Built transparent Chinese logo ($($cw)x$($ch)) -> $logoPngPath"

# Helper: draw crisp outlined text in 24-bit true color
function Draw-MenuText([System.Drawing.Graphics]$g, [string]$text, [float]$x, [float]$y, [float]$w, [float]$h, [bool]$isRight, [bool]$isBright) {
    $font = New-MenuFont 9.5 ([System.Drawing.FontStyle]::Regular)
    $sf = New-Object System.Drawing.StringFormat
    $sf.Alignment = if ($isRight) { [System.Drawing.StringAlignment]::Far } else { [System.Drawing.StringAlignment]::Near }
    $sf.LineAlignment = [System.Drawing.StringAlignment]::Near
    $outlineBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(230, 0, 0, 0))
    $fgColor = if ($isBright) { [System.Drawing.Color]::FromArgb(255, 255, 250, 240) } else { [System.Drawing.Color]::FromArgb(215, 200, 195, 205) }
    $fgBrush = New-Object System.Drawing.SolidBrush($fgColor)
    foreach ($ox in @(-1, 0, 1)) {
        foreach ($oy in @(-1, 0, 1)) {
            if ($ox -ne 0 -or $oy -ne 0) {
                $r2 = New-Object System.Drawing.RectangleF(($x + $ox), ($y + $oy), $w, $h)
                $g.DrawString($text, $font, $outlineBrush, $r2, $sf)
            }
        }
    }
    $rect = New-Object System.Drawing.RectangleF($x, $y, $w, $h)
    $g.DrawString($text, $font, $fgBrush, $rect, $sf)
    $outlineBrush.Dispose(); $fgBrush.Dispose(); $font.Dispose(); $sf.Dispose()
}

# 2. Localize menu_back.bmp (24-bit true color)
$origBack = New-Object System.Drawing.Bitmap((Resolve-OrigBmp "menu_back.bmp"))
$newBack  = New-Object System.Drawing.Bitmap($origBack.Width, $origBack.Height, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$gb = [System.Drawing.Graphics]::FromImage($newBack)
$gb.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$gb.DrawImage($origBack, 0, 0, $origBack.Width, $origBack.Height)
# Feather-inpaint the bottom-right corner using surrounding dark-red drapery pixels (no hard rectangular box)
for ($y = 420; $y -lt 480; $y++) {
    $vy = if ($y -lt 432) { ($y - 420) / 12.0 } else { 1.0 }
    for ($x = 424; $x -lt 640; $x++) {
        $vx = if ($x -lt 440) { ($x - 424) / 16.0 } else { 1.0 }
        $t = [Math]::Min($vx, $vy)
        if ($t -gt 0) {
            $refX = $origBack.GetPixel(420, $y)
            $refY = $origBack.GetPixel($x, 418)
            $origPx = $origBack.GetPixel($x, $y)
            $bgR = [int](($refX.R + $refY.R) / 2)
            $bgG = [int](($refX.G + $refY.G) / 2)
            $bgB = [int](($refX.B + $refY.B) / 2)
            $r = [int]($origPx.R * (1.0 - $t) + $bgR * $t)
            $g = [int]($origPx.G * (1.0 - $t) + $bgG * $t)
            $b = [int]($origPx.B * (1.0 - $t) + $bgB * $t)
            $newBack.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $r, $g, $b))
        }
    }
}
$gb.DrawImage($crop, 434, 424, 198, 52)
$gb.Dispose()
$newBack.Save((Join-Path $outData "menu_back.bmp"), [System.Drawing.Imaging.ImageFormat]::Bmp)
Write-Host "[OK] Built 24-bit localized menu_back.bmp"

# 3. Localize menu_off.bmp and menu_on.bmp (24-bit true color)
foreach ($variant in @(@{Name='menu_off.bmp'; Bright=$false}, @{Name='menu_on.bmp'; Bright=$true})) {
    $orig = New-Object System.Drawing.Bitmap((Resolve-OrigBmp $variant.Name))
    $out  = New-Object System.Drawing.Bitmap($orig.Width, $orig.Height, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($out)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    $g.DrawImage($orig, 0, 0, $orig.Width, $orig.Height)

    $srcTop = New-Object System.Drawing.Rectangle(55, 4, 535, 118)
    $g.DrawImage($origBack, $srcTop, $srcTop, [System.Drawing.GraphicsUnit]::Pixel)
    $g.DrawImage($crop, 88, 10, 464, 112)

    $boxes = @(
        @{ R = [System.Drawing.Rectangle]::new(6,   168, 224, 52); Right = $false; UseBack = $true;  Text = "开始新的游戏`n若此前已有存档，`n将从最新存档继续游玩。" },
        @{ R = [System.Drawing.Rectangle]::new(412, 168, 222, 52); Right = $true;  UseBack = $true;  Text = "读取指定的存档数据`n若此前没有保存过游戏，`n则无法使用此功能。" },
        @{ R = [System.Drawing.Rectangle]::new(6,   292, 224, 52); Right = $false; UseBack = $true;  Text = "对游戏的画面、音效，`n以及操作方式与难度等`n各项设置进行调整。" },
        @{ R = [System.Drawing.Rectangle]::new(412, 292, 222, 52); Right = $true;  UseBack = $true;  Text = "查看参与本作制作项目的`n各部门制作人员名单`n以及其他寄语信息" },
        @{ R = [System.Drawing.Rectangle]::new(6,   422, 224, 28); Right = $false; UseBack = $true;  Text = "查看游戏中隐藏的奖励要素" },
        @{ R = [System.Drawing.Rectangle]::new(430, 422, 204, 28); Right = $true;  UseBack = $false; Text = "退出游戏" }
    )
    $barAlpha = if ($variant.Bright) { 145 } else { 95 }
    $barBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb($barAlpha, 12, 8, 16))
    $exitBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(225, 22, 14, 22))
    foreach ($b in $boxes) {
        if ($b.UseBack) {
            $g.DrawImage($origBack, $b.R, $b.R, [System.Drawing.GraphicsUnit]::Pixel)
            $g.FillRectangle($barBrush, $b.R)
        } else {
            $g.FillRectangle($exitBrush, $b.R)
        }
        Draw-MenuText $g $b.Text ($b.R.X + 2) ($b.R.Y + 2) ($b.R.Width - 4) $b.R.Height $b.Right $variant.Bright
    }
    $exitBrush.Dispose()
    $barBrush.Dispose()
    $g.Dispose()
    $orig.Dispose()
    $out.Save((Join-Path $outData $variant.Name), [System.Drawing.Imaging.ImageFormat]::Bmp)
    $out.Dispose()
    Write-Host "[OK] Built 24-bit localized $($variant.Name)"
}
$origBack.Dispose()
$newBack.Dispose()

# 4. Localize batlmenu.bmp (24-bit true color)
# Layout:
#   x=0..191,   y=0..404 (9 rows x 45px): Unselected battle commands (View/Move/Attack/Slash/Defence/Magic/Ability/Item/Option)
#   x=192..383, y=0..404 (9 rows x 45px): Selected/highlighted battle commands (bright white + cyan glow + light streak)
#   x=384..583, y=0..107: End Turn (active & dim)
#   x=384..433, y=120..269: 견제/반격/방어 labels left of icons
$origBat = New-Object System.Drawing.Bitmap((Resolve-OrigBmp "batlmenu.bmp"))
$newBat  = New-Object System.Drawing.Bitmap($origBat.Width, $origBat.Height, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$gbat = [System.Drawing.Graphics]::FromImage($newBat)
$gbat.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
$gbat.SmoothingMode     = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$gbat.DrawImage($origBat, 0, 0, $origBat.Width, $origBat.Height)

$blk = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::Black)
$gbat.FillRectangle($blk, 0,   0,   384, 412)
$gbat.FillRectangle($blk, 384, 0,   200, 108)
$gbat.FillRectangle($blk, 384, 120, 50,  150)

function Draw-GlowLabel([System.Drawing.Graphics]$g, [string]$txt, [float]$x, [float]$y, [float]$sz, [System.Drawing.Color]$fg, [System.Drawing.Color]$glow) {
    $f = New-MenuFont $sz ([System.Drawing.FontStyle]::Bold)
    $gb2 = New-Object System.Drawing.SolidBrush($glow)
    $fb2 = New-Object System.Drawing.SolidBrush($fg)
    foreach ($ox in @(-1, 0, 1)) {
        foreach ($oy in @(-1, 0, 1)) {
            if ($ox -ne 0 -or $oy -ne 0) { $g.DrawString($txt, $f, $gb2, ($x + $ox), ($y + $oy)) }
        }
    }
    $g.DrawString($txt, $f, $fb2, $x, $y)
    $gb2.Dispose(); $fb2.Dispose(); $f.Dispose()
}

# Draw 9 main battle commands in italic calligraphy-glow style matching the original English menu
$battleCmds = @("查看", "移动", "攻击", "剑技", "防御", "魔法", "特技", "道具", "选项")
$cmdFont = New-MenuFont 23 ([System.Drawing.FontStyle]::Bold)
$sfCmd = New-Object System.Drawing.StringFormat
$sfCmd.Alignment = [System.Drawing.StringAlignment]::Center
$sfCmd.LineAlignment = [System.Drawing.StringAlignment]::Center

$fgNorm   = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(245, 245, 248, 255))
$glowNorm = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(75, 210, 220, 245))
$fgSel    = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 255, 255))
$glowSel1 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(55, 70, 215, 255))
$glowSel2 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(130, 160, 245, 255))

for ($idx = 0; $idx -lt $battleCmds.Count; $idx++) {
    $label = $battleCmds[$idx]
    $cy = $idx * 45 + 22.5

    # Slight artistic slant (-10 deg) matching original cursive aesthetic
    foreach ($colIdx in @(0, 1)) {
        $cx = if ($colIdx -eq 0) { 96.0 } else { 288.0 }
        $st = $gbat.Save()
        $gbat.TranslateTransform($cx, $cy)
        $m = New-Object System.Drawing.Drawing2D.Matrix
        $m.Shear(-0.18, 0.0)
        $gbat.MultiplyTransform($m)
        $m.Dispose()
        $rc = New-Object System.Drawing.RectangleF(-92, -22, 184, 44)
        if ($colIdx -eq 0) {
            foreach ($r in @(-2, 0, 2)) {
                foreach ($c2 in @(-2, 0, 2)) {
                    if ($r -ne 0 -or $c2 -ne 0) {
                        $rcG = New-Object System.Drawing.RectangleF((-92 + $c2), (-22 + $r), 184, 44)
                        $gbat.DrawString($label, $cmdFont, $glowNorm, $rcG, $sfCmd)
                    }
                }
            }
            $gbat.DrawString($label, $cmdFont, $fgNorm, $rc, $sfCmd)
        } else {
            # Horizontal cyan highlight streak across selected item
            $streakRect = New-Object System.Drawing.Rectangle(-88, -3, 176, 6)
            $streakBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
                $streakRect,
                [System.Drawing.Color]::FromArgb(15, 80, 220, 255),
                [System.Drawing.Color]::FromArgb(180, 170, 245, 255),
                [System.Drawing.Drawing2D.LinearGradientMode]::Horizontal)
            $gbat.FillRectangle($streakBrush, $streakRect)
            $streakBrush.Dispose()

            for ($oy = -3; $oy -le 3; $oy += 1) {
                for ($ox = -3; $ox -le 3; $ox += 1) {
                    if ($ox -ne 0 -or $oy -ne 0) {
                        $bUse = if ([Math]::Abs($ox) -le 1 -and [Math]::Abs($oy) -le 1) { $glowSel2 } else { $glowSel1 }
                        $rcG = New-Object System.Drawing.RectangleF((-92 + $ox), (-22 + $oy), 184, 44)
                        $gbat.DrawString($label, $cmdFont, $bUse, $rcG, $sfCmd)
                    }
                }
            }
            $gbat.DrawString($label, $cmdFont, $fgSel, $rc, $sfCmd)
        }
        $gbat.Restore($st)
    }
}
$cmdFont.Dispose(); $sfCmd.Dispose()
$fgNorm.Dispose(); $glowNorm.Dispose(); $fgSel.Dispose(); $glowSel1.Dispose(); $glowSel2.Dispose()

Draw-GlowLabel $gbat "结束回合" 392 14  20 ([System.Drawing.Color]::White) ([System.Drawing.Color]::FromArgb(140, 220, 220, 180))
Draw-GlowLabel $gbat "结束回合" 392 64  20 ([System.Drawing.Color]::FromArgb(140, 140, 140)) ([System.Drawing.Color]::FromArgb(90, 90, 90))
Draw-GlowLabel $gbat "牵制"    386 128 14 ([System.Drawing.Color]::White) ([System.Drawing.Color]::FromArgb(120, 200, 200, 170))
Draw-GlowLabel $gbat "反击"    386 184 14 ([System.Drawing.Color]::White) ([System.Drawing.Color]::FromArgb(120, 200, 200, 170))
Draw-GlowLabel $gbat "防御"    386 240 14 ([System.Drawing.Color]::White) ([System.Drawing.Color]::FromArgb(120, 200, 200, 170))

$blk.Dispose()
$gbat.Dispose()
$origBat.Dispose()
$newBat.Save((Join-Path $outData "batlmenu.bmp"), [System.Drawing.Imaging.ImageFormat]::Bmp)
$newBat.Dispose()
Write-Host "[OK] Built 24-bit localized batlmenu.bmp"

# Helper: save JPEG at high quality (92)
$jpgCodec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' } | Select-Object -First 1
$jpgParams = New-Object System.Drawing.Imaging.EncoderParameters(1)
$jpgParams.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter([System.Drawing.Imaging.Encoder]::Quality, [long]92)

function Save-24BitBmp([System.Drawing.Image]$srcImg, [int]$w, [int]$h, [string]$dstPath) {
    $bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.DrawImage($srcImg, 0, 0, $w, $h)
    $g.Dispose()
    $bmp.Save($dstPath, [System.Drawing.Imaging.ImageFormat]::Bmp)
    $bmp.Dispose()
}

# 5. World Map: neto6.bmp & neto1.bmp (with central magic-ring delta preserved)
$neto6SrcPath = Join-Path $assetDir "neto6_cn.jpg"
if (Test-Path $neto6SrcPath) {
    $n6Img = [System.Drawing.Image]::FromFile($neto6SrcPath)
    $n6Bmp = New-Object System.Drawing.Bitmap(640, 480, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $gn6 = [System.Drawing.Graphics]::FromImage($n6Bmp)
    $gn6.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gn6.DrawImage($n6Img, 0, 0, 640, 480)
    $gn6.Dispose()
    $n6Img.Dispose()
    $n6Bmp.Save((Join-Path $outData "neto6.bmp"), [System.Drawing.Imaging.ImageFormat]::Bmp)
    Write-Host "[OK] Built 24-bit localized neto6.bmp"

    # Build neto1.bmp by adding magic-ring glow delta (orig neto1 - orig neto6) onto localized neto6
    $origN1Path = Resolve-OrigBmp "neto1.bmp"
    $origN6Path = Resolve-OrigBmp "neto6.bmp"
    if ((Test-Path $origN1Path) -and (Test-Path $origN6Path)) {
        $origN1 = New-Object System.Drawing.Bitmap($origN1Path)
        $origN6 = New-Object System.Drawing.Bitmap($origN6Path)
        $n1Bmp  = New-Object System.Drawing.Bitmap($n6Bmp)
        for ($y = 60; $y -lt 430; $y++) {
            for ($x = 120; $x -lt 520; $x++) {
                $p1 = $origN1.GetPixel($x, $y)
                $p6 = $origN6.GetPixel($x, $y)
                $dr = [int]$p1.R - [int]$p6.R
                $dg = [int]$p1.G - [int]$p6.G
                $db = [int]$p1.B - [int]$p6.B
                if ($dr + $dg + $db -gt 12) {
                    $base = $n6Bmp.GetPixel($x, $y)
                    $r = [Math]::Min(255, [Math]::Max(0, [int]$base.R + $dr))
                    $g = [Math]::Min(255, [Math]::Max(0, [int]$base.G + $dg))
                    $b = [Math]::Min(255, [Math]::Max(0, [int]$base.B + $db))
                    $n1Bmp.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $r, $g, $b))
                }
            }
        }
        $n1Bmp.Save((Join-Path $outData "neto1.bmp"), [System.Drawing.Imaging.ImageFormat]::Bmp)
        $n1Bmp.Dispose(); $origN1.Dispose(); $origN6.Dispose()
        Write-Host "[OK] Built 24-bit localized neto1.bmp"
    }
    $n6Bmp.Dispose()
}

# 6. UI / Event Cards: cookbmp.bmp, gameover.bmp, TEAMSNG.BMP
foreach ($uiCard in @(
    @{ Src = "cookbmp_cn.jpg";  Dst = "cookbmp.bmp" },
    @{ Src = "gameover_cn.jpg"; Dst = "gameover.bmp" },
    @{ Src = "teamsng_cn.jpg";  Dst = "TEAMSNG.BMP" }
)) {
    $sp = Join-Path $assetDir $uiCard.Src
    if (Test-Path $sp) {
        $im = [System.Drawing.Image]::FromFile($sp)
        Save-24BitBmp $im 640 480 (Join-Path $outData $uiCard.Dst)
        $im.Dispose()
        Write-Host "[OK] Built 24-bit localized $($uiCard.Dst)"
    }
}

# 7. developer.bmp & developer.jpg (replace Korean logo + committee line cleanly)
$devSrcPath = Resolve-OrigBmp "developer.bmp"
if (Test-Path $devSrcPath) {
    $devOrig = New-Object System.Drawing.Bitmap($devSrcPath)
    $devOut  = New-Object System.Drawing.Bitmap(640, 480, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $gd = [System.Drawing.Graphics]::FromImage($devOut)
    $gd.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gd.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    $gd.DrawImage($devOrig, 0, 0, 640, 480)
    # Cover old Korean logo & committee text band softly with vertical flare blend
    for ($y = 165; $y -lt 268; $y++) {
        $t = if ($y -lt 180) { ($y - 165) / 15.0 } elseif ($y -gt 253) { (268 - $y) / 15.0 } else { 1.0 }
        for ($x = 150; $x -lt 490; $x++) {
            $topPx = $devOrig.GetPixel($x, 160)
            $botPx = $devOrig.GetPixel($x, 272)
            $u = ($y - 160) / 112.0
            $bgR = [int]($topPx.R * (1.0 - $u) + $botPx.R * $u)
            $bgG = [int]($topPx.G * (1.0 - $u) + $botPx.G * $u)
            $bgB = [int]($topPx.B * (1.0 - $u) + $botPx.B * $u)
            $op = $devOrig.GetPixel($x, $y)
            $r = [int]($op.R * (1.0 - $t) + $bgR * $t)
            $g = [int]($op.G * (1.0 - $t) + $bgG * $t)
            $b = [int]($op.B * (1.0 - $t) + $bgB * $t)
            $devOut.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $r, $g, $b))
        }
    }
    $gd.DrawImage($crop, 200, 162, 240, 62)
    $redPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(230, 235, 45, 65), 3)
    $gd.DrawLine($redPen, 178, 228, 462, 228)
    $redPen.Dispose()
    $devFont = New-MenuFont 14 ([System.Drawing.FontStyle]::Bold)
    $sfDev = New-Object System.Drawing.StringFormat
    $sfDev.Alignment = [System.Drawing.StringAlignment]::Center
    $gd.DrawString("她的骑士团·荣耀 制作委员会", $devFont, [System.Drawing.Brushes]::White, [System.Drawing.RectangleF]::new(150, 234, 340, 30), $sfDev)
    $devFont.Dispose(); $sfDev.Dispose(); $gd.Dispose(); $devOrig.Dispose()
    $devOut.Save((Join-Path $outData "developer.bmp"), [System.Drawing.Imaging.ImageFormat]::Bmp)
    $devOut.Save((Join-Path $outData "developer.jpg"), $jpgCodec, $jpgParams)
    $devOut.Dispose()
    Write-Host "[OK] Built localized developer.bmp & developer.jpg"
}

# 8. SWORD.JPG (replace bottom-right Korean logo with Chinese logo)
$swordSrcPath = Resolve-OrigBmp "SWORD.JPG"
if (Test-Path $swordSrcPath) {
    $swOrig = New-Object System.Drawing.Bitmap($swordSrcPath)
    $swOut  = New-Object System.Drawing.Bitmap($swOrig.Width, $swOrig.Height, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $gsw = [System.Drawing.Graphics]::FromImage($swOut)
    $gsw.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gsw.DrawImage($swOrig, 0, 0, $swOrig.Width, $swOrig.Height)
    for ($y = 875; $y -lt $swOrig.Height; $y++) {
        $vy = if ($y -lt 895) { ($y - 875) / 20.0 } else { 1.0 }
        for ($x = 550; $x -lt $swOrig.Width; $x++) {
            $vx = if ($x -lt 575) { ($x - 550) / 25.0 } else { 1.0 }
            $t = [Math]::Min($vx, $vy)
            $ref = $swOrig.GetPixel(545, $y)
            $op  = $swOrig.GetPixel($x, $y)
            $r = [int]($op.R * (1.0 - $t) + $ref.R * $t)
            $g = [int]($op.G * (1.0 - $t) + $ref.G * $t)
            $b = [int]($op.B * (1.0 - $t) + $ref.B * $t)
            $swOut.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $r, $g, $b))
        }
    }
    $gsw.DrawImage($crop, 560, 900, 224, 65)
    $gsw.Dispose(); $swOrig.Dispose()
    $swOut.Save((Join-Path $outData "SWORD.JPG"), $jpgCodec, $jpgParams)
    $swOut.Dispose()
    Write-Host "[OK] Built localized SWORD.JPG"
}

# 9. All 9 Town Intro Cards (640x480 JPG)
$townCards = @(
    @{ File="AIAS.JPG";     Clean="town_clean_aias.jpg";     Title="艾亚斯";     Sub="AIAS";
       Body="卡米安南部的地区都市，`n毗邻维德希尔山脉的山岳之城。`n`n此地以盛产白桦树而闻名，`n拉米草与白桦交织的白色森林，`n自古以来便被尊为神圣之地。`n`n这里也是神枪骑士利奈尔德的故乡，`n以及他所属的艾亚斯家族的领地。" },
    @{ File="ANXID.JPG";    Clean="town_clean_anxid.jpg";    Title="安西德";     Sub="ANXID";
       Body="位于大陆最北端的海滨城市，`n因半浸于海水中的独特风貌，`n而成为闻名遐迩的观光胜地。`n`n这里是传说勇者斯普拉诺克斯的故乡，`n他与邪龙梅尔戈拉德决战后在此长眠，`n城中建有斯普拉诺克斯纪念馆。`n`n安西德的魔法学院同样声名远播，`n培养出了众多杰出的魔法师。" },
    @{ File="BAIRAN.JPG";   Clean="town_clean_bairan.jpg";   Title="拜兰";       Sub="BAIRAN";
       Body="罗安王国东北边境的要塞都市，`n拥有独特的两层塔式城防结构。`n`n这座要塞在历史上从未被攻陷过，`n与卡米安首都卡米利昂并称为`n史上最强的军事建筑，`n目前由铁腕骑士团驻守在此。`n`n高耸于地面之上的第 2 层为军事区，`n由铁腕骑士团驻扎把守，`n最顶端的第 3 层则居住着城中居民。" },
    @{ File="KAMILIUM.JPG"; Clean="";                        Title="卡米利昂";   Sub="KAMILIUM";
       Body="宣告卡米安千年王国诞生而建，`n是卡米安的首都，也是最强的要塞都市。`n`n卡米安特有的拱形建筑风格、`n黑色石板铺就的街道与双重城墙外郭，`n无不彰显着这座要塞都市的威严。`n`n城北的卡米利昂战斗学院、`n城东的斗兽场皆负盛名，`n城西还坐落着老骑士巴斯卡尔的宅邸。" },
    @{ File="MATILAD.JPG";  Clean="";                        Title="马蒂拉德";   Sub="MATILAD";
       Body="卡米安北方边境的防御都市，`n毗邻莫朗、罗安等地的军事要冲。`n`n虽然驻扎着卡米安最强的黄金十字圣骑士团，`n但因领主玛蒂亚家族的品味与喜好，`n这座城市也兼具艺术文化之都的风采。`n`n城北的歌剧院久负盛名，`n经常上演众多传世歌剧名作。" },
    @{ File="MEDIVALD.JPG"; Clean="town_clean_medivald.jpg"; Title="梅迪瓦尔德"; Sub="MEDIVALD";
       Body="位于罗安王国西部的要塞都市。`n以梅迪瓦尔德大教堂而闻名，`n其中封印着死灵骑士萨菲斯的遗物。`n`n独特的外墙专为防御而建，`n因毗邻罗安、卡米安等军事重地，`n长年处于邻国的威胁之下。`n`n如今因与罗安开战，`n钢铁蛙重甲骑士团正驻守于此。" },
    @{ File="melroam.jpg";  Clean="town_clean_melroam.jpg";  Title="梅尔罗安";   Sub="MELROAM";
       Body="罗安王国为贵族子弟兴建的`n大陆西北部的大学城，`n汇聚了各国的贵族青年。`n`n在「培养更具教养与才干之英才」的`n建校理念之下，这里开展着`n政治学、历史学、战术学、魔法学等`n丰富多样的教育课程。`n`n大多数学生在普通宿舍生活，`n而王室子弟则住在特设宿舍——`n卡米安馆与罗安馆之中。" },
    @{ File="PAROLA.JPG";   Clean="town_clean_parola.jpg";   Title="帕罗拉";     Sub="PAROLA";
       Body="位于大陆北方的罗安王国首都。`n整座城市跨河而建，`n宛如漂浮在江面上的王宫久负盛名。`n`n帕罗拉以多层建筑居多、`n色彩绚丽斑斓而著称，`n被誉为大陆最美丽的都市。`n`n此外，城市东侧的大寺院`n也是现任教皇厅的所在地。" },
    @{ File="ZED.JPG";      Clean="";                        Title="泽德";       Sub="ZED";
       Body="泽德是罗安王国的商业重镇，`n以城西的大图书馆闻名于世，`n市民们至今仍为百年前成功守住城市`n免遭卡米安侵略而深感自豪。`n`n这里是暴风骑士团的总部所在地，`n也是罗安的商业与行政中心。`n城东的「杰罗姆商会」便是其缩影——`n依托遍布全大陆的庞大流通网络`n与雄厚资本，已发展为现代企业般的规模。" }
)

$titleFont = New-MenuFont 34 ([System.Drawing.FontStyle]::Bold)
$subFont   = New-MenuFont 12 ([System.Drawing.FontStyle]::Bold)
$bodyFont  = New-MenuFont 10.8 ([System.Drawing.FontStyle]::Bold)
$sfTown    = New-Object System.Drawing.StringFormat

foreach ($tc in $townCards) {
    $bmp = New-Object System.Drawing.Bitmap(640, 480, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $cleanPath = if ($tc.Clean) { Join-Path $assetDir $tc.Clean } else { "" }
    if ($cleanPath -and (Test-Path $cleanPath)) {
        $im = [System.Drawing.Image]::FromFile($cleanPath)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.DrawImage($im, 0, 0, 640, 480)
        $im.Dispose()
    } else {
        # Fallback inpaint for KAMILIUM, MATILAD, ZED
        $origPath = Resolve-OrigBmp $tc.File
        $orig = New-Object System.Drawing.Bitmap($origPath)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.DrawImage($orig, 0, 0, 640, 480)
        # Clear top-left English title band seamlessly (only replace non-parchment title/halo pixels)
        $cleanBase = $orig.GetPixel(560, 25)
        for ($y = 4; $y -lt 98; $y++) {
            for ($x = 4; $x -lt 435; $x++) {
                $px = $orig.GetPixel($x, $y)
                $diff = [Math]::Abs($px.R - $cleanBase.R) + [Math]::Abs($px.G - $cleanBase.G) + [Math]::Abs($px.B - $cleanBase.B)
                if ($diff -gt 28 -or $px.R -lt 175 -or $px.G -lt 170) {
                    $pxL = $orig.GetPixel(4, $y); $pxR = $orig.GetPixel(440, $y)
                    $t = $x / 436.0
                    $r = [int]($pxL.R * (1.0 - $t) + $pxR.R * $t)
                    $g2 = [int]($pxL.G * (1.0 - $t) + $pxR.G * $t)
                    $b = [int]($pxL.B * (1.0 - $t) + $pxR.B * $t)
                    $bmp.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, $r, $g2, $b))
                }
            }
        }
        # Inpaint yellow/white Korean text + halo over sketch (x=220..632, y=100..445)
        for ($y = 102; $y -lt 442; $y++) {
            for ($x = 222; $x -lt 630; $x++) {
                $px = $orig.GetPixel($x, $y)
                $isText = (($px.R - $px.B) -gt 10) -or ($px.R -gt 216 -and $px.G -gt 216 -and $px.B -gt 205)
                if ($isText) {
                    $sumR = 0; $sumG = 0; $sumB = 0; $cnt = 0
                    for ($dy = -10; $dy -le 10; $dy += 2) {
                        for ($dx = -10; $dx -le 10; $dx += 2) {
                            $nx = $x + $dx; $ny = $y + $dy
                            if ($nx -ge 0 -and $nx -lt 640 -and $ny -ge 0 -and $ny -lt 480) {
                                $np = $orig.GetPixel($nx, $ny)
                                if (-not ((($np.R - $np.B) -gt 10) -or ($np.R -gt 216 -and $np.G -gt 216 -and $np.B -gt 205))) {
                                    $sumR += $np.R; $sumG += $np.G; $sumB += $np.B; $cnt++
                                }
                            }
                        }
                    }
                    if ($cnt -gt 0) {
                        $bmp.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, [int]($sumR/$cnt), [int]($sumG/$cnt), [int]($sumB/$cnt)))
                    } else {
                        $pxL = $orig.GetPixel(216, $y); $pxR = $orig.GetPixel(634, $y)
                        $t = ($x - 216) / 418.0
                        $bmp.SetPixel($x, $y, [System.Drawing.Color]::FromArgb(255, [int]($pxL.R*(1-$t)+$pxR.R*$t), [int]($pxL.G*(1-$t)+$pxR.G*$t), [int]($pxL.B*(1-$t)+$pxR.B*$t)))
                    }
                }
            }
        }
        $orig.Dispose()
    }

    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    # Draw stylized top-left title (charcoal with soft white halo)
    $haloBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(200, 255, 255, 255))
    $titleBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 62, 62, 68))
    foreach ($ox in @(-2, 0, 2)) {
        foreach ($oy in @(-2, 0, 2)) {
            if ($ox -ne 0 -or $oy -ne 0) {
                $g.DrawString($tc.Title, $titleFont, $haloBrush, (16 + $ox), (12 + $oy))
            }
        }
    }
    $g.DrawString($tc.Title, $titleFont, $titleBrush, 16, 12)
    $g.DrawString($tc.Sub, $subFont, $titleBrush, 22, 64)
    $haloBrush.Dispose(); $titleBrush.Dispose()

    # Draw lore heading + body over sketch with dark outline for crisp readability
    $headBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 248, 150))
    $bodyBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 250, 210))
    $shBrush   = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(175, 35, 32, 24))

    $headFont = New-MenuFont 16 ([System.Drawing.FontStyle]::Bold)
    foreach ($ox in @(-1, 0, 1)) { foreach ($oy in @(-1, 0, 1)) { if ($ox -ne 0 -or $oy -ne 0) { $g.DrawString($tc.Title, $headFont, $shBrush, (240 + $ox), (108 + $oy)) } } }
    $g.DrawString($tc.Title, $headFont, $headBrush, 240, 108)
    $headFont.Dispose()

    $bodyRect = New-Object System.Drawing.RectangleF(240, 142, 386, 320)
    foreach ($ox in @(-1, 0, 1)) {
        foreach ($oy in @(-1, 0, 1)) {
            if ($ox -ne 0 -or $oy -ne 0) {
                $r2 = New-Object System.Drawing.RectangleF((240 + $ox), (142 + $oy), 386, 320)
                $g.DrawString($tc.Body, $bodyFont, $shBrush, $r2, $sfTown)
            }
        }
    }
    $g.DrawString($tc.Body, $bodyFont, $bodyBrush, $bodyRect, $sfTown)
    $headBrush.Dispose(); $bodyBrush.Dispose(); $shBrush.Dispose()
    $g.Dispose()
    $bmp.Save((Join-Path $outData $tc.File), $jpgCodec, $jpgParams)
    $bmp.Dispose()
    Write-Host "[OK] Built localized town card $($tc.File)"
}
$titleFont.Dispose(); $subFont.Dispose(); $bodyFont.Dispose(); $sfTown.Dispose()
$jpgParams.Dispose()
$crop.Dispose()
$pfc.Dispose()
