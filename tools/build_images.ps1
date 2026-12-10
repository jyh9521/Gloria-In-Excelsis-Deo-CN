param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria",   # kept for compatibility with build_full_patch.ps1
    [string]$OrigDataDir = ""
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

# assets\localized\*.png are the finished localized pictures: the ORIGINAL artwork with only the Korean
# lettering inpainted away and Chinese drawn in the original lettering style. They are produced by
# tools\localize_images\make_all.py (dev only). Here we only convert them to the formats the game loads.
$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$srcDir   = Join-Path $repoRoot "assets\localized"
$outData  = Join-Path $repoRoot "build\full_patch\data"
New-Item -ItemType Directory -Force -Path $outData | Out-Null

$jpgCodec  = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' } | Select-Object -First 1
$jpgParams = New-Object System.Drawing.Imaging.EncoderParameters(1)
$jpgParams.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter([System.Drawing.Imaging.Encoder]::Quality, [long]95)

function Save-As([System.Drawing.Image]$img, [string]$dst) {
    # The engine expects plain 24-bit BMPs / baseline JPEGs
    $bmp = New-Object System.Drawing.Bitmap($img.Width, $img.Height, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.DrawImageUnscaled($img, 0, 0)
    $g.Dispose()
    if ($dst -match '\.jpe?g$') { $bmp.Save($dst, $jpgCodec, $jpgParams) }
    else { $bmp.Save($dst, [System.Drawing.Imaging.ImageFormat]::Bmp) }
    $bmp.Dispose()
}

$pngs = Get-ChildItem -Path $srcDir -Filter *.png
if (-not $pngs) { throw "No localized images in $srcDir" }
foreach ($p in $pngs) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($p.Name)    # e.g. menu_on.bmp / AIAS.JPG
    $img = [System.Drawing.Image]::FromFile($p.FullName)
    try {
        Save-As $img (Join-Path $outData $name)
        if ($name -eq 'developer.bmp') { Save-As $img (Join-Path $outData 'developer.jpg') }   # the game loads both
    } finally { $img.Dispose() }
    Write-Host "[OK] $name"
}
$jpgParams.Dispose()
Write-Host "[OK] Localized images: $($pngs.Count)"
