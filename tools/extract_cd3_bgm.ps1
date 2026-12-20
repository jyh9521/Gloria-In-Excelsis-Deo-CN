param(
    [string]$MdsPath = "",
    [string]$OutDir  = ""
)
$ErrorActionPreference = "Stop"
$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
if (-not $MdsPath) { $MdsPath = Join-Path $repoRoot "Original Game Files\Gloria In Excelsis Deo CD3.mds" }
if (-not $OutDir)  { $OutDir  = Join-Path $repoRoot "build\music" }
$MdfPath = $MdsPath -replace '\.mds$', '.mdf'

if (-not (Test-Path $MdsPath)) { throw "MDS not found: $MdsPath" }
if (-not (Test-Path $MdfPath)) { throw "MDF not found: $MdfPath" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$mds = [System.IO.File]::ReadAllBytes($MdsPath)
$sessOff      = [BitConverter]::ToUInt32($mds, 0x50)
$numAllBlocks = $mds[$sessOff + 0x0E]
$tbOff        = [BitConverter]::ToUInt32($mds, $sessOff + 0x14)

$mdfStream = [System.IO.File]::OpenRead($MdfPath)
try {
    $extracted = 0
    for ($i = 0; $i -lt $numAllBlocks; $i++) {
        $o = $tbOff + $i * 0x50
        $mode        = $mds[$o + 0x00]
        $point       = $mds[$o + 0x04]
        $extraOff    = [BitConverter]::ToUInt32($mds, $o + 0x0C)
        $secSize     = [BitConverter]::ToUInt16($mds, $o + 0x10)
        $startOffset = [BitConverter]::ToInt64($mds, $o + 0x28)
        if ($mode -ne 0xA9 -or $point -lt 2 -or $point -gt 99) { continue }
        $lenSec = [BitConverter]::ToUInt32($mds, $extraOff + 4)
        $pcmBytes = [uint32]($lenSec * 2352)
        $outFile = Join-Path $OutDir ("track{0:D2}.wav" -f $point)
        if ((Test-Path $outFile) -and (Get-Item $outFile).Length -eq ($pcmBytes + 44)) {
            Write-Host ("  [SKIP] track{0:D2}.wav already exists ({1:N1} MB)" -f $point, (($pcmBytes + 44) / 1MB))
            $extracted++
            continue
        }

        $fsOut = [System.IO.File]::Create($outFile)
        $bw = New-Object System.IO.BinaryWriter($fsOut)
        try {
            # Standard 44-byte RIFF WAVE header (44100 Hz, 16-bit, 2-ch PCM)
            $bw.Write([System.Text.Encoding]::ASCII.GetBytes("RIFF"))
            $bw.Write([uint32]($pcmBytes + 36))
            $bw.Write([System.Text.Encoding]::ASCII.GetBytes("WAVE"))
            $bw.Write([System.Text.Encoding]::ASCII.GetBytes("fmt "))
            $bw.Write([uint32]16)
            $bw.Write([uint16]1)      # PCM
            $bw.Write([uint16]2)      # Stereo
            $bw.Write([uint32]44100)  # Sample rate
            $bw.Write([uint32]176400) # Byte rate
            $bw.Write([uint16]4)      # Block align
            $bw.Write([uint16]16)     # Bits per sample
            $bw.Write([System.Text.Encoding]::ASCII.GetBytes("data"))
            $bw.Write([uint32]$pcmBytes)

            $mdfStream.Position = $startOffset
            $batchSecs = 512
            $rawBuf = New-Object byte[] ($batchSecs * $secSize)
            $pcmBuf = New-Object byte[] ($batchSecs * 2352)
            $rem = [int]$lenSec
            while ($rem -gt 0) {
                $take = [Math]::Min($rem, $batchSecs)
                $need = $take * $secSize
                $got = $mdfStream.Read($rawBuf, 0, $need)
                # A short read would leave a WAV whose header promises more data than it holds
                if ($got -lt $need) { throw ("{0} is truncated (track {1:D2})" -f $MdfPath, $point) }
                if ($secSize -eq 2352) {
                    $fsOut.Write($rawBuf, 0, $need)
                } else {
                    for ($s = 0; $s -lt $take; $s++) {
                        [Buffer]::BlockCopy($rawBuf, $s * $secSize, $pcmBuf, $s * 2352, 2352)
                    }
                    $fsOut.Write($pcmBuf, 0, $take * 2352)
                }
                $rem -= $take
            }
        } finally {
            $bw.Close()
            $fsOut.Close()
        }
        $extracted++
        Write-Host ("  [OK] track{0:D2}.wav ({1:N1}s, {2:N1} MB)" -f $point, ($lenSec / 75.0), (($pcmBytes + 44) / 1MB))
    }
    Write-Host "Extracted $extracted CD3 BGM tracks to $OutDir"
} finally {
    $mdfStream.Close()
}
