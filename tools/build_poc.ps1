param(
    [string]$GameDir = "C:\Program Files (x86)\hergloria"
)
$ErrorActionPreference = "Stop"
[System.Text.Encoding]::RegisterProvider([System.Text.CodePagesEncodingProvider]::Instance)
$cp949 = [System.Text.Encoding]::GetEncoding(949)
$cp936 = [System.Text.Encoding]::GetEncoding(936)

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
$pocDir   = Join-Path $repoRoot "build\poc_patch"
$dataDir  = Join-Path $pocDir "data"
New-Item -ItemType Directory -Force -Path $dataDir | Out-Null

# 1. Verify original prologue.sm hash (prefer .orig.bak if PoC was already installed)
$bakPrologue  = Join-Path $GameDir "data\prologue.sm.orig.bak"
$origPrologue = if (Test-Path $bakPrologue) { $bakPrologue } else { Join-Path $GameDir "data\prologue.sm" }
if (-not (Test-Path $origPrologue)) { throw "Original prologue.sm not found at $origPrologue" }
$actualHash = (Get-FileHash $origPrologue -Algorithm SHA256).Hash.ToLower()
$expectedHash = "1d049a23fb773382056c31cc8b34f5f89b16fad3e6f32d1e3edf168164ac5e9b"
if ($actualHash -ne $expectedHash) {
    throw "prologue.sm hash mismatch! Expected $expectedHash, got $actualHash"
}

# 2. Load translation table
$entries = Get-Content (Join-Path $repoRoot "locales\zh-CN\poc_prologue.json") -Raw -Encoding UTF8 | ConvertFrom-Json
$map = @{}
foreach ($e in $entries) { $map[$e.source] = $e.target }

# 3. Replace ONLY quoted display text inside direct hangul ex(...) and 대사준비(...)
#    Preserve all non-display lines in original CP949 bytes!
$origBytes = [System.IO.File]::ReadAllBytes($origPrologue)
$origText  = $cp949.GetString($origBytes)
$lines     = $origText.Split(@("`r`n"), [System.StringSplitOptions]::None)

$outStream = New-Object System.IO.MemoryStream
$replacedCount = 0
for ($idx = 0; $idx -lt $lines.Count; $idx++) {
    $line = $lines[$idx]
    $m = [regex]::Match($line, '^(\s*(?:대사준비|direct hangul ex)\s*\([^"]*)"([^"]+)"(.*)$')
    if ($m.Success -and $map.ContainsKey($m.Groups[2].Value)) {
        $prefix = $m.Groups[1].Value
        $target = $map[$m.Groups[2].Value]
        $suffix = $m.Groups[3].Value
        $bPre = $cp949.GetBytes($prefix + '"')
        $bTxt = $cp936.GetBytes($target)
        $bSuf = $cp949.GetBytes('"' + $suffix)
        $outStream.Write($bPre, 0, $bPre.Length)
        $outStream.Write($bTxt, 0, $bTxt.Length)
        $outStream.Write($bSuf, 0, $bSuf.Length)
        $replacedCount++
    } else {
        $bLine = $cp949.GetBytes($line)
        $outStream.Write($bLine, 0, $bLine.Length)
    }
    if ($idx -lt $lines.Count - 1) {
        $outStream.WriteByte(0x0D)
        $outStream.WriteByte(0x0A)
    }
}

if ($replacedCount -ne $entries.Count) {
    throw "Expected $($entries.Count) replacements in prologue.sm, got $replacedCount"
}
$outPrologue = Join-Path $dataDir "prologue.sm"
[System.IO.File]::WriteAllBytes($outPrologue, $outStream.ToArray())
Write-Host "[OK] Built PoC prologue.sm ($replacedCount/$($entries.Count) lines translated)"

# 4. Copy version.dll
$verDll = Join-Path $repoRoot "build\gloria_hook\version.dll"
if (-not (Test-Path $verDll)) { throw "version.dll not built yet; run src\gloria_hook\build.ps1 first" }
Copy-Item $verDll (Join-Path $pocDir "version.dll") -Force

# 5. Copy our own native 16-bit RGB565 ddraw.dll (no cnc-ddraw or ddraw.ini needed!)
$ddrawDll = Join-Path $repoRoot "build\gloria_ddraw\ddraw.dll"
if (-not (Test-Path $ddrawDll)) { throw "gloria_ddraw ddraw.dll not built yet; run src\gloria_ddraw\build.ps1 first" }
Copy-Item $ddrawDll (Join-Path $pocDir "ddraw.dll") -Force
Remove-Item (Join-Path $pocDir "ddraw.ini") -ErrorAction SilentlyContinue

# 6. Create install / uninstall helper batch scripts for UAC-protected Program Files (x86)
$installBat = @'
@echo off
setlocal
set "TARGET=C:\Program Files (x86)\hergloria"
if not exist "%TARGET%\hergloria.exe" (
    echo [ERROR] hergloria.exe not found in "%TARGET%"
    pause
    exit /b 1
)
if not exist "%TARGET%\data\prologue.sm.orig.bak" (
    copy /y "%TARGET%\data\prologue.sm" "%TARGET%\data\prologue.sm.orig.bak" >nul
)
del /f /q "%TARGET%\ddraw.ini" 2>nul
copy /y "%~dp0version.dll" "%TARGET%\version.dll" >nul
copy /y "%~dp0ddraw.dll" "%TARGET%\ddraw.dll" >nul
copy /y "%~dp0data\prologue.sm" "%TARGET%\data\prologue.sm" >nul
if errorlevel 1 (
    echo [ERROR] Copy failed. Please right-click install_poc.bat and choose "Run as administrator".
    pause
    exit /b 1
)
echo [OK] PoC patch installed to "%TARGET%".
echo You can now run "%TARGET%\hergloria.exe" (no CD or Locale Emulator required).
echo Tip: Drag window border or Maximize to scale; press Alt+Enter for borderless fullscreen.
pause
'@
[System.IO.File]::WriteAllText((Join-Path $pocDir "install_poc.bat"), $installBat, [System.Text.Encoding]::ASCII)

$uninstallBat = @'
@echo off
setlocal
set "TARGET=C:\Program Files (x86)\hergloria"
if exist "%TARGET%\data\prologue.sm.orig.bak" (
    move /y "%TARGET%\data\prologue.sm.orig.bak" "%TARGET%\data\prologue.sm" >nul
)
del /f /q "%TARGET%\version.dll" "%TARGET%\ddraw.dll" "%TARGET%\ddraw.ini" "%TARGET%\gloria_hook.log" 2>nul
echo [OK] PoC patch removed and original prologue.sm restored.
pause
'@
[System.IO.File]::WriteAllText((Join-Path $pocDir "uninstall_poc.bat"), $uninstallBat, [System.Text.Encoding]::ASCII)

Write-Host "[OK] PoC patch staged at $pocDir"
Get-ChildItem $pocDir -Recurse | Select-Object FullName, Length | Format-Table -AutoSize
