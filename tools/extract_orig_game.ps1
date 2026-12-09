param(
    [string]$CdImage = "",
    [string]$OutDir  = ""
)
# Extracts the pristine installed game (hergloria.exe, SMSound.dll, linker2.exe, data\*) from the
# CD2 image (Setup_CD2.exe = InstallFactory archive) into work\orig_game.
# The build reads original scripts/images from here, so an already patched or partially
# restored game folder (backup_orig_*) can never leak translated files back into the build.
$ErrorActionPreference = "Stop"
[System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
$cp949 = [System.Text.Encoding]::GetEncoding(949)

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
if (-not $CdImage) { $CdImage = Join-Path $repoRoot "Original Game Files\Gloria In Excelsis Deo CD2.mdf" }
if (-not $OutDir)  { $OutDir  = Join-Path $repoRoot "work\orig_game" }
if (-not (Test-Path $CdImage)) { throw "CD2 image not found: $CdImage" }

$img = [System.IO.File]::OpenRead($CdImage)
try {
    # Detect sector layout: raw 2448 (MDF with subchannel), raw 2352, or plain 2048 ISO
    $layout = $null
    foreach ($cand in @(@(2448, 16), @(2352, 16), @(2048, 0))) {
        $buf = New-Object byte[] 6
        $img.Position = 16 * $cand[0] + $cand[1]
        [void]$img.Read($buf, 0, 6)
        if ([System.Text.Encoding]::ASCII.GetString($buf, 1, 5) -eq "CD001") { $layout = $cand; break }
    }
    if (-not $layout) { throw "No ISO9660 volume found in $CdImage" }
    $SS = $layout[0]; $HDR = $layout[1]

    function Read-Sectors([long]$lba, [long]$bytes) {
        $out = New-Object byte[] $bytes
        $done = 0L
        while ($done -lt $bytes) {
            $img.Position = $lba * $SS + $HDR
            $take = [int][Math]::Min(2048, $bytes - $done)
            [void]$img.Read($out, [int]$done, $take)
            $done += $take; $lba++
        }
        return , $out
    }

    # Find the setup executable in the root directory (largest SETUP*.EXE)
    $pvd = Read-Sectors 16 2048
    $rootLba  = [BitConverter]::ToUInt32($pvd, 156 + 2)
    $rootSize = [BitConverter]::ToUInt32($pvd, 156 + 10)
    $dir = Read-Sectors $rootLba $rootSize
    $best = $null
    $i = 0
    while ($i -lt $dir.Length) {
        $len = $dir[$i]
        if ($len -eq 0) { $i = ([Math]::Floor($i / 2048) + 1) * 2048; continue }
        $nl = $dir[$i + 32]
        $name = [System.Text.Encoding]::ASCII.GetString($dir, $i + 33, $nl)
        $size = [BitConverter]::ToUInt32($dir, $i + 10)
        if ($name -match '(?i)^SETUP.*\.EXE' -and (-not $best -or $size -gt $best.Size)) {
            $best = [pscustomobject]@{ Name = $name; Lba = [BitConverter]::ToUInt32($dir, $i + 2); Size = $size }
        }
        $i += $len
    }
    if (-not $best) { throw "SETUP*.EXE not found on $CdImage" }
    Write-Host "Reading $($best.Name) ($([Math]::Round($best.Size / 1MB, 1)) MB) from CD image..."
    $setup = Read-Sectors $best.Lba $best.Size
} finally {
    $img.Close()
}

# InstallFactory entries: "IFFH" u32 usize, u32 csize, 16 bytes, u8 nameLen, name, raw deflate data
$p = -1
for ($k = 0; $k -lt $setup.Length - 4; $k++) {
    if ($setup[$k] -eq 0x49 -and $setup[$k+1] -eq 0x46 -and $setup[$k+2] -eq 0x46 -and $setup[$k+3] -eq 0x48) { $p = $k; break }
}
if ($p -lt 0) { throw "InstallFactory archive (IFFH) not found in $($best.Name)" }

if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$count = 0
while ($p + 29 -lt $setup.Length -and [System.Text.Encoding]::ASCII.GetString($setup, $p, 4) -eq "IFFH") {
    $usz = [BitConverter]::ToUInt32($setup, $p + 4)
    $csz = [BitConverter]::ToUInt32($setup, $p + 8)
    $nl  = $setup[$p + 28]
    $name = $cp949.GetString($setup, $p + 29, $nl)
    $s = $p + 29 + $nl
    if ($name -match '^Src\\(.+[^\\])$') {
        $rel = $Matches[1].Replace([char]0x5C, [System.IO.Path]::DirectorySeparatorChar)
        $dest = Join-Path $OutDir $rel
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
        if ($csz -eq $usz) {
            $bytes = New-Object byte[] $usz
            [Array]::Copy($setup, $s, $bytes, 0, $usz)
        } else {
            $ms = New-Object System.IO.MemoryStream($setup, $s, $csz)
            $ds = New-Object System.IO.Compression.DeflateStream($ms, [System.IO.Compression.CompressionMode]::Decompress)
            $outMs = New-Object System.IO.MemoryStream([int]$usz)
            $ds.CopyTo($outMs); $ds.Close()
            $bytes = $outMs.ToArray()
            if ($bytes.Length -ne $usz) { throw "Size mismatch for $rel ($($bytes.Length) != $usz)" }
        }
        [System.IO.File]::WriteAllBytes($dest, $bytes)
        $count++
    }
    $p = $s + $csz
}
Write-Host "[OK] Extracted $count pristine game files to $OutDir"
