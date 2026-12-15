param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria",
    [switch]$SkipHashCheck,
    # -Release: build a package for public distribution (never bundles the copyrighted CD3 BGM)
    [switch]$Release
)
$ErrorActionPreference = "Stop"
[System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
$cp949 = [System.Text.Encoding]::GetEncoding(949)
$cp936 = [System.Text.Encoding]::GetEncoding(936,
    [System.Text.EncoderExceptionFallback]::new(),
    [System.Text.DecoderExceptionFallback]::new())
$cp936Safe = [System.Text.Encoding]::GetEncoding(936)
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$repoRoot  = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$chunkDir  = Join-Path $repoRoot "work\chunks"
$transDir  = Join-Path $repoRoot "work\translated"
$localeDir = Join-Path $repoRoot "locales\zh-CN"
$outDir    = Join-Path $repoRoot "build\full_patch"
$outData   = Join-Path $outDir "data"

# ----------------------------------------------------------------------------
# Preflight: original game files, compiled DLLs, translation sources
# ----------------------------------------------------------------------------
# Pristine original files (scripts/images) come from work\orig_game, extracted from the CD2 image.
# Never read them from an installed game folder: a patched install or a polluted backup_orig_* would
# feed translated files back into the build.
$origGameDir = Join-Path $repoRoot "work\orig_game"
$cd2Image = Join-Path $repoRoot "Original Game Files\Gloria In Excelsis Deo CD2.mdf"
if (-not (Test-Path (Join-Path $origGameDir "data")) -and (Test-Path $cd2Image)) {
    & (Join-Path $repoRoot "tools\extract_orig_game.ps1") -CdImage $cd2Image -OutDir $origGameDir
}
# The game ships as v4.0.0 on CD, but the runtime patch targets v4.0.3 (official 4.0.1-4.0.2a fixes plus
# the community 4.0.3 script/engine fixes, see patch\history.txt). Put that patch in <repo>\patch
# (hergloria.exe, Gogma.dat, data\*): it is overlaid on the CD files and shipped with the package.
$upstreamDir = Join-Path $repoRoot "patch"
if (-not (Test-Path (Join-Path $upstreamDir "hergloria.exe"))) {
    throw "patch\hergloria.exe (v4.0.3) not found. Copy the 4.0.3 patch (hergloria.exe, Gogma.dat, data\) into '$upstreamDir'."
}
if (-not (Test-Path (Join-Path $origGameDir "data"))) {
    throw "work\orig_game not found. Put the CD2 image in 'Original Game Files' or run tools\extract_orig_game.ps1."
}
$exePath = Join-Path $upstreamDir "hergloria.exe"
if (-not $SkipHashCheck) {
    $manifest = Get-Content (Join-Path $repoRoot "manifest\inputs.json") -Raw -Encoding UTF8 | ConvertFrom-Json
    $expected = ($manifest.inputs | Where-Object { $_.role -eq "patched_exe" }).sha256
    $actual = (Get-FileHash $exePath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $expected) {
        throw "patch\hergloria.exe SHA-256 mismatch (got $actual, expected $expected). The runtime patch only supports the Korean v4.0.3 build; use -SkipHashCheck to build anyway."
    }
}
foreach ($dll in @("build\gloria_hook\version.dll", "build\gloria_ddraw\ddraw.dll")) {
    if (-not (Test-Path (Join-Path $repoRoot $dll))) {
        throw "$dll not found. Run src\gloria_hook\build.ps1 and src\gloria_ddraw\build.ps1 first."
    }
}
# Base = CD v4.0.0 data overlaid with the 4.0.3 patch; everything below translates/ships from it.
# $pristineDataDir (pure CD data) only decides which shipped files are new to an original install.
$pristineDataDir = Join-Path $origGameDir "data"
$GameDir = Join-Path $repoRoot "work\base_403"
$origDataDir = Join-Path $GameDir "data"
if (Test-Path $GameDir) { Remove-Item $GameDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $origDataDir | Out-Null
Copy-Item (Join-Path $pristineDataDir "*.sm") $origDataDir -Force
Copy-Item (Join-Path $upstreamDir "data\*") $origDataDir -Force
$upstreamData = @(Get-ChildItem (Join-Path $upstreamDir "data") -File | ForEach-Object { $_.Name })
Write-Host "[OK] Base data: CD v4.0.0 + $($upstreamData.Count) files from patch\ (v4.0.3)"

$hasWork = (Test-Path $chunkDir) -and (Test-Path $transDir)
if (-not $hasWork) {
    Write-Warning "work\chunks / work\translated not found: building from the committed catalogs in locales\zh-CN only."
}

# Start from a clean output folder so stale files from older builds never ship
if (Test-Path $outDir) {
    try { Remove-Item $outDir -Recurse -Force -ErrorAction Stop }
    catch {
        throw "Cannot clear $outDir (in use). Close GloriaSetup.exe / the game, any Explorer window showing that folder, and any terminal whose current directory is inside it, then rerun. ($($_.Exception.Message))"
    }
}
New-Item -ItemType Directory -Force -Path $outData | Out-Null

# Committed catalogs (locales\zh-CN) are the baseline; work\translated only adds/overrides entries.
function Read-Catalog([string]$path) {
    $map = @{}
    if (Test-Path $path) {
        foreach ($tl in [System.IO.File]::ReadAllLines($path, [System.Text.Encoding]::UTF8)) {
            if (-not $tl -or $tl.StartsWith("#")) { continue }
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[0].Length -gt 0 -and $p[1].Trim().Length -gt 0) { $map[$p[0]] = $p[1] }
        }
    }
    return $map
}
function Write-Catalog([string]$path, $map) {
    $sb = New-Object System.Text.StringBuilder
    $null = $sb.Append("# source_kr`ttarget_zh_cn`r`n")
    $keys = [string[]]@($map.Keys)
    [System.Array]::Sort($keys, [System.StringComparer]::Ordinal)
    foreach ($k in $keys) { $null = $sb.Append("$k`t$($map[$k])`n") }
    [System.IO.File]::WriteAllText($path, $sb.ToString().Replace("`r`n", "`n"), $utf8NoBom)
}
function Get-ChunkFiles([string]$filter) {
    if (Test-Path $chunkDir) { return @(Get-ChildItem $chunkDir -Filter $filter | Sort-Object Name) }
    return @()
}

# Sanitize any non-GBK characters (e.g. rare Unicode punctuation) to GBK-safe equivalents
function Sanitize-GBK([string]$s) {
    # Idempotent: committed catalogs are re-sanitized on every build, so a lone '—' becomes '——' exactly once
    $s = $s.Replace('"', '”').Replace('♪', '～').Replace('・', '·').Replace('•', '·').Replace('–', '-')
    $s = [regex]::Replace($s, '(?<!—)—(?!—)', '——')
    $s = [regex]::Replace($s, '—{3,}', '——')
    # Replace any remaining non-GBK char safely
    $sb = New-Object System.Text.StringBuilder
    foreach ($ch in $s.ToCharArray()) {
        try {
            $null = $cp936.GetBytes([string]$ch)
            $null = $sb.Append($ch)
        } catch {
            $null = $sb.Append(' ')
        }
    }
    return $sb.ToString()
}

# ============================================================================
# 1. Merge UI translations -> locales\zh-CN\ui_zh_cn.tsv & build\full_patch\data\ui_zh_cn.tsv
# ============================================================================
$uiSrcFiles = Get-ChildItem -Path $chunkDir -Filter "ui_chunk_*.tsv" -ErrorAction SilentlyContinue | Sort-Object Name
$uiMap = Read-Catalog (Join-Path $localeDir "ui_zh_cn.tsv")
foreach ($k in @($uiMap.Keys)) { $uiMap[$k] = Sanitize-GBK $uiMap[$k] }
$uiBaseline = $uiMap.Count
$uiTranslated = 0
$uiTotal = 0

foreach ($sf in $uiSrcFiles) {
    $tf = Join-Path $transDir $sf.Name
    $srcLines = Get-Content $sf.FullName -Encoding UTF8 | Where-Object { $_ }
    $tMap = @{}
    if (Test-Path $tf) {
        foreach ($tl in (Get-Content $tf -Encoding UTF8 | Where-Object { $_ })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[1].Trim().Length -gt 0) {
                $tMap[$p[0].Trim()] = $p[1]
            }
        }
    }
    foreach ($sl in $srcLines) {
        $p = $sl -split "`t", 2
        if ($p.Count -lt 2) { continue }
        $id = $p[0].Trim()
        $kr = $p[1]
        $uiTotal++
        if ($tMap.ContainsKey($id)) {
            $zh = Sanitize-GBK $tMap[$id]
            $uiMap[$kr] = $zh
            $uiTranslated++
        }
    }
}

# Add newly extracted EXE UI + item/location/unit/NPC translations (missing_ui_01/02.tsv, missing_extra_01/02.tsv, missing_disc_01/02.tsv)
foreach ($extraTsv in @("missing_ui_01.tsv", "missing_ui_02.tsv", "missing_extra_01.tsv", "missing_extra_02.tsv", "missing_disc_01.tsv", "missing_disc_02.tsv")) {
    $ep = Join-Path $transDir $extraTsv
    if (Test-Path $ep) {
        foreach ($tl in (Get-Content $ep -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith("#") })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[0].Length -gt 0 -and $p[1].Trim().Length -gt 0) {
                $zh = Sanitize-GBK $p[1].Trim()
                $uiMap[$p[0]] = $zh
                $uiTranslated++
            }
        }
    }
}

# Clean up awkward spaces between CJK characters in menu items (e.g. "游   戏   选   项" -> "游戏选项", "   事 件 插 画   " -> "事件插画")
$cleanKeys = @($uiMap.Keys)
foreach ($k in $cleanKeys) {
    $v = $uiMap[$k]
    $vt = $v.Trim()
    if ($vt -match '^([\u4E00-\u9FFF]\s+)+[\u4E00-\u9FFF]$' -or ($vt -match '[\u4E00-\u9FFF]\s+[\u4E00-\u9FFF]' -and ($k -match '\s{2,}' -or $k -match '^[\s]*[\uAC00-\uD7A3]\s+[\uAC00-\uD7A3]\s+[\uAC00-\uD7A3]'))) {
        while ($vt -match '([\u4E00-\u9FFF])\s+([\u4E00-\u9FFF])') {
            $vt = $vt -replace '([\u4E00-\u9FFF])\s+([\u4E00-\u9FFF])', '$1$2'
        }
        $uiMap[$k] = $vt
    } elseif ($vt -notmatch '\s{3,}') {
        $uiMap[$k] = $vt
    }
}

# Add formatted HUD fragments, equipment ShortStrings, & battle curse/incantation ShortStrings
$extraUi = [ordered]@{
    "- 전투 불가 -" = "- 无法战斗 -"
    "- 중독 상태 -" = "- 中毒状态 -"
    "그녀의 기사단" = "她的骑士团"
    "리네르드 넬 아이아스" = "利奈尔德·内尔·艾亚斯"
    "넬" = "内尔"
    "소지물품" = "持有物品"
    "공주의 소지물품" = "公主的持有物品"
    "간섭의 저주!" = "干涉的诅咒！"
    "고통의 저주!" = "痛苦的诅咒！"
    "공허와 정화된 암흑만이 남을지라." = "唯余空虚与净化的暗黑。"
    "기생흡령충!" = "寄生吸灵虫！"
    "긴장의 저주!" = "紧张的诅咒！"
    "끝없는 암흑이여, 그 진실을 숨겨다오!" = "无尽的暗黑啊，请将那真相隐藏吧！"
    "나약함의 저주!" = "软弱的诅咒！"
    "낙망의 저주!" = "失望的诅咒！"
    "느껴봐라 화염의 향기가 느껴지지 않는가!" = "感受吧，难道闻不到火焰的芬芳吗！"
    "대지여 정화되어 너의 봉인을 풀어라!!" = "大地啊，净化并解开你的封印吧！！"
    "둔마의 저주!" = "钝魔的诅咒！"
    "마비의 저주!" = "麻痹的诅咒！"
    "마취의 저주!" = "麻醉的诅咒！"
    "망설임의 저주!" = "犹豫的诅咒！"
    "모든 다리를 붙잡아라.. 척박한 땅이여!" = "抓住所有的双腿吧……贫瘠的大地啊！"
    "모든것을 사르고 진실만을 남기는 태초의 존재여," = "焚尽万物、唯留真相的太初存在啊，"
    "무기력의 저주!" = "无力的诅咒！"
    "미혹의 저주!" = "迷惑的诅咒！"
    "성령의 정화!!" = "圣灵的净化！！"
    "속박의 저주!" = "束缚的诅咒！"
    "습관의 저주!" = "习惯的诅咒！"
    "실존하는 존재여, 정해진 법칙을 벗어나지 못하는 한계여," = "实存之物啊，无法挣脱既定法则的极限啊，"
    "여기 내가 너를 부르니, 나의 명에 응하라." = "我在此呼唤你，回应我的号令吧。"
    "의식의 차단!" = "意识阻断！"
    "이것은 신의 법칙, 이제 내가 그것을 불러내리라." = "此乃神之法则，如今我将把它唤出。"
    "이것이 진짜 마법의 힘이다. 보아라 느껴라!" = "这才是真正的魔法之力，看吧，感受吧！"
    "저주소멸" = "诅咒消散"
    "정신붕괴!" = "精神崩溃！"
    "족쇄의 저주!" = "枷锁的诅咒！"
    "존재의 아래서 의지를 떠받드는 믿음이여," = "在存在之下支撑意志的信念啊，"
    "질풍의 가호!!" = "疾风的加护！！"
    "초자연적인 힘은 사라지고 진실만이 남을지어다!!" = "超自然的力量消散，唯有真相留存！！"
    "침묵하라 모든 원소들이여!!" = "沉默吧，所有的元素们啊！！"
    "침묵하라 물이여!" = "沉默吧，水啊！"
    "침묵하라 바람이여!" = "沉默吧，风啊！"
    "침묵하라! 대지여!" = "沉默吧！大地啊！"
    "침묵하라! 불이여!" = "沉默吧！火啊！"
    "타올라라! 광기어린 달이여! 너의 주술을 태워라!!" = "燃烧吧！疯狂的明月啊！燃起你的咒术吧！！"
    "폭살의 저주!" = "爆杀的诅咒！"
    "피로의 저주!" = "疲劳的诅咒！"
    "현실과 또다른 현실의 경계에서 하늘을 돌아보는 구름이여," = "在现实与另一重现实的边界回望天空的云彩啊，"
    "흡혈의 악령!" = "吸血的恶灵！"
    # Battle UI & Defence/Move strings
    "접근하면 공격" = "接近即攻击"
    "맞받아치기" = "迎击反攻"
    "공격을 방어" = "防御攻击"
    "공격을" = "攻击"
    "이동거리" = "移动距离"
    "행동력부족" = "行动力不足"
    "전투를 중지할까요" = "要中止战斗吗"
    "전투를 중지할까요?(Y/N)" = "要中止战斗吗？(Y/N)"
    # Unified middle-dot multi-part character names
    "넬 아이아스" = "内尔·艾亚斯"
    "쥬농 아스페디온" = "茱侬·阿斯佩迪昂"
    "아스페디온" = "阿斯佩迪昂"
    "레미앙 드 그레이스폰드" = "蕾米安·德·格雷斯庞德"
    "레미앙 그레이스폰드" = "蕾米安·格雷斯庞德"
    "바스칼 로란드" = "巴斯卡尔·罗兰德"
    "바스칼 노이만" = "巴斯卡尔·诺伊曼"
    "아스가르드 실린지" = "阿斯加德·西林吉"
    "시루마 세이라" = "希尔玛·塞拉"
    "엘피온 사피스" = "艾尔菲昂·萨菲斯"
    "레지안 사피스" = "雷吉安·萨菲斯"
    "라파엘 리오 아이아스" = "拉斐尔·里奥·艾亚斯"
}
foreach ($k in $extraUi.Keys) {
    $uiMap[$k] = $extraUi[$k]
}
foreach ($exUiName in @("ui_exe_extra_1.tsv", "ui_exe_extra_2.tsv")) {
    $exUiPath = Join-Path $localeDir $exUiName
    if (Test-Path $exUiPath) {
        foreach ($tl in (Get-Content $exUiPath -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith("#") })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[0].Length -gt 0 -and $p[1].Trim().Length -gt 0) {
                $zhVal = (Sanitize-GBK $p[1].Trim())
                if ($zhVal -match '^[^，。]+。$') { $zhVal = $zhVal.Substring(0, $zhVal.Length - 1) }
                if (-not $uiMap.Contains($p[0])) { $uiMap[$p[0]] = $zhVal }
            }
        }
    }
}

Write-Catalog (Join-Path $localeDir "ui_zh_cn.tsv") $uiMap
Copy-Item (Join-Path $localeDir "ui_zh_cn.tsv") (Join-Path $outData "ui_zh_cn.tsv") -Force
Write-Host "[OK] UI catalog: $($uiMap.Count) entries (baseline $uiBaseline, work chunks $uiTranslated / $uiTotal) -> data\ui_zh_cn.tsv"

# ============================================================================
# 2. Merge Script translations -> locales\zh-CN\scripts_zh_cn.tsv & rebuild all .sm files
# ============================================================================
$smSrcFiles = Get-ChunkFiles "sm_chunk_*.tsv"
$smMap = Read-Catalog (Join-Path $localeDir "scripts_zh_cn.tsv")
foreach ($k in @($smMap.Keys)) { $smMap[$k] = Sanitize-GBK $smMap[$k] }
$smTranslated = 0
$smTotal = 0

foreach ($sf in $smSrcFiles) {
    $tf = Join-Path $transDir $sf.Name
    $srcLines = Get-Content $sf.FullName -Encoding UTF8 | Where-Object { $_ }
    $tMap = @{}
    if (Test-Path $tf) {
        foreach ($tl in (Get-Content $tf -Encoding UTF8 | Where-Object { $_ })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[1].Trim().Length -gt 0) {
                $tMap[$p[0].Trim()] = $p[1]
            }
        }
    }
    foreach ($sl in $srcLines) {
        $p = $sl -split "`t", 2
        if ($p.Count -lt 2) { continue }
        $id = $p[0].Trim()
        $kr = $p[1]
        $smTotal++
        if ($tMap.ContainsKey($id)) {
            $smMap[$kr] = Sanitize-GBK $tMap[$id]
            $smTranslated++
        }
    }
}

# Also overlay our reviewed PoC prologue.sm translations and missing_extra_01/02 dialogue fixes
$pocPrologue = Get-Content (Join-Path $localeDir "poc_prologue.json") -Raw -Encoding UTF8 | ConvertFrom-Json
foreach ($e in $pocPrologue) {
    $smMap[$e.source] = Sanitize-GBK $e.target
}
foreach ($exTsv in @("missing_extra_01.tsv", "missing_extra_02.tsv")) {
    $exPath = Join-Path $transDir $exTsv
    if (Test-Path $exPath) {
        foreach ($tl in (Get-Content $exPath -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith("#") })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[0].Length -gt 0 -and $p[1].Trim().Length -gt 0) {
                $smMap[$p[0]] = Sanitize-GBK $p[1].Trim()
            }
        }
    }
}

Write-Catalog (Join-Path $localeDir "scripts_zh_cn.tsv") $smMap
Write-Host "[OK] Script catalog: $($smMap.Count) entries (work chunks $smTranslated / $smTotal)"

# Load NPC hover Discription <...> translations
$discMap = Read-Catalog (Join-Path $localeDir "disc_zh_cn.tsv")
foreach ($dt in @("missing_disc_01.tsv", "missing_disc_02.tsv")) {
    $dp = Join-Path $transDir $dt
    if (Test-Path $dp) {
        foreach ($tl in (Get-Content $dp -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith("#") })) {
            $p = $tl -split "`t", 2
            if ($p.Count -eq 2 -and $p[0].Trim().Length -gt 0 -and $p[1].Trim().Length -gt 0) {
                $zh = (Sanitize-GBK $p[1].Trim()).Replace('<', '《').Replace('>', '》')
                $discMap[$p[0].Trim()] = $zh
            }
        }
    }
}
Write-Catalog (Join-Path $localeDir "disc_zh_cn.tsv") $discMap
Write-Host "[OK] Loaded $($discMap.Count) NPC hover Discription translations"

# Rebuild all .sm files (prefer backup_orig_sm\ when patch was already installed!)
# The prefix skips bracketed expressions such as [get number("<Korean name>")]: those names are lookup keys
# and must stay Korean, the text to translate is the first quoted string outside brackets.
$cmdRegex = [regex]'^(\s*(?<cmd>talk|add talk|대사준비|add monologue|direct hangul ex|direct hangul2|direct hangul|print hangul|String\.Add)\s*\((?:[^"\[]|\[[^\]]*\])*)"([^"]+)"(.*)$'
$dlgCmdRegex = [regex]'^\s*(talk|add talk|대사준비|add monologue)\s*\('

# Story lines: a full sentence that ends a message block must end with a full stop.
# - add talk (a player choice, spoken as one line) always ends a block
# - talk / 대사준비 / add monologue end a block when the next statement is not the same command;
#   a line followed by the same command is a sentence wrapped onto the next line and stays as is
# Labels are not story text and never end with a full stop when they are a single clause:
# signposts and place names, sound words, menu/action choices and system messages (see Test-LabelText).
function Complete-Sentence([string]$cmd, [string]$kr, [string]$zh, [string[]]$lines, [int]$idx) {
    if (Test-LabelText $cmd $kr) { return Remove-FinalStop $zh }
    if ($cmd -notin @('talk', 'add talk', '대사준비', 'add monologue')) { return $zh }
    $t = $zh.TrimEnd()
    if ($t.Length -eq 0) { return $zh }
    $endsBlock = $true
    if ($cmd -ne 'add talk') {
        for ($j = $idx + 1; $j -lt $lines.Count; $j++) {
            $nx = $lines[$j].Trim()
            if ($nx.Length -eq 0 -or $nx.StartsWith('//')) { continue }
            $nm = $dlgCmdRegex.Match($nx)
            $endsBlock = -not ($nm.Success -and $nm.Groups[1].Value -eq $cmd)
            break
        }
    }
    if (-not $endsBlock) { return $zh }
    $last = $t[$t.Length - 1]
    if ($last -eq [char]0xFF0C) { return $t.Substring(0, $t.Length - 1) + '。' }   # trailing '，'
    if ([int]$last -ge 0x4E00 -and [int]$last -le 0x9FFF) { return $t + '。' }
    return $zh
}

$soundWords = @('똑똑', '꼬르륵', '웅성웅성', '웅성', '소근소근')

# True for text that is not a spoken/narrated sentence (judged on the Korean source):
# - String.Add: system messages ("@7 진주반지를 얻었습니다.")
# - add talk: action choices in plain form ("여행을 계속한다.", "뺨을 때린다.") and bare labels
#   ("프로그램 종료", "이벤트 : 공주의 결혼식"); spoken choices ("그럼 전 이만 가볼께요.") stay story text
# - add monologue: signposts ("남쪽 : 제드", "바이란 입구", "장비변경: 파밀라") and sound words ("웅성웅성")
function Test-LabelText([string]$cmd, [string]$kr) {
    $k = $kr.Trim()
    switch ($cmd) {
        'String.Add' { return $true }
        'add talk' {
            if ($k.Contains('..') -or $k.Contains(',')) { return $false }   # '그럼 전 이만 가볼께요,' is spoken
            $core = $k.TrimEnd('.').TrimEnd()
            if ($core -match '([\uAC00-\uD7A3])다$') {
                $prev = $Matches[1]
                # 계속한다 / 들른다 / 않는다: final consonant ㄴ before 다; 란다 / 단다 are spoken endings
                return (((([int][char]$prev) - 0xAC00) % 28 -eq 4) -and $prev -notin @('란', '단'))
            }
            if ($k -match '[.!?~]') { return $false }
            return ($k -notmatch '(요|다|께|죠|까|지|야|어|네)$')
        }
        'add monologue' {
            if ($k -match '[.!?~,]') { return $false }
            return ($k.Contains(':') -or $k -match '입구$' -or $k -in $soundWords)
        }
    }
    return $false
}

# Drop a final '。' from a single clause (no other sentence punctuation inside); keeps padding spaces
function Remove-FinalStop([string]$zh) {
    $t = $zh.TrimEnd()
    if ($t.Length -lt 2 -or $t[$t.Length - 1] -ne [char]0x3002) { return $zh }
    $body = $t.Substring(0, $t.Length - 1)
    if ($body -match '[，。！？；…、,!?;]') { return $zh }
    return $body + $zh.Substring($t.Length)
}

# ----------------------------------------------------------------------------
# Fixes for bugs in the ORIGINAL scripts (applied to the Korean text before translation)
# - A missing script file makes the engine call Application.Terminate (game silently quits):
#   melroam.sm "introduce a man to Riril" runs ryrl-*.sm, bairan.sm secret door runs bai-dun1.sm,
#   dungeon7.sm "accept the deal" runs arrest0.sm. None of these files ever shipped (cut content).
# - Sound effects named w-ghost / w-magic / w-power only exist as W_GHOST / W_MAGIC / W_POWER.WAV.
# ----------------------------------------------------------------------------
$scriptFixesAll = @(
    @{ Find = 'play WAV("w-ghost")'; Replace = 'play WAV("w_ghost")' },
    @{ Find = 'play WAV("w-magic")'; Replace = 'play WAV("w_magic")' },
    @{ Find = 'play WAV("w-power")'; Replace = 'play WAV("w_power")' }
)
$scriptFixes = @{
    'melroam.sm'  = @(
        @{ Find = 'run script("ryrl-lyn")'; Replace = '' },
        @{ Find = 'run script("ryrl-jun")'; Replace = '' },
        @{ Find = 'run script("ryrl-led")'; Replace = '' },
        @{ Find = 'run script("ryrl-jur")'; Replace = '' }
    )
    'bairan.sm'   = @(
        @{ Find = 'run script("bai-dun1")'
           Replace = "clear monologue(1)`r`n      add monologue(1,`"안쪽은 무너져서 막혀 있어..`",255,255,255)`r`n      set monologue(1,0,1,0)" },
        @{ Find = 'add tlak(47,'; Replace = 'add talk(47,' }                       # typo: choice 47 never offered
    )
    'dungeon7.sm' = @(
        @{ Find = 'add talk(2,"알겠습니다.. 그럼 약속은 꼭 지켜주세요.")'; Replace = '' }
    )
    # Misspelled commands/conditions. The interpreter ignores unknown commands and evaluates an
    # unknown condition as false, so each typo silently drops a choice, a stat change or a branch.
    'matilad.sm'  = @(
        @{ Find = 'add tall(12,'; Replace = 'add talk(12,' }                       # choice 12 never offered
    )
    'saphis6.sm'  = @(
        @{ Find = 'if less then([get var(36)],70)'; Replace = 'if less than([get var(36)],70)' }  # Elphion low-affection branch unreachable
    )
    'medivald.sm' = @(
        @{ Find = 'if not flag is(600)'; Replace = 'if not flag is set(600)' }     # comet rumour shown even after flag 600
    )
    'masters.sm'  = @(
        @{ Find = 'add vat(품위,-3)'; Replace = 'add var(품위,-3)' }                # stat change lost
    )
    'dance0.sm'   = @(
        @{ Find = 'turn perspn('; Replace = 'turn person(' },
        @{ Find = 'set monolougue('; Replace = 'set monologue(' },                # monologue never shown
        @{ Find = 'clear monolougue('; Replace = 'clear monologue(' }
    )
    'tomb0.sm'    = @(
        @{ Find = 'scroll lock()'; Replace = 'lock scroll()' }                    # scroll lock never released
    )
    'anxid.sm'    = @(
        @{ Find = 'scroll lock()'; Replace = 'lock scroll()' }
    )
}
# Original authoring typos: unbalanced quotes in ~30 dialogue/move lines. The engine shows such
# lines garbled (and they could not be matched for translation), so balance them first.
$quoteFixesExact = @(
    @{ Find = "talk('헤헷.. 좋은 하루 되세요!`")";                  Replace = 'talk("헤헷.. 좋은 하루 되세요!")' },
    @{ Find = "계승한 자였다.')";                                  Replace = '계승한 자였다.")' },
    @{ Find = "talk(`"'물-땅-불-바람`"으로";                        Replace = "talk(`"'물-땅-불-바람'으로" },
    @{ Find = "talk(`"'제발이리온`"이라는";                         Replace = "talk(`"'제발이리온'이라는" }
)
$quoteCmd = '(?:talk|add talk|대사준비|add monologue|이동준비)'
$quoteRules = @(
    # cmd(N,text")  -> cmd(N,"text")          (missing opening quote)
    @{ Rx = [regex]('^(\s*' + $quoteCmd + '\s*\([^",()]*,)([^"(),\s][^"]*"(?:,[^"]*)?\)\s*)$'); Rep = '$1"$2' },
    # cmd("text)    -> cmd("text")            (missing closing quote before the parenthesis)
    @{ Rx = [regex]('^(\s*' + $quoteCmd + '\s*\((?:[^"]*,)?"[^"]*?)(\)\s*)$'); Rep = '$1"$2' },
    # cmd("text     -> cmd("text")            (missing closing quote and parenthesis)
    @{ Rx = [regex]('^(\s*' + $quoteCmd + '\s*\((?:[^"]*,)?"[^"]*[^)\s])\s*$'); Rep = '$1")' }
)
function Repair-Quotes([string]$text) {
    foreach ($fx in $quoteFixesExact) { $text = $text.Replace($fx.Find, $fx.Replace) }
    $parts = [regex]::Split($text, '(\r?\n)')
    for ($k = 0; $k -lt $parts.Count; $k += 2) {
        $ln = $parts[$k]
        if ((($ln.Length - $ln.Replace('"', '').Length) % 2) -eq 0 -or $ln.TrimStart().StartsWith('//')) { continue }
        foreach ($r in $quoteRules) {
            if ($r.Rx.IsMatch($ln)) { $parts[$k] = $r.Rx.Replace($ln, $r.Rep); break }
        }
    }
    return ($parts -join '')
}

function Apply-ScriptFixes([string]$fileName, [string]$text) {
    $text = Repair-Quotes $text
    foreach ($fx in $scriptFixesAll) { $text = $text.Replace($fx.Find, $fx.Replace) }
    $key = $fileName.ToLowerInvariant()
    if ($scriptFixes.ContainsKey($key)) {
        foreach ($fx in $scriptFixes[$key]) {
            if (-not $text.Contains($fx.Find)) { Write-Host "[SKIP] Script fix already absent in ${fileName} (fixed upstream?): $($fx.Find)"; continue }
            $text = $text.Replace($fx.Find, $fx.Replace)
        }
    }
    return $text
}

# Split keeping each line's own terminator (a few original scripts mix bare LF into CRLF files)
function Split-Lines([string]$text) {
    $parts = [regex]::Split($text, '(\r?\n)')
    $ls = New-Object System.Collections.Generic.List[string]
    $ss = New-Object System.Collections.Generic.List[string]
    for ($k = 0; $k -lt $parts.Count; $k += 2) {
        $ls.Add($parts[$k])
        $ss.Add($(if ($k + 1 -lt $parts.Count) { $parts[$k + 1] } else { '' }))
    }
    return @($ls.ToArray(), $ss.ToArray())
}
$smSourceDir = $origDataDir
$origSmFiles = Get-ChildItem (Join-Path $smSourceDir "*.sm") | Sort-Object Name
$rebuiltFiles = 0
$totalReplacedLines = 0
$totalDiscReplaced = 0
$totalUntranslatedLines = 0

foreach ($f in $origSmFiles) {
    $srcPath = $f.FullName
    $bakPath = "$srcPath.orig.bak"
    if (Test-Path $bakPath) { $srcPath = $bakPath }

    $origBytes = [System.IO.File]::ReadAllBytes($srcPath)
    $origText  = $cp949.GetString($origBytes)
    $fixedText = Apply-ScriptFixes $f.Name $origText
    $changed   = ($fixedText -cne $origText)
    $origText  = $fixedText
    $lines, $seps = Split-Lines $origText

    $ms = New-Object System.IO.MemoryStream
    $inDisc = $false
    for ($idx = 0; $idx -lt $lines.Count; $idx++) {
        $line = $lines[$idx]
        $handled = $false

        # Handle Discription <...> blocks (single-line or multi-line)
        if (-not $inDisc -and $line -match '^(?i)(\s*Discription\s*<)(.*)$') {
            $pre = $Matches[1]
            $rest = $Matches[2]
            $closeIdx = $rest.IndexOf('>')
            if ($closeIdx -ge 0) {
                $inner = $rest.Substring(0, $closeIdx)
                $suf   = $rest.Substring($closeIdx)
                $trimInner = $inner.Trim()
                if ($discMap.ContainsKey($trimInner)) {
                    $bPre = $cp949.GetBytes($pre)
                    $bTxt = $cp936Safe.GetBytes($discMap[$trimInner])
                    $bSuf = $cp949.GetBytes($suf)
                    $ms.Write($bPre, 0, $bPre.Length)
                    $ms.Write($bTxt, 0, $bTxt.Length)
                    $ms.Write($bSuf, 0, $bSuf.Length)
                    $changed = $true; $handled = $true; $totalDiscReplaced++
                }
            } else {
                $inDisc = $true
                $trimRest = $rest.Trim()
                if ($discMap.ContainsKey($trimRest)) {
                    $bPre = $cp949.GetBytes($pre)
                    $bTxt = $cp936Safe.GetBytes($discMap[$trimRest])
                    $ms.Write($bPre, 0, $bPre.Length)
                    $ms.Write($bTxt, 0, $bTxt.Length)
                    $changed = $true; $handled = $true; $totalDiscReplaced++
                }
            }
        } elseif ($inDisc) {
            $closeIdx = $line.IndexOf('>')
            if ($closeIdx -ge 0) {
                $inDisc = $false
                $inner = $line.Substring(0, $closeIdx)
                $suf   = $line.Substring($closeIdx)
                $lead  = if ($inner -match '^(\s*)') { $Matches[1] } else { '' }
                $trimInner = $inner.Trim()
                if ($discMap.ContainsKey($trimInner)) {
                    $bPre = $cp949.GetBytes($lead)
                    $bTxt = $cp936Safe.GetBytes($discMap[$trimInner])
                    $bSuf = $cp949.GetBytes($suf)
                    $ms.Write($bPre, 0, $bPre.Length)
                    $ms.Write($bTxt, 0, $bTxt.Length)
                    $ms.Write($bSuf, 0, $bSuf.Length)
                    $changed = $true; $handled = $true; $totalDiscReplaced++
                }
            } else {
                $lead = if ($line -match '^(\s*)') { $Matches[1] } else { '' }
                $trimLine = $line.Trim()
                if ($discMap.ContainsKey($trimLine)) {
                    $bPre = $cp949.GetBytes($lead)
                    $bTxt = $cp936Safe.GetBytes($discMap[$trimLine])
                    $ms.Write($bPre, 0, $bPre.Length)
                    $ms.Write($bTxt, 0, $bTxt.Length)
                    $changed = $true; $handled = $true; $totalDiscReplaced++
                }
            }
        }

        if (-not $handled) {
            $m = if ($line -notmatch '^\s*//') { $cmdRegex.Match($line) } else { [System.Text.RegularExpressions.Match]::Empty }
            if ($m.Success -and $m.Groups[2].Value -match '[\uAC00-\uD7A3]') {
                $kr = $m.Groups[2].Value
                if ($smMap.ContainsKey($kr)) {
                    $zhLine = Complete-Sentence $m.Groups['cmd'].Value $kr $smMap[$kr] $lines $idx
                    $bPre = $cp949.GetBytes($m.Groups[1].Value + '"')
                    $bTxt = $cp936Safe.GetBytes($zhLine)
                    $bSuf = $cp949.GetBytes('"' + $m.Groups[3].Value)
                    $ms.Write($bPre, 0, $bPre.Length)
                    $ms.Write($bTxt, 0, $bTxt.Length)
                    $ms.Write($bSuf, 0, $bSuf.Length)
                    $changed = $true
                    $totalReplacedLines++
                } else {
                    $bLine = $cp949.GetBytes($line)
                    $ms.Write($bLine, 0, $bLine.Length)
                    $totalUntranslatedLines++
                }
            } else {
                $bLine = $cp949.GetBytes($line)
                $ms.Write($bLine, 0, $bLine.Length)
            }
        }
        $bSep = $cp949.GetBytes($seps[$idx]); $ms.Write($bSep, 0, $bSep.Length)
    }
    if ($changed) {
        [System.IO.File]::WriteAllBytes((Join-Path $outData $f.Name), $ms.ToArray())
        $rebuiltFiles++
    }
    $ms.Dispose()
}
Write-Host "[OK] Rebuilt $rebuiltFiles .sm files ($totalReplacedLines dialogue + $totalDiscReplaced NPC hover lines translated, $totalUntranslatedLines remaining)"

# ============================================================================
# 2b. Merge plain-text Credits/Bonus/Title .sm files & Shop descriptions
# ============================================================================
$plainSrc = Join-Path $chunkDir "plain_chunk_01.tsv"
$plainTr  = Join-Path $transDir "plain_chunk_01.tsv"
$plainMap = Read-Catalog (Join-Path $localeDir "plain_zh_cn.tsv")
if ((Test-Path $plainSrc) -and (Test-Path $plainTr)) {
    $tMap = @{}
    foreach ($tl in (Get-Content $plainTr -Encoding UTF8 | Where-Object { $_ })) {
        $p = $tl -split "`t", 2
        if ($p.Count -eq 2 -and $p[1].Length -gt 0) { $tMap[$p[0].Trim()] = $p[1] }
    }
    foreach ($sl in (Get-Content $plainSrc -Encoding UTF8 | Where-Object { $_ })) {
        $p = $sl -split "`t", 2
        if ($p.Count -eq 2 -and $tMap.ContainsKey($p[0].Trim())) {
            $plainMap[$p[1]] = Sanitize-GBK $tMap[$p[0].Trim()]
        }
    }
}
Write-Catalog (Join-Path $localeDir "plain_zh_cn.tsv") $plainMap
$plainFiles = @('staff0.sm','byulbram.sm','SMGAL.SM','LOGO.SM','PROLOG1.SM','PROLOG2.SM','title.sm','TITLE0.SM','title1.sm','title2.sm','title3.sm','title4.sm','TITLE5.SM','title6.sm','title7.sm','title8.sm','title9.sm','title10.sm','title11.sm','title12.sm','title13.sm')
$plainRebuilt = 0
foreach ($fn in $plainFiles) {
    $srcPath = Join-Path $origDataDir $fn
    if (-not (Test-Path $srcPath)) { continue }
    $origText = $cp949.GetString([System.IO.File]::ReadAllBytes($srcPath))
    $lines, $seps = Split-Lines $origText
    $ms = New-Object System.IO.MemoryStream
    $changed = $false
    for ($idx = 0; $idx -lt $lines.Count; $idx++) {
        $line = $lines[$idx]
        if ($plainMap.ContainsKey($line)) {
            $bTxt = $cp936Safe.GetBytes($plainMap[$line])
            $ms.Write($bTxt, 0, $bTxt.Length)
            $changed = $true
        } else {
            $bLine = $cp949.GetBytes($line)
            $ms.Write($bLine, 0, $bLine.Length)
        }
        $bSep = $cp949.GetBytes($seps[$idx]); $ms.Write($bSep, 0, $bSep.Length)
    }
    if ($changed) {
        [System.IO.File]::WriteAllBytes((Join-Path $outData $fn), $ms.ToArray())
        $plainRebuilt++
    }
    $ms.Dispose()
}

$shopSrc = Join-Path $chunkDir "shop_chunk_01.tsv"
$shopTr  = Join-Path $transDir "shop_chunk_01.tsv"
$shopMap = Read-Catalog (Join-Path $localeDir "shop_zh_cn.tsv")
if ((Test-Path $shopSrc) -and (Test-Path $shopTr)) {
    $tMap = @{}
    foreach ($tl in (Get-Content $shopTr -Encoding UTF8 | Where-Object { $_ })) {
        $p = $tl -split "`t", 2
        if ($p.Count -eq 2 -and $p[1].Length -gt 0) { $tMap[$p[0].Trim()] = $p[1] }
    }
    foreach ($sl in (Get-Content $shopSrc -Encoding UTF8 | Where-Object { $_ })) {
        $p = $sl -split "`t", 2
        if ($p.Count -eq 2 -and $tMap.ContainsKey($p[0].Trim())) {
            $shopMap[$p[1]] = Sanitize-GBK $tMap[$p[0].Trim()]
        }
    }
}
Write-Catalog (Join-Path $localeDir "shop_zh_cn.tsv") $shopMap
$shopRebuilt = 0
$shopDir = $origDataDir
foreach ($f in (Get-ChildItem $shopDir -Filter "*.sm" | Where-Object { $_.Name -match '(?i)-(foo|ite|wep)\d\.sm$|^item|^village' })) {
    $origText = $cp949.GetString([System.IO.File]::ReadAllBytes($f.FullName))
    $lines, $seps = Split-Lines $origText
    $ms = New-Object System.IO.MemoryStream
    $changed = $false
    for ($idx = 0; $idx -lt $lines.Count; $idx++) {
        $line = $lines[$idx]
        if ($line -match '^(\s{4,})(\S.*)$' -and $line -notmatch "^\s*'" -and $shopMap.ContainsKey($Matches[2].Trim())) {
            $bPre = $cp949.GetBytes($Matches[1])
            $bTxt = $cp936Safe.GetBytes($shopMap[$Matches[2].Trim()])
            $ms.Write($bPre, 0, $bPre.Length)
            $ms.Write($bTxt, 0, $bTxt.Length)
            $changed = $true
        } else {
            $bLine = $cp949.GetBytes($line)
            $ms.Write($bLine, 0, $bLine.Length)
        }
        $bSep = $cp949.GetBytes($seps[$idx]); $ms.Write($bSep, 0, $bSep.Length)
    }
    if ($changed) {
        [System.IO.File]::WriteAllBytes((Join-Path $outData $f.Name), $ms.ToArray())
        $shopRebuilt++
    }
    $ms.Dispose()
}
Write-Host "[OK] Rebuilt $plainRebuilt plain-text Credits/Bonus .sm files and $shopRebuilt shop .sm files"

# ============================================================================
# 3. Localized images, DLLs, font, optional BGM, WAV fix script, install/uninstall scripts
# ============================================================================
& (Join-Path $repoRoot "tools\build_images.ps1") -GameDir $GameDir -OrigDataDir $pristineDataDir

# Ship every 4.0.3 file the steps above did not already produce (scripts without Korean text,
# STATUS.JPG, gate.jpg, sounds), plus the v4.0.3 exe and Gogma.dat for the game folder.
foreach ($n in $upstreamData) {
    if (-not (Test-Path (Join-Path $outData $n))) { Copy-Item (Join-Path $origDataDir $n) (Join-Path $outData $n) -Force }
}
Copy-Item (Join-Path $upstreamDir "hergloria.exe") (Join-Path $outDir "hergloria.exe") -Force
if (Test-Path (Join-Path $upstreamDir "Gogma.dat")) { Copy-Item (Join-Path $upstreamDir "Gogma.dat") (Join-Path $outDir "Gogma.dat") -Force }

# Dialogue portraits: the CD ships FACEBMP.bmp / FACEBMP2.BMP as all-black placeholders, so the engine
# blits nothing next to the dialogue box. Use the full portrait sheets when present (repo root or patch\data).
foreach ($face in @("FACEBMP.bmp", "FACEBMP2.BMP")) {
    $src = @((Join-Path $upstreamDir "data\$face"), (Join-Path $repoRoot $face)) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($src) { Copy-Item $src (Join-Path $outData $face) -Force; Write-Host "[OK] Portrait sheet $face" }
    else { Write-Warning "$face not found (repo root or patch\data): dialogue portraits stay blank." }
}

Copy-Item (Join-Path $repoRoot "build\gloria_hook\version.dll") (Join-Path $outDir "version.dll") -Force
Copy-Item (Join-Path $repoRoot "build\gloria_ddraw\ddraw.dll")  (Join-Path $outDir "ddraw.dll")   -Force
Copy-Item (Join-Path $repoRoot "src\gloria_ddraw\gloria_video.ini") (Join-Path $outDir "gloria_video.ini") -Force
Copy-Item (Join-Path $repoRoot "tools\fix_wav_filenames.ps1")   (Join-Path $outDir "fix_wav_filenames.ps1") -Force
Copy-Item (Join-Path $repoRoot "tools\extract_cd3_bgm.ps1")     (Join-Path $outDir "extract_cd3_bgm.ps1") -Force

$fontSrc = Join-Path $repoRoot "assets\LXGWWenKaiMonoGBScreen.ttf"
$licSrc  = Join-Path $repoRoot "assets\LXGWWenKai_OFL.txt"
if (Test-Path $fontSrc) {
    Copy-Item $fontSrc (Join-Path $outData "gloria_font.ttf") -Force
    if (Test-Path $licSrc) { Copy-Item $licSrc (Join-Path $outData "gloria_font_OFL.txt") -Force }
}
# BGM extracted by tools\extract_cd3_bgm.ps1 (build\music) is bundled only for local installs;
# do not redistribute these copyrighted tracks.
$musicSrc = Join-Path $repoRoot "build\music"
if (-not $Release -and (Test-Path (Join-Path $musicSrc "track02.wav"))) {
    $musicOut = Join-Path $outDir "music"
    New-Item -ItemType Directory -Force -Path $musicOut | Out-Null
    Copy-Item (Join-Path $musicSrc "track*.wav") $musicOut -Force
    Write-Host "[OK] Bundled BGM from build\music"
}

# Files the patch adds that the original game does not have: never back them up, delete them on uninstall.
# ASCII names only: cmd.exe reads the list; a stray non-ASCII sound file is just left behind on uninstall.
$patchOnly = @(Get-ChildItem $outData -File | Where-Object { -not (Test-Path (Join-Path $pristineDataDir $_.Name)) -and $_.Name -match '^[\x20-\x7E]+$' } | ForEach-Object { $_.Name })
[System.IO.File]::WriteAllText((Join-Path $outDir "patch_new_files.txt"), (($patchOnly | Sort-Object) -join "`r`n") + "`r`n", [System.Text.Encoding]::ASCII)

# One-click installer (CD1+CD2+CD3 -> game + BGM + patch). Built with the csc.exe that ships with
# .NET Framework 4.x, so no Visual Studio is needed. The patch (data\, DLLs, patch_new_files.txt) is
# embedded as patch.zip so GloriaSetup.exe works on its own from any folder.
$csc = @("$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe", "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
$setupSrc = Join-Path $repoRoot "src\gloria_setup"
if ($csc) {
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $patchZip = Join-Path $repoRoot "build\gloria_setup_patch.zip"
    if (Test-Path $patchZip) { Remove-Item $patchZip -Force }
    $zip = [System.IO.Compression.ZipFile]::Open($patchZip, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        $entries = @(Get-ChildItem $outData -File | ForEach-Object { @($_.FullName, "data/$($_.Name)") }) +
            @("version.dll", "ddraw.dll", "gloria_video.ini", "hergloria.exe", "Gogma.dat", "patch_new_files.txt" | Where-Object { Test-Path (Join-Path $outDir $_) } |
                ForEach-Object { @((Join-Path $outDir $_), $_) })
        for ($i = 0; $i -lt $entries.Count; $i += 2) {
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $entries[$i], $entries[$i + 1], [System.IO.Compression.CompressionLevel]::Optimal)
        }
    } finally { $zip.Dispose() }
    & $csc /nologo /target:winexe /optimize+ /codepage:65001 /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.IO.Compression.dll `
        "/win32manifest:$(Join-Path $setupSrc 'app.manifest')" "/win32icon:$(Join-Path $repoRoot 'assets\game.ico')" `
        "/resource:$(Join-Path $repoRoot 'assets\logo_cn_alpha.png'),logo.png" "/resource:$patchZip,patch.zip" `
        "/out:$(Join-Path $outDir 'GloriaSetup.exe')" (Join-Path $setupSrc "GloriaSetup.cs") (Join-Path $setupSrc "SetupUI.cs")
    if ($LASTEXITCODE -ne 0) { throw "GloriaSetup.exe failed to compile" }
    Remove-Item $patchZip -Force
    Write-Host "[OK] Built GloriaSetup.exe (standalone, patch embedded)"
} else {
    Write-Warning ".NET Framework 4 csc.exe not found: GloriaSetup.exe was not built (install_patch.bat still works)."
}

# Batch files must be CRLF + ASCII: cmd.exe misparses LF-only scripts.
function Write-Bat([string]$path, [string]$text) {
    $text = ($text -replace "`r`n", "`n") -replace "`n", "`r`n"
    [System.IO.File]::WriteAllText($path, $text, [System.Text.Encoding]::ASCII)
}

$manifestInputs = (Get-Content (Join-Path $repoRoot "manifest\inputs.json") -Raw -Encoding UTF8 | ConvertFrom-Json).inputs
$exeSha    = $manifestInputs | Where-Object { $_.role -eq "installed_exe" } | Select-Object -ExpandProperty sha256
$exeSha403 = $manifestInputs | Where-Object { $_.role -eq "patched_exe" } | Select-Object -ExpandProperty sha256

$batFindTarget = @'
@echo off
setlocal EnableExtensions
set "TARGET="
if not "%~1"=="" set "TARGET=%~1"
if not defined TARGET if exist "%~dp0hergloria.exe" set "TARGET=%~dp0"
if not defined TARGET if exist "%~dp0..\hergloria.exe" set "TARGET=%~dp0.."
if not defined TARGET if exist "C:\Program Files (x86)\hergloria\hergloria.exe" set "TARGET=C:\Program Files (x86)\hergloria"
if not defined TARGET if exist "C:\Program Files\hergloria\hergloria.exe" set "TARGET=C:\Program Files\hergloria"
if not defined TARGET (
    echo hergloria.exe was not found in the default folder.
    set /p "TARGET=Please enter or drag your hergloria game folder here: "
)
set "TARGET=%TARGET:"=%"
if "%TARGET:~-1%"=="\" set "TARGET=%TARGET:~0,-1%"
if not exist "%TARGET%\hergloria.exe" (
    echo [ERROR] hergloria.exe not found in "%TARGET%"
    pause
    exit /b 1
)
copy /y nul "%TARGET%\data\.gloria_write_test" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Cannot write to "%TARGET%". Right-click this file and choose "Run as administrator".
    pause
    exit /b 1
)
del /f /q "%TARGET%\data\.gloria_write_test" >nul 2>&1
'@

$installBat = $batFindTarget + @'

set "EXEHASH="
for /f "skip=1 delims=" %%H in ('certutil -hashfile "%TARGET%\hergloria.exe" SHA256 2^>nul') do if not defined EXEHASH set "EXEHASH=%%H"
if defined EXEHASH set "EXEHASH=%EXEHASH: =%"
set "KNOWNEXE="
if /i "%EXEHASH%"=="@@EXE_SHA@@" set "KNOWNEXE=1"
if /i "%EXEHASH%"=="@@EXE_SHA_403@@" set "KNOWNEXE=1"
if not defined KNOWNEXE (
    echo [WARNING] hergloria.exe is neither the Korean v4.0.0 nor the v4.0.3 build.
    echo           It will be replaced by the bundled v4.0.3 executable ^(the original is backed up^).
    choice /c YN /m "Install anyway"
    if errorlevel 2 exit /b 1
)

echo [1/4] Backing up original files (first install only)...
if not exist "%TARGET%\backup_orig_sm" (
    mkdir "%TARGET%\backup_orig_sm"
    xcopy /y /q "%TARGET%\data\*.sm" "%TARGET%\backup_orig_sm\" >nul
    if exist "%TARGET%\data\prologue.sm.orig.bak" copy /y "%TARGET%\data\prologue.sm.orig.bak" "%TARGET%\backup_orig_sm\prologue.sm" >nul
)
if not exist "%TARGET%\backup_orig_data" mkdir "%TARGET%\backup_orig_data"
for %%F in ("%~dp0data\*") do (
    findstr /i /x /l /c:"%%~nxF" "%~dp0patch_new_files.txt" >nul 2>&1
    if errorlevel 1 (
        if /i not "%%~xF"==".sm" if exist "%TARGET%\data\%%~nxF" if not exist "%TARGET%\backup_orig_data\%%~nxF" copy /y "%TARGET%\data\%%~nxF" "%TARGET%\backup_orig_data\" >nul
    ) else (
        if exist "%TARGET%\backup_orig_data\%%~nxF" del /f /q "%TARGET%\backup_orig_data\%%~nxF" >nul 2>&1
    )
)

echo [2/4] Installing v4.0.3 executable + No-CD / DirectDraw / Chinese hook DLLs...
if not exist "%TARGET%\backup_orig_root" (
    mkdir "%TARGET%\backup_orig_root"
    copy /y "%TARGET%\hergloria.exe" "%TARGET%\backup_orig_root\" >nul
    if exist "%TARGET%\Gogma.dat" copy /y "%TARGET%\Gogma.dat" "%TARGET%\backup_orig_root\" >nul
)
copy /y "%~dp0hergloria.exe" "%TARGET%\hergloria.exe" >nul || goto :copyfail
if exist "%~dp0Gogma.dat" copy /y "%~dp0Gogma.dat" "%TARGET%\Gogma.dat" >nul || goto :copyfail
del /f /q "%TARGET%\ddraw.ini" 2>nul
copy /y "%~dp0version.dll" "%TARGET%\version.dll" >nul || goto :copyfail
copy /y "%~dp0ddraw.dll"   "%TARGET%\ddraw.dll"   >nul || goto :copyfail
if not exist "%TARGET%\gloria_video.ini" copy /y "%~dp0gloria_video.ini" "%TARGET%\gloria_video.ini" >nul

echo [3/4] Installing Chinese scripts, localized images, and UI dictionary...
xcopy /y /q "%~dp0data\*" "%TARGET%\data\" >nul || goto :copyfail

echo [4/4] Installing CD3 BGM tracks (if present) and normalizing Korean WAV filenames...
set "MUSICSRC="
if exist "%~dp0music\track02.wav" set "MUSICSRC=%~dp0music"
if not defined MUSICSRC if exist "%~dp0..\music\track02.wav" set "MUSICSRC=%~dp0..\music"
if defined MUSICSRC (
    if not exist "%TARGET%\music" mkdir "%TARGET%\music"
    xcopy /y /q /d "%MUSICSRC%\track*.wav" "%TARGET%\music\" >nul
) else (
    echo        No BGM found: the game runs silently without music\track02.wav..track24.wav.
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_wav_filenames.ps1" -GameDir "%TARGET%"

echo.
echo [DONE] Chinese + No-CD patch installed to "%TARGET%"
echo Run "%TARGET%\hergloria.exe" directly (no Locale Emulator required).
echo Tip: drag the border / maximize to scale; Alt+Enter toggles borderless fullscreen.
pause
exit /b 0

:copyfail
echo [ERROR] Copy failed. Close the game and run this file as administrator.
pause
exit /b 1
'@
$installBat = $installBat.Replace("@@EXE_SHA_403@@", $exeSha403).Replace("@@EXE_SHA@@", $exeSha)

# Players extract BGM from their own CD3 image (.mds + .mdf) into music\ next to the installer.
$bgmBat = @'
@echo off
setlocal EnableExtensions
set "MDS=%~1"
if not defined MDS set /p "MDS=Drag your CD3 image (.mds, with the .mdf beside it) here and press Enter: "
set "MDS=%MDS:"=%"
if not exist "%MDS%" (
    echo [ERROR] File not found: "%MDS%"
    pause
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0extract_cd3_bgm.ps1" -MdsPath "%MDS%" -OutDir "%~dp0music"
if errorlevel 1 (
    echo [ERROR] BGM extraction failed.
    pause
    exit /b 1
)
echo [DONE] BGM extracted to "%~dp0music". Now run install_patch.bat (or run it again).
pause
'@
Write-Bat (Join-Path $outDir "extract_bgm.bat") $bgmBat
Write-Bat (Join-Path $outDir "install_patch.bat") $installBat

$uninstallBat = $batFindTarget + @'

if exist "%TARGET%\backup_orig_root" (
    xcopy /y /q "%TARGET%\backup_orig_root\*" "%TARGET%\" >nul
    rmdir /s /q "%TARGET%\backup_orig_root"
)
if exist "%TARGET%\backup_orig_sm\*.sm" (
    xcopy /y /q "%TARGET%\backup_orig_sm\*.sm" "%TARGET%\data\" >nul
    rmdir /s /q "%TARGET%\backup_orig_sm"
)
if exist "%TARGET%\backup_orig_data" (
    for %%F in ("%~dp0data\*") do (
        if /i not "%%~xF"==".sm" if not exist "%TARGET%\backup_orig_data\%%~nxF" del /f /q "%TARGET%\data\%%~nxF" 2>nul
    )
    xcopy /y /q "%TARGET%\backup_orig_data\*" "%TARGET%\data\" >nul
    rmdir /s /q "%TARGET%\backup_orig_data"
)
for /f "usebackq delims=" %%N in ("%~dp0patch_new_files.txt") do del /f /q "%TARGET%\data\%%N" 2>nul
del /f /q "%TARGET%\version.dll" "%TARGET%\ddraw.dll" "%TARGET%\ddraw.ini" "%TARGET%\gloria_video.ini" "%TARGET%\data\ui_zh_cn.tsv" "%TARGET%\data\gloria_font.ttf" "%TARGET%\data\gloria_font_OFL.txt" 2>nul
echo [OK] Patch removed and original scripts/images restored (the music folder was kept).
pause
'@
Write-Bat (Join-Path $outDir "uninstall_patch.bat") $uninstallBat

Write-Host "[OK] Full patch staged at $outDir"
