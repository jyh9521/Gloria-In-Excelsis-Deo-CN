param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria"
)
$ErrorActionPreference = "Stop"
[System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
$cp949 = [System.Text.Encoding]::GetEncoding(949)
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$workDir  = Join-Path $repoRoot "work\extracted"
New-Item -ItemType Directory -Force -Path $workDir | Out-Null

# ============================================================================
# 1. Extract clean Korean UI strings from hergloria.exe
#    Filter out Shift-JIS Japanese duplicates (which decode as rare/compatibility
#    Hangul/Jamo/symbols in CP949) and internal script keywords.
# ============================================================================
$exePath = Join-Path $GameDir "hergloria.exe"
$b = [System.IO.File]::ReadAllBytes($exePath)

$internalKeywords = @(
    '대사준비','대사','대사소거','대사인물','연극시작','연극끝','이동준비','주인공',
    '바탕','돋움체','굴림','굴림체','궁서'
)

$uiSeen = [System.Collections.Generic.HashSet[string]]::new()
$uiList = [System.Collections.Generic.List[string]]::new()

for ($i = 0x400; $i -lt 0x138A00; $i++) {
    if ($b[$i] -eq 0xFF -and $b[$i+1] -eq 0xFF -and $b[$i+2] -eq 0xFF -and $b[$i+3] -eq 0xFF) {
        $len = [BitConverter]::ToInt32($b, $i + 4)
        if ($len -ge 2 -and $len -le 250 -and ($i + 8 + $len) -lt 0x138A00 -and $b[$i + 8 + $len] -eq 0) {
            # Verify valid CP949 bytes (no lone invalid bytes, and no KS X 1001 box/jamo junk from SJIS)
            $s = $cp949.GetString($b, $i + 8, $len)
            if ($s -notmatch '[\uAC00-\uD7A3]') { continue }
            if ($s -match '[\uFFFD\u3130-\u318F\u2460-\u26FF\u3200-\u33FF]') { continue }
            # Check ratio of normal Hangul + ASCII + standard punctuation
            $clean = [regex]::Replace($s, '[\uAC00-\uD7A3\x20-\x7E]', '')
            if ($clean.Length -gt 0) { continue }
            $trimmed = $s.Trim()
            if ($internalKeywords -contains $trimmed) { continue }
            if ($uiSeen.Add($s)) {
                $uiList.Add($s)
            }
        }
    }
}

$uiOut = Join-Path $workDir "ui_unique.tsv"
$sb = New-Object System.Text.StringBuilder
$null = $sb.AppendLine("# source_kr`ttarget_zh_cn")
foreach ($s in $uiList) {
    $esc = $s.Replace("`t", "\t").Replace("`r", "\r").Replace("`n", "\n")
    $null = $sb.AppendLine("$esc`t")
}
[System.IO.File]::WriteAllText($uiOut, $sb.ToString(), $utf8NoBom)
Write-Host "[OK] Extracted $($uiList.Count) unique clean Korean UI strings from hergloria.exe -> $uiOut"

# ============================================================================
# 2. Extract all display text from 285 .sm script files
# ============================================================================
$smFiles = Get-ChildItem (Join-Path $GameDir "data\*.sm") | Sort-Object Name
$smUnique = [System.Collections.Generic.HashSet[string]]::new()
$smUniqueList = [System.Collections.Generic.List[string]]::new()
$totalLines = 0
$perFileCounts = @()

# Display-only command regex:
#   talk("...")
#   add talk(n, "...")
#   대사준비("...")
#   add monologue(n, "...", r, g, b)
#   direct hangul ex(y, "...", r, g, b)
#   direct hangul(x, y, "...", ...)
#   direct hangul2(...)
#   print hangul(...)
#   String.Add("...")
$cmdRegex = [regex]'^\s*(talk|add talk|대사준비|add monologue|direct hangul ex|direct hangul2|direct hangul|print hangul|String\.Add)\s*\([^"]*"([^"]+)"'

foreach ($f in $smFiles) {
    $srcPath = $f.FullName
    # If prologue.sm has a .orig.bak, read the original Korean backup!
    $bakPath = "$srcPath.orig.bak"
    if (Test-Path $bakPath) { $srcPath = $bakPath }

    $txt = $cp949.GetString([System.IO.File]::ReadAllBytes($srcPath))
    $lines = $txt -split "`r?`n"
    $fCount = 0
    foreach ($line in $lines) {
        if ($line -match '^\s*//') { continue }
        $m = $cmdRegex.Match($line)
        if ($m.Success) {
            $val = $m.Groups[2].Value
            if ($val -match '[\uAC00-\uD7A3]') {
                $totalLines++
                $fCount++
                if ($smUnique.Add($val)) {
                    $smUniqueList.Add($val)
                }
            }
        }
    }
    if ($fCount -gt 0) {
        $perFileCounts += [PSCustomObject]@{ File=$f.Name; Lines=$fCount }
    }
}

$smOut = Join-Path $workDir "scripts_unique.tsv"
$sb2 = New-Object System.Text.StringBuilder
$null = $sb2.AppendLine("# source_kr`ttarget_zh_cn")
foreach ($s in $smUniqueList) {
    $esc = $s.Replace("`t", "\t").Replace("`r", "\r").Replace("`n", "\n")
    $null = $sb2.AppendLine("$esc`t")
}
[System.IO.File]::WriteAllText($smOut, $sb2.ToString(), $utf8NoBom)

Write-Host "[OK] Extracted $totalLines total display lines ($($smUniqueList.Count) unique strings) across $($perFileCounts.Count)/$($smFiles.Count) .sm files -> $smOut"
Write-Host "Top 15 largest .sm scripts:"
$perFileCounts | Sort-Object Lines -Descending | Select-Object -First 15 | Format-Table -AutoSize
