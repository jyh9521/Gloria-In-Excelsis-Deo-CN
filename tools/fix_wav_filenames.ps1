param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria"
)
$ErrorActionPreference = "Stop"
if ($PSVersionTable.PSVersion.Major -ge 6) {
    [System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
}
$sjis   = [System.Text.Encoding]::GetEncoding(932)
$cp936  = [System.Text.Encoding]::GetEncoding(936)
$cp1252 = [System.Text.Encoding]::GetEncoding(1252)
$cp949  = [System.Text.Encoding]::GetEncoding(949)

$dataDir = Join-Path $GameDir "data"
if (-not (Test-Path $dataDir)) { throw "Data dir not found: $dataDir" }

# Phase 1: Exact repair rules for CP949 filenames that contain bytes invalid in Shift-JIS
# (e.g. E1..FE lead bytes that Japanese Windows turned into U+30FB '・' or swallowed ASCII chars).
# Each rule handles BOTH fresh CP932 Setup_Gloria.exe names (m1) AND previously half-converted names (m2).
$exactRenames = @{
    # Main menu hover voices (START / LOAD / EXIT)
    'ｻﾎｿ鋻ﾃﾀﾛ.wav'                       = '새로운시작.wav'
    '새로웝矛작.wav'                         = '새로운시작.wav'
    'ﾀﾌｾ鏞ﾏｱ・wav'                          = '이어하기.wav'
    '이엉豺콅E.wav'                          = '이어하기.wav'
    '이엉豺콅Ewav'                           = '이어하기.wav'
    'ﾁｾｷ・wav'                              = '종료.wav'
    '종톩E.wav'                              = '종료.wav'
    '종톩Ewav'                               = '종료.wav'
    # Named special SFX / voice lines
    'ｳ・ﾙｽｺﾅｩ_ｿｽ.wav'                     = '노바스크_웃음.wav'
    'ﾆｳﾀﾚﾆ・wav'                          = '폭풍자폭.wav'
    '폭풍자?Ewav'                            = '폭풍자폭.wav'
    'ｴ朗ﾉﾀﾌｿﾀ.wav'                         = '더블케이오.wav'
    '더빚禪이오.wav'                         = '더블케이오.wav'
    'ｸﾁﾄ｡ｻ・・wav'                          = '망치산적.wav'
    '망치퍊E갋.wav'                           = '망치산적.wav'
    'ｹﾐｷｹｳｪ011(ﾁ､ｽﾄﾀｸｷﾎｵｵﾀ・ﾏｸｶ).wav'       = '밀레나011(정식으로도전하마).wav'
    'ｹﾐｷｹｳｪ_ｳｻｰ｡ｵｵｿﾍﾁﾖﾁ・wav'               = '밀레나_내가도와주지.wav'
    '밀레나_내가도와주햨E.wav'               = '밀레나_내가도와주지.wav'
    'ｹﾐｷｹｳｪ010(ｱﾗｳ狆ｮｰ戓ﾔｲｲｴﾏｱ・.wav'       = '밀레나010(그녀석과함께니까).wav'
    '밀레나010(그녀석과함께니콅E.wav'        = '밀레나010(그녀석과함께니까).wav'
    'ｹﾐｷｹｳｪ013(ﾄｮﾀｻﾁｻｺﾁﾁ・.wav'           = '밀레나013(칼을좀빌려줘).wav'
    '밀레나013(칼을좀빌려햨E.wav'            = '밀레나013(칼을좀빌려줘).wav'
    'ｹﾐｷｹｳｪ014(ｰ昤ｶｿｫｻ酳ｹｷﾁﾁﾖｸｶ).wav'   = '밀레나014(고마워무사히돌려주마).wav'
    '밀레나014(과陶워무사히돌려주마).wav'    = '밀레나014(고마워무사히돌려주마).wav'
    'ﾁ・ｾﾆｽｺﾆ莊ﾂﾀｻｽ盡・wav'              = '쥬농_아스페디온을쓸라.wav'
}

$prefixRules = @(
    @{ From = 'ｳ・ﾙｽｺﾅｩ';        To = '노바스크' }
    @{ From = '퀋E母뵀쯠tk';     To = '노바스크atk' }
    @{ From = 'ｽｺﾇﾁｶ・ｺ';      To = '스프라녹스' }
    @{ From = '스프라퀋E튮tk';   To = '스프라녹스atk' }
    @{ From = 'ﾁ・ｮｿ､';          To = '쥬리엘' }
    @{ From = 'ﾁ・ﾙｽｺ';          To = '쥬다스' }
    @{ From = '햨E母튮tk';       To = '쥬다스atk' }
    @{ From = '햨E母튶it';       To = '쥬다스hit' }
    @{ From = 'ﾁ・tt';         To = '쥬농att' }
    @{ From = 'ﾁ・it';         To = '쥬농hit' }
    @{ From = 'ﾁ・・';           To = '쥬농0' }
    @{ From = '햨E갋';           To = '쥬농0' }
    @{ From = 'ｱﾃｼ・';           To = '궁수0' }
    @{ From = '궁펯E';           To = '궁수0' }
    @{ From = 'ｸｮｳﾗｸ｣ｵ・';       To = '리네르드0' }
    @{ From = '리네르탛E';       To = '리네르드0' }
    @{ From = 'ｸｶｹｻ・';         To = '마법사0' }
    @{ From = '마법퍊E';         To = '마법사0' }
    @{ From = 'ｺｴｻ・';           To = '병사0' }
    @{ From = '병퍊E';           To = '병사0' }
    @{ From = 'ｻ・・';           To = '산적0' }
    @{ From = '퍊E갋';           To = '산적0' }
    @{ From = 'ｾﾆｽｺｰ｡ｵ・';       To = '아스가드0' }
    @{ From = '아스가탛E';       To = '아스가드0' }
    @{ From = 'ﾀﾚｻﾇｼ・';     To = '자색의숙녀0' }
    @{ From = '자색의숙퀋E';     To = '자색의숙녀0' }
)

$files = Get-ChildItem $dataDir -File
$fixed = 0
$skipped = 0

foreach ($f in $files) {
    $name = $f.Name
    $newName = $null

    if ($exactRenames.ContainsKey($name)) {
        $newName = $exactRenames[$name]
    } else {
        foreach ($rule in $prefixRules) {
            if ($name.StartsWith($rule.From, [System.StringComparison]::Ordinal)) {
                $newName = $rule.To + $name.Substring($rule.From.Length)
                break
            }
        }
    }

    # Phase 2: Multi-locale recovery for remaining mojibake WAV filenames:
    # - Chinese Windows (CP936/GBK): pure CJK mojibake (no Hangul, no half-width Katakana)
    # - English/Western Windows (CP1252): Latin-1 mojibake
    # - Japanese Windows (CP932/SJIS): half-width Katakana / SJIS mojibake
    if (-not $newName) {
        if ($name -match '^[\x20-\x7E]+$') { continue }
        if ($name -match '[\uAC00-\uD7A3]') { continue }
        $srcEnc = $null
        if ($name -match '[\uFF61-\uFF9F\u3040-\u30FF]') {
            if ($name.Contains([char]0x30FB)) { continue } # Never lossily convert U+30FB
            $srcEnc = $sjis
        } elseif ($name -match '[\u4E00-\u9FFF]') {
            $srcEnc = $cp936
        } elseif ($name -match '[\u0080-\u00FF\u2018-\u2122]') {
            $srcEnc = $cp1252
        }
        if ($srcEnc) {
            $rawBytes = $srcEnc.GetBytes($name)
            $krName   = $cp949.GetString($rawBytes)
            if ($krName -notmatch '\.wav$' -and $krName -match 'wav$') {
                $krName = $krName -replace '(?i)([^.])wav$', '$1.wav'
            }
            if ($krName -match '[\uAC00-\uD7A3]' -and $krName -notmatch '[\uFFFD<>:"/\\|?*]') {
                $newName = $krName
            }
        }
    }

    if ($newName -and $newName -ne $name) {
        $dstPath = Join-Path $dataDir $newName
        if (-not (Test-Path -LiteralPath $dstPath)) {
            Rename-Item -LiteralPath $f.FullName -NewName $newName
            $fixed++
        } else {
            $skipped++
        }
    }
}
Write-Host "[OK] Fixed $fixed Korean WAV filenames in $dataDir (skipped $skipped)"
