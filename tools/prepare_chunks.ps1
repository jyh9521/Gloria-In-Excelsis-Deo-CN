$ErrorActionPreference = "Stop"
[System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
$cp949 = [System.Text.Encoding]::GetEncoding(949)
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$workDir  = Join-Path $repoRoot "work\extracted"
$chunkDir = Join-Path $repoRoot "work\chunks"
New-Item -ItemType Directory -Force -Path $chunkDir | Out-Null

# 1. Filter ui_unique.tsv to remove SJIS-decoded rare Hangul garbage
#    (Korean KS X 1001 common syllables are in CP949 lead 0xB0..0xC8, trail 0xA1..0xFE;
#     SJIS mojibake produces extended CP949 0x81..0xAF / 0xC9..0xFE or weird punctuation combos)
$uiLines = Get-Content (Join-Path $workDir "ui_unique.tsv") -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith('#') }
$cleanUi = [System.Collections.Generic.List[string]]::new()
foreach ($line in $uiLines) {
    $src = ($line -split "`t", 2)[0]
    $bytes = $cp949.GetBytes($src)
    $isClean = $true
    $i = 0
    while ($i -lt $bytes.Length) {
        $b0 = $bytes[$i]
        if ($b0 -lt 0x80) { $i++; continue }
        if ($i + 1 -ge $bytes.Length) { $isClean = $false; break }
        $b1 = $bytes[$i + 1]
        # Standard KS X 1001 Hangul syllables are strictly B0..C8, A1..FE
        if ($b0 -lt 0xB0 -or $b0 -gt 0xC8 -or $b1 -lt 0xA1 -or $b1 -gt 0xFE) {
            $isClean = $false; break
        }
        $i += 2
    }
    if ($isClean) { $cleanUi.Add($src) }
}
Write-Host "Clean Korean UI strings (KS X 1001 only): $($cleanUi.Count) (filtered from $($uiLines.Count))"

# Write UI chunks (2 chunks of ~400 lines)
$uiChunkSize = 400
for ($c = 0; $c * $uiChunkSize -lt $cleanUi.Count; $c++) {
    $start = $c * $uiChunkSize
    $end   = [Math]::Min($start + $uiChunkSize, $cleanUi.Count)
    $sb = New-Object System.Text.StringBuilder
    for ($k = $start; $k -lt $end; $k++) {
        $null = $sb.AppendLine("$($k + 1)`t$($cleanUi[$k])")
    }
    $out = Join-Path $chunkDir ("ui_chunk_{0:D2}.tsv" -f ($c + 1))
    [System.IO.File]::WriteAllText($out, $sb.ToString(), $utf8NoBom)
}

# 2. Split scripts_unique.tsv into chunks of 800 lines (~30 chunks total)
$smLines = Get-Content (Join-Path $workDir "scripts_unique.tsv") -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith('#') }
$smChunkSize = 800
$numSmChunks = [Math]::Ceiling($smLines.Count / $smChunkSize)
for ($c = 0; $c -lt $numSmChunks; $c++) {
    $start = $c * $smChunkSize
    $end   = [Math]::Min($start + $smChunkSize, $smLines.Count)
    $sb = New-Object System.Text.StringBuilder
    for ($k = $start; $k -lt $end; $k++) {
        $src = ($smLines[$k] -split "`t", 2)[0]
        $null = $sb.AppendLine("$($k + 1)`t$src")
    }
    $out = Join-Path $chunkDir ("sm_chunk_{0:D2}.tsv" -f ($c + 1))
    [System.IO.File]::WriteAllText($out, $sb.ToString(), $utf8NoBom)
}
Write-Host "Prepared $([Math]::Ceiling($cleanUi.Count / $uiChunkSize)) UI chunks and $numSmChunks script chunks in $chunkDir"
