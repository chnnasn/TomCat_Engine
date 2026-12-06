param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',

    [string]$BuildDirectory = '',

    [string]$OutputDirectory = '',

    [string]$DotNetPath = 'dotnet'
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = [System.IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
Set-Location -LiteralPath $repositoryRoot
if (-not $BuildDirectory) {
    $BuildDirectory = Join-Path $repositoryRoot 'build\web-managed-native'
}
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $repositoryRoot 'build\web-managed'
}
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)

function Invoke-Checked {
    param(
        [Parameter(Mandatory)] [string]$Executable,
        [Parameter(Mandatory)] [string[]]$Arguments,
        [Parameter(Mandatory)] [string]$Description
    )
    & $Executable @Arguments
    $commandSucceeded = $?
    $nativeExitCode = $LASTEXITCODE
    if (-not $commandSucceeded -or ($null -ne $nativeExitCode -and $nativeExitCode -ne 0)) {
        throw "$Description failed with exit code $nativeExitCode."
    }
}

$dotnet = Get-Command $DotNetPath -ErrorAction SilentlyContinue
if (-not $dotnet) {
    throw "The .NET SDK executable was not found: $DotNetPath"
}
$sdkListOutput = @(& $dotnet.Source --list-sdks 2>&1)
$sdkListSucceeded = $?
$sdkListExitCode = $LASTEXITCODE
$installedSdkVersions = @($sdkListOutput | ForEach-Object {
    if ($_ -match '^\s*([^\s]+)\s+\[') { $Matches[1] }
})
$dotNet10Versions = @($installedSdkVersions | Where-Object { $_ -match '^10\.' })
$sdkVersionOutput = @(& $dotnet.Source --version 2>&1)
$sdkVersionSucceeded = $?
$sdkVersionExitCode = $LASTEXITCODE
$sdkVersion = ($sdkVersionOutput | Select-Object -First 1).Trim()
if (-not $sdkListSucceeded -or ($null -ne $sdkListExitCode -and $sdkListExitCode -ne 0) -or
    -not $sdkVersionSucceeded -or ($null -ne $sdkVersionExitCode -and $sdkVersionExitCode -ne 0) -or
    $dotNet10Versions.Count -eq 0 -or $sdkVersion -notmatch '^10\.') {
    $installedText = if ($installedSdkVersions.Count -eq 0) { 'none' } else { $installedSdkVersions -join ', ' }
    throw "TomCat Web requires a .NET 10 SDK selected by global.json. Resolved version was '$sdkVersion'. Installed SDKs: $installedText."
}
$workloads = @(& $dotnet.Source workload list 2>&1)
$workloadListSucceeded = $?
$workloadListExitCode = $LASTEXITCODE
if (-not $workloadListSucceeded -or
    ($null -ne $workloadListExitCode -and $workloadListExitCode -ne 0) -or
    -not ($workloads -match '(?m)^wasm-tools\s')) {
    throw "The .NET 10 wasm-tools workload is missing. Install it in the engine build environment with 'dotnet workload install wasm-tools'; browser users do not install it."
}

$cmake = Get-Command 'cmake' -ErrorAction SilentlyContinue
$ninja = Get-Command 'ninja' -ErrorAction SilentlyContinue
if (-not $cmake) {
    throw 'CMake must be available in the engine build environment.'
}
if (-not $ninja) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $installation = (& $vswhere -latest -products * -property installationPath |
            Select-Object -First 1).Trim()
        $bundledNinja = Join-Path $installation 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
        if (Test-Path -LiteralPath $bundledNinja -PathType Leaf) {
            $env:PATH = (Split-Path -Parent $bundledNinja) + ';' + $env:PATH
            $ninja = Get-Command 'ninja' -ErrorAction SilentlyContinue
        }
    }
}
if (-not $ninja) {
    throw 'Ninja was not found on PATH or in the latest Visual Studio installation.'
}

# Resolve the same workload packs that dotnet publish uses. Picking the newest
# pack on disk (or emcmake on PATH) can mix .NET 10 objects with a .NET 11 linker.
$project = Join-Path $repositoryRoot 'Managed\TomCat.WebHost\TomCat.WebHost.csproj'
$toolchainOutput = @(& $dotnet.Source msbuild $project -nologo -p:EMSDK_PATH= `
    '-getProperty:EmscriptenSdkToolsPath,EmscriptenNodeToolsPath,EmscriptenPythonToolsPath,EmscriptenCacheSdkCacheDir')
if ($LASTEXITCODE -ne 0) {
    throw "Could not resolve the .NET $sdkVersion Web toolchain: $($toolchainOutput -join [Environment]::NewLine)"
}
$toolchain = ($toolchainOutput -join [Environment]::NewLine | ConvertFrom-Json).Properties
foreach ($property in @('EmscriptenSdkToolsPath', 'EmscriptenNodeToolsPath',
        'EmscriptenPythonToolsPath', 'EmscriptenCacheSdkCacheDir')) {
    if (-not $toolchain.$property -or -not (Test-Path -LiteralPath $toolchain.$property -PathType Container)) {
        throw "The selected wasm-tools workload has no valid ${property}: $($toolchain.$property)"
    }
}
$tools = [System.IO.Path]::GetFullPath($toolchain.EmscriptenSdkToolsPath)
$env:EMSDK_PATH = $tools.TrimEnd('\', '/') + '\'
$env:EMSDK_PYTHON = Join-Path $toolchain.EmscriptenPythonToolsPath 'python.exe'
$env:DOTNET_EMSCRIPTEN_LLVM_ROOT = Join-Path $tools 'bin'
$env:DOTNET_EMSCRIPTEN_NODE_JS = Join-Path $toolchain.EmscriptenNodeToolsPath 'bin\node.exe'
$env:DOTNET_EMSCRIPTEN_BINARYEN_ROOT = $tools
$env:EM_CACHE = $toolchain.EmscriptenCacheSdkCacheDir
$env:FROZEN_CACHE = 'true'
$emcmakeExecutable = Join-Path $tools 'emscripten\emcmake.bat'
if (-not (Test-Path -LiteralPath $emcmakeExecutable -PathType Leaf)) {
    throw "The wasm-tools Emscripten launcher is missing: $emcmakeExecutable"
}
Write-Host "Using .NET $sdkVersion Web toolchain: $tools"

New-Item -ItemType Directory -Path $BuildDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
Invoke-Checked $emcmakeExecutable @(
    $cmake.Source, '-S', (Join-Path $repositoryRoot 'Web'), '-B', $BuildDirectory,
    '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Configuration"
) 'Emscripten CMake configure'
Invoke-Checked $cmake.Source @(
    '--build', $BuildDirectory, '--target', 'tomcat_managed_web_entrypoints', 'tomcat_player',
    '--config', $Configuration, '--parallel'
) 'TomCat Web native archive build'

$requiredArchives = @(
    'libtomcat_managed_web_entrypoints.a',
    'libtc_player_core.a',
    'libtc_yaml.a',
    'libbox2d.a',
    'libtc_jolt.a'
)
$archives = New-Object 'System.Collections.Generic.List[string]'
foreach ($archiveName in $requiredArchives) {
    $matches = @(Get-ChildItem -LiteralPath $BuildDirectory -Recurse -File -Filter $archiveName)
    if ($matches.Count -ne 1) {
        throw "Expected exactly one $archiveName below $BuildDirectory; found $($matches.Count)."
    }
    [void]$archives.Add($matches[0].FullName.Replace('\', '/'))
}

$rootForEmcc = $repositoryRoot.Replace('\', '/')
$outputForMsbuild = $OutputDirectory.Replace('\', '/')
Invoke-Checked $dotnet.Source @(
    'publish', $project, '-c', $Configuration, '-r', 'browser-wasm',
    '--nologo', '-nodeReuse:false',
    '-p:UseSharedCompilation=false',
    '-p:NuGetAudit=false',
    "-p:WasmAppDir=$outputForMsbuild",
    "-p:TomCatWebEntrypointsArchive=$($archives[0])",
    "-p:TomCatWebPlayerCoreArchive=$($archives[1])",
    "-p:TomCatWebYamlArchive=$($archives[2])",
    "-p:TomCatWebBox2dArchive=$($archives[3])",
    "-p:TomCatWebJoltArchive=$($archives[4])",
    "-p:TomCatRepositoryRoot=$rootForEmcc"
) '.NET browser-wasm publish'

$frameworkDirectory = Join-Path $OutputDirectory '_framework'
if (-not (Test-Path -LiteralPath $frameworkDirectory -PathType Container)) {
    throw "The browser framework output directory was not generated: $frameworkDirectory"
}

Write-Host "TomCat managed Web runtime published to $OutputDirectory"
Write-Host 'Deploy the complete directory with COOP: same-origin and COEP: require-corp headers.'
