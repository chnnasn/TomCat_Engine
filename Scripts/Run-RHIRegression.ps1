param(
    [ValidateSet('auto', 'opengl', 'vulkan')][string]$Backend = 'vulkan',
    [ValidateSet('Debug', 'Release', 'Dist')][string]$Configuration = 'Release',
    [switch]$Validation,
    [switch]$MultiViewport,
    [switch]$Editor3D,
    [string]$Device = '',
    [string]$MsBuildPath = ''
)
$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
if (-not $MsBuildPath) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $MsBuildPath = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild/**/Bin/MSBuild.exe' | Select-Object -First 1
}
if (-not $MsBuildPath -or -not (Test-Path -LiteralPath $MsBuildPath)) { throw 'MSBuild is unavailable' }
$savedEnvironment = @{}
foreach ($name in @('TC_RENDERER', 'TC_VULKAN_VALIDATION', 'TC_VULKAN_DEVICE', 'TC_RHI_TEST_VIEWPORTS', 'TC_IMGUI_VIEWPORTS', 'PATH')) {
    $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
Push-Location $repositoryRoot
try {
    & ./vendor/premake/bin/premake5.exe --file=Tests/premake5.lua vs2022
    if ($LASTEXITCODE -ne 0) { throw 'Premake failed' }
    $targets='/t:RHIRegression;Renderer3DRegression'
    if ($Editor3D) { $targets+=';Editor3DRegression' }
    & $MsBuildPath Tests/Tests.sln $targets /m:4 "/p:Configuration=$Configuration" /p:Platform=x64 /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'RHI/3D regression build failed' }
    $env:TC_RENDERER = $Backend
    $env:TC_VULKAN_VALIDATION = if ($Validation -and $Backend -ne 'opengl') { '1' } else { $null }
    $env:TC_VULKAN_DEVICE = $Device
    $env:TC_RHI_TEST_VIEWPORTS = if ($MultiViewport) { '1' } else { $null }
    $env:TC_IMGUI_VIEWPORTS = $null
    $env:PATH = (Join-Path $repositoryRoot 'vendor/VulkanSDK/Bin') + ';' + $env:PATH
    & "Tests/bin/$Configuration-windows-x86_64/RHIRegression/RHIRegression.exe"
    if ($LASTEXITCODE -ne 0) { throw "RHI regression failed ($Backend, exit $LASTEXITCODE)" }
    $renderer3DArguments = @('--gpu')
    if ($Backend -ne 'auto') { $renderer3DArguments += @('--expect-backend', $Backend) }
    & "Tests/bin/$Configuration-windows-x86_64/Renderer3DRegression/Renderer3DRegression.exe" @renderer3DArguments
    if ($LASTEXITCODE -ne 0) { throw "3D regression failed ($Backend, exit $LASTEXITCODE)" }
    if ($Editor3D) {
        & "Tests/bin/$Configuration-windows-x86_64/Editor3DRegression/Editor3DRegression.exe"
        if ($LASTEXITCODE -ne 0) { throw "3D editor regression failed ($Backend, exit $LASTEXITCODE)" }
    }
}
finally {
    foreach ($name in $savedEnvironment.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnvironment[$name], 'Process') }
    Pop-Location
}
