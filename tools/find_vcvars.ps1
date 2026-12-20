# Locate vcvarsall.bat of any installed Visual Studio 2017+ edition with the x86/x64 C++ toolset.
# Usage: . (Join-Path $repoRoot "tools\find_vcvars.ps1"); $vcvars = Find-VcVarsAll
function Find-VcVarsAll {
    if ($env:GLORIA_VCVARSALL -and (Test-Path $env:GLORIA_VCVARSALL)) { return $env:GLORIA_VCVARSALL }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
        if ($installPath) {
            $p = Join-Path $installPath "VC\Auxiliary\Build\vcvarsall.bat"
            if (Test-Path $p) { return $p }
        }
    }

    foreach ($ver in @("2022", "2019")) {
        foreach ($root in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
            foreach ($ed in @("BuildTools", "Community", "Professional", "Enterprise")) {
                $p = Join-Path $root "Microsoft Visual Studio\$ver\$ed\VC\Auxiliary\Build\vcvarsall.bat"
                if (Test-Path $p) { return $p }
            }
        }
    }
    throw "vcvarsall.bat not found. Install Visual Studio 2019/2022 (any edition) with 'Desktop development with C++', or set GLORIA_VCVARSALL to its full path."
}
