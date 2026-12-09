param(
    [ValidateSet("Debug", "Release", "Dist")]
    [string]$Configuration = "Release",

    [ValidateSet("x64")]
    [string]$Platform = "x64",

    [string]$CMakePath = "",

    # Capture the full console output to build\logs\regressions-<timestamp>.log
    # so local runs stop leaving ad-hoc *.log files in the repository root.
    [switch]$Log
)

$ErrorActionPreference = "Stop"
$repositoryRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "ManagedReleaseTools.ps1")
. (Join-Path $PSScriptRoot "CMakeTools.ps1")

function Invoke-Checked {
    param(
        [Parameter(Mandatory)]
        [string]$Name,

        [Parameter(Mandatory)]
        [scriptblock]$Action
    )

    Write-Host ""
    Write-Host "== $Name =="
    & $Action
    if ($LASTEXITCODE -ne 0) {
        throw "$Name failed (exit $LASTEXITCODE)."
    }
}

function Invoke-NativeRegression {
    param([Parameter(Mandatory)][string]$Name, [string[]]$Arguments = @())
    $targetDir = Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target $Name
    $executable = Join-Path $targetDir "$Name.exe"
    if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
        throw "$Name executable was not produced: $executable"
    }
    # CI runners lack a modern GPU driver. Stage the verified software driver
    # beside test executables only; it must never enter Editor/Player packages.
    if ($env:TC_TEST_OPENGL_DIRECTORY) {
        $driver = Join-Path $env:TC_TEST_OPENGL_DIRECTORY 'opengl32.dll'
        if (-not (Test-Path -LiteralPath $driver -PathType Leaf)) { throw "Missing test OpenGL driver: $driver" }
        Get-ChildItem -LiteralPath $env:TC_TEST_OPENGL_DIRECTORY -Filter '*.dll' -File |
            Copy-Item -Destination $targetDir -Force
    }
    Invoke-Checked -Name $Name -Action { & $executable @Arguments }
}

Push-Location $repositoryRoot
$transcriptStarted = $false
$savedRenderer = $env:TC_RENDERER
try {
    # Keep this broad suite reproducible on CI's software OpenGL driver. Desktop
    # automatic selection is covered separately by Run-BackendSelectionRegression.
    $env:TC_RENDERER = 'opengl'
    if ($Log) {
        $logDirectory = Join-Path $repositoryRoot "build\logs"
        New-Item -ItemType Directory -Force -Path $logDirectory | Out-Null
        $transcriptPath = Join-Path $logDirectory `
            ("regressions-" + (Get-Date -Format "yyyyMMdd-HHmmss") + ".log")
        Start-Transcript -Path $transcriptPath | Out-Null
        $transcriptStarted = $true
        Write-Host "Logging regression output to $transcriptPath"
    }
    Invoke-Checked -Name "Generated component proxy bindings" -Action {
        & (Join-Path $PSScriptRoot "Generate-Component-Proxies.ps1") -Check
    }

    Invoke-Checked -Name "Managed Release build" -Action {
        Build-TomCatManagedRelease -RepositoryRoot $repositoryRoot
    }

    $dotnet = Assert-DotNet10Sdk
    $savedLegacyPhysics = $env:TC_TEST_LEGACY_PHYSICS3D
    try {
        foreach ($table in @('current', 'legacy')) {
            $env:TC_TEST_LEGACY_PHYSICS3D = if ($table -eq 'legacy') { '1' } else { '0' }
            Invoke-Checked -Name "TomCat.Managed.Regression ($table Physics3D table)" -Action {
                & $dotnet run --project "Managed\TomCat.Managed.Regression\TomCat.Managed.Regression.csproj" `
                    --configuration Release --no-build
            }
        }
    } finally {
        $env:TC_TEST_LEGACY_PHYSICS3D = $savedLegacyPhysics
    }

    Invoke-Checked -Name "Configure unified CMake build" -Action {
        [void](Invoke-TomCatCMakeConfigure -RepositoryRoot $repositoryRoot -CMakePath $CMakePath)
    }
    Invoke-Checked -Name "Build native apps and regressions" -Action {
        Invoke-TomCatCMakeBuild -RepositoryRoot $repositoryRoot -Configuration $Configuration `
            -Targets @('tc_apps', 'tc_tests') -CMakePath $CMakePath
    }

    $cliDir = Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target 'TomCatCLI'
    $cli = Join-Path $cliDir "TomCatCLI.exe"
    Invoke-Checked -Name "TomCatCLI command-line smoke" -Action {
        & $cli --help
    }
    $templateBuilder = Join-Path $PSScriptRoot "Build-PlayerTemplate.ps1"
    if (-not (Test-Path -LiteralPath $templateBuilder -PathType Leaf)) {
        throw "Player Template builder was not found: $templateBuilder"
    }
    $buildDir = Get-TomCatBuildDirectory -RepositoryRoot $repositoryRoot
    $templateOutput = Join-Path $buildDir "bin\$Configuration\PlayerTemplateRegression"
    Invoke-Checked -Name "Generate and validate Player Template" -Action {
        & $templateBuilder -Configuration $Configuration -Destination $templateOutput
    }

    Invoke-NativeRegression -Name "Renderer3DRegression"
    Invoke-NativeRegression -Name "Renderer3DRegression" -Arguments '--gpu', '--expect-backend', 'opengl'
    Invoke-NativeRegression -Name "Editor3DRegression"
    Invoke-NativeRegression -Name "PhysicsRegression"
    Invoke-NativeRegression -Name "Physics3DRegression"
    Invoke-NativeRegression -Name "SpriteAssetRegression"
    Invoke-NativeRegression -Name "Advanced2DRegression"
    Invoke-NativeRegression -Name "ScriptCompilerRegression"
    Invoke-NativeRegression -Name "P0SafetyRegression"
    Invoke-NativeRegression -Name "SaveDataRegression"
    Invoke-NativeRegression -Name "SceneMigrationRegression"
    Invoke-NativeRegression -Name "ModuleSdkRegression"
    Invoke-NativeRegression -Name "EditorRecoveryRegression"
    Invoke-NativeRegression -Name "AudioRegression"
    Invoke-NativeRegression -Name "ImporterRegression"
    Invoke-NativeRegression -Name "InputRegression"
    Invoke-NativeRegression -Name "ProfilerRegression"

    # Vulkan GPU/layer coverage is available through Run-RHIRegression.ps1.
    Invoke-NativeRegression -Name "RHIRegression"

    $playerSmoke = Join-Path $PSScriptRoot "Run-CSharpPlayerSmoke.ps1"
    if (-not (Test-Path -LiteralPath $playerSmoke -PathType Leaf)) {
        throw "Player cook/start smoke runner was not found: $playerSmoke"
    }
    Invoke-Checked -Name "Player cook/start smoke" -Action {
        & $playerSmoke -Configuration $Configuration -RequirePlayer
    }

    Write-Host ""
    Write-Host "== Complete-game verification (CoinRunner) =="
    & (Join-Path $PSScriptRoot "Run-CoinRunnerSmoke.ps1") -Configuration $Configuration
    if ($LASTEXITCODE -ne 0) {
        throw "CoinRunner complete-game smoke failed (exit $LASTEXITCODE)."
    }

    & (Join-Path $PSScriptRoot "Run-ModulePublishSmoke.ps1") -Configuration $Configuration
    if ($LASTEXITCODE -ne 0) { throw "Module publishing smoke failed." }
    Invoke-Checked -Name "Native automation workflow" -Action {
        & (Join-Path $PSScriptRoot "Run-AutomationRegression.ps1") -Configuration $Configuration -SkipBuild
    }
    Write-Host "All TomCat regressions passed."
}
finally {
    $env:TC_RENDERER = $savedRenderer
    if ($transcriptStarted) {
        Stop-Transcript | Out-Null
    }
    Pop-Location
}
