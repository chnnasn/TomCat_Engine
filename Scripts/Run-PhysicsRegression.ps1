param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Release",
    [ValidateSet("x64")]
    [string]$Platform = "x64",
    [string]$CMakePath = ""
)

$ErrorActionPreference = "Stop"
$repositoryRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "CMakeTools.ps1")

Push-Location $repositoryRoot
try {
    $regressions = @("PhysicsRegression", "SpriteAssetRegression")
    Invoke-TomCatCMakeBuild -RepositoryRoot $repositoryRoot -Configuration $Configuration `
        -Targets $regressions -CMakePath $CMakePath

    foreach ($regression in $regressions) {
        $testOutputDir = Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target $regression
        $testExecutable = Join-Path $testOutputDir "$regression.exe"
        if (-not (Test-Path -LiteralPath $testExecutable)) {
            throw "$regression executable was not produced: $testExecutable"
        }

        & $testExecutable
        if ($LASTEXITCODE -ne 0) {
            throw "$regression reported one or more failures."
        }
    }
}
finally {
    Pop-Location
}
