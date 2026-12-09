# Shared CMake helpers for Windows desktop builds, regressions, and packaging.
. (Join-Path $PSScriptRoot 'ReleaseArtifactTools.ps1')

function Resolve-TomCatCMake {
    param([string]$CMakePath = '')

    if ($CMakePath) {
        if (-not (Test-Path -LiteralPath $CMakePath -PathType Leaf)) {
            throw "CMake was not found: $CMakePath"
        }
        return (Resolve-Path -LiteralPath $CMakePath).Path
    }
    if ($env:CMAKE -and (Test-Path -LiteralPath $env:CMAKE -PathType Leaf)) {
        return (Resolve-Path -LiteralPath $env:CMAKE).Path
    }
    $command = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    foreach ($candidate in @(
            'C:\Program Files\CMake\bin\cmake.exe',
            'D:\CMake\bin\cmake.exe')) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return $candidate
        }
    }
    throw 'CMake was not found. Install CMake 3.22+ or pass -CMakePath.'
}

function Get-TomCatBuildDirectory {
    param(
        [Parameter(Mandatory)][string]$RepositoryRoot,
        [string]$BuildDirectory = ''
    )

    if ($BuildDirectory) {
        return [System.IO.Path]::GetFullPath($BuildDirectory)
    }
    return (Join-Path $RepositoryRoot 'build\windows')
}

function Get-TomCatTargetOutputDirectory {
    param(
        [Parameter(Mandatory)][string]$RepositoryRoot,
        [Parameter(Mandatory)][string]$Configuration,
        [Parameter(Mandatory)][string]$Target,
        [string]$BuildDirectory = ''
    )

    $buildDir = Get-TomCatBuildDirectory -RepositoryRoot $RepositoryRoot -BuildDirectory $BuildDirectory
    return (Join-Path $buildDir "bin\$Configuration\$Target")
}

function Invoke-TomCatCMakeConfigure {
    param(
        [Parameter(Mandatory)][string]$RepositoryRoot,
        [string]$BuildDirectory = '',
        [string]$CMakePath = '',
        [string]$Generator = '',
        [switch]$Force
    )

    $cmake = Resolve-TomCatCMake -CMakePath $CMakePath
    $buildDir = Get-TomCatBuildDirectory -RepositoryRoot $RepositoryRoot -BuildDirectory $BuildDirectory
    $cacheFile = Join-Path $buildDir 'CMakeCache.txt'
    if (-not $Force -and (Test-Path -LiteralPath $cacheFile -PathType Leaf)) {
        return $buildDir
    }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $configureArgs = @('-S', $RepositoryRoot, '-B', $buildDir, '-A', 'x64')
    if ($Generator) {
        $configureArgs = @('-S', $RepositoryRoot, '-B', $buildDir, '-G', $Generator, '-A', 'x64')
    } elseif (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $instances = & $vswhere -all -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json
        if ($LASTEXITCODE -eq 0 -and $instances) {
            $capabilities = & $cmake -E capabilities | ConvertFrom-Json
            if ($LASTEXITCODE -eq 0 -and $capabilities -and $capabilities.generators) {
                $vs2022 = @($instances | Where-Object { ([version]$_.installationVersion).Major -eq 17 } | Sort-Object { [version]$_.installationVersion } -Descending | Select-Object -First 1)
                $vs2022Gen = $capabilities.generators | Where-Object { $_.name -eq 'Visual Studio 17 2022' } | Select-Object -First 1 -ExpandProperty name
                if ($vs2022.Count -gt 0 -and $vs2022Gen) {
                    $selection = [pscustomobject]@{
                        Generator = $vs2022Gen
                        InstallationPath = $vs2022[0].installationPath
                    }
                } else {
                    $selection = Select-TomCatVisualStudioGenerator -Instances @($instances) -Generators $capabilities.generators
                }
                $configureArgs = @(
                    '-S', $RepositoryRoot,
                    '-B', $buildDir,
                    '-G', $selection.Generator,
                    '-A', 'x64',
                    "-DCMAKE_GENERATOR_INSTANCE=$($selection.InstallationPath)"
                )
            }
        }
    }

    & $cmake @configureArgs | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "CMake configure failed (exit $LASTEXITCODE)."
    }
    return $buildDir
}

function Invoke-TomCatCMakeBuild {
    param(
        [Parameter(Mandatory)][string]$RepositoryRoot,
        [ValidateSet('Debug', 'Release', 'Dist')]
        [string]$Configuration = 'Release',
        [string[]]$Targets = @(),
        [string]$BuildDirectory = '',
        [string]$CMakePath = '',
        [switch]$Reconfigure
    )

    $cmake = Resolve-TomCatCMake -CMakePath $CMakePath
    $buildDir = Invoke-TomCatCMakeConfigure -RepositoryRoot $RepositoryRoot -BuildDirectory $BuildDirectory -CMakePath $cmake -Force:$Reconfigure
    $buildArgs = @('--build', $buildDir, '--config', $Configuration, '--parallel')
    if ($Targets.Count -gt 0) {
        $buildArgs += '--target'
        $buildArgs += $Targets
    }
    & $cmake @buildArgs
    if ($LASTEXITCODE -ne 0) {
        throw "CMake build failed for [$($Targets -join ', ')] ($Configuration, exit $LASTEXITCODE)."
    }
}
