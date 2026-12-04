$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path (Join-Path $scriptDir "..\..")
$outDir = Join-Path $repoRoot "build\gloria_hook"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvarsall.bat not found at $vcvars"
}

$cpp = Join-Path $scriptDir "version_proxy.cpp"
$def = Join-Path $scriptDir "version.def"
$outDll = Join-Path $outDir "version.dll"
$outObj = Join-Path $outDir "version_proxy.obj"

$cmd = "`"$vcvars`" x64_x86 && cl.exe /nologo /utf-8 /O2 /MT /EHsc /W4 /LD `"$cpp`" /Fo`"$outObj`" /Fe`"$outDll`" /link user32.lib gdi32.lib"
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}
Write-Host "Built $outDll ($( (Get-Item $outDll).Length ) bytes)"
