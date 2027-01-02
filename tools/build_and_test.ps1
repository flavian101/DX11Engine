# Builds the engine from nothing and runs the tests that need no graphics card. GitHub runs this for every push (.github/workflows/build.yml), and it does the
# same here:
#
#   powershell -ExecutionPolicy Bypass -File tools/build_and_test.ps1                          everything in Development, then the tests
#   powershell -ExecutionPolicy Bypass -File tools/build_and_test.ps1 -Configuration Release   the editor and the game as they are shipped, no tests
#
# It builds into build/ci, so it leaves the folder you work with alone. Development and not Debug: the asserts are on in both, and the tests are ten times as
# fast. The tests that need a graphics card are for a computer that has one: ctest --preset vs2022-gpu.
param(
    [ValidateSet('Development', 'Release')] [string] $Configuration = 'Development',
    [int] $Jobs = 0                          # how many files and tests at once; 0 = what the computer has
)
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot)
if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }

function Invoke-Step([string] $what, [scriptblock] $step) {
    Write-Host "==== $what"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    & $step
    if ($LASTEXITCODE -ne 0) { Write-Host "==== ${what}: FAILED ($LASTEXITCODE)"; exit 1 }
    Write-Host ("==== {0}: {1:n1} minutes" -f $what, $clock.Elapsed.TotalMinutes)
}

# The newest Visual Studio with a C++ compiler, and what its "Developer Prompt" sets.
if (-not $env:VSCMD_VER) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $studio = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $studio) { throw 'no Visual Studio with the C++ workload was found' }
    & $env:ComSpec /c "`"$studio\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
        $name, $value = $_ -split '=', 2
        if ($name -and $null -ne $value) { Set-Item -LiteralPath "env:$name" -Value $value }
    }
    $tools = "$studio\Common7\IDE\CommonExtensions\Microsoft\CMake"
    $env:PATH += ";$tools\CMake\bin;$tools\Ninja"
    Write-Host "Visual Studio: $studio (compiler $env:VCToolsVersion)"
}

Invoke-Step 'Configure' { cmake --preset ci }
if ($Configuration -eq 'Release') {
    Invoke-Step 'Build the editor and the game' { cmake --build --preset ci-release --target Editor Game -j $Jobs -- -k 0 }
}
else {
    Invoke-Step 'Build' { cmake --build --preset ci-development --target Editor Game dx_tests -j $Jobs -- -k 0 }
    Invoke-Step 'Tests that need no graphics card' { ctest --preset ci-unit -j $Jobs }
}
