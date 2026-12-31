# Builds NamRig.exe on Windows.
#   .\build.ps1          build
#   .\build.ps1 -Test    build and run the tests
param (
    [switch] $Test,
    [string] $BuildFolder = "$env:LOCALAPPDATA\NamRig\build"
)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

function Run {
    $program, $rest = $args
    & $program @rest
    if ($LASTEXITCODE -ne 0) { throw "$program failed ($LASTEXITCODE)" }
}

Run cmake -S . -B $BuildFolder -G "Visual Studio 17 2022" -A x64
if ($Test) {
    Run cmake --build $BuildFolder --config Release --parallel
    Run ctest --test-dir $BuildFolder -C Release -j 4 --output-on-failure
} else {
    Run cmake --build $BuildFolder --config Release --parallel --target NamRig
}
Write-Host "Built: $(Resolve-Path "$BuildFolder/NamRig_artefacts/Release/NamRig.exe")"
