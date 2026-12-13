param(
    [ValidateSet('auto', 'opengl', 'vulkan')][string]$Backend = 'vulkan',
    [ValidateSet('Debug', 'Release', 'Dist')][string]$Configuration = 'Release',
    [switch]$Validation,
    [switch]$MultiViewport,
    [switch]$Editor3D,
    [string]$Device = '',
    [string]$CMakePath = ''
)
$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'CMakeTools.ps1')
$savedEnvironment = @{}
foreach ($name in @('TC_RENDERER', 'TC_VULKAN_VALIDATION', 'TC_VULKAN_DEVICE', 'TC_OPENGL_DEVICE', 'TC_RHI_TEST_VIEWPORTS', 'TC_IMGUI_VIEWPORTS', 'PATH')) {
    $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
Push-Location $repositoryRoot
try {
    $targets = @('RHIRegression', 'Renderer3DRegression')
    if ($Editor3D) { $targets += 'Editor3DRegression' }
    Invoke-TomCatCMakeBuild -RepositoryRoot $repositoryRoot -Configuration $Configuration -Targets $targets -CMakePath $CMakePath
    $env:TC_RENDERER = $Backend
    $env:TC_VULKAN_VALIDATION = if ($Validation -and $Backend -ne 'opengl') { '1' } else { $null }
    $env:TC_VULKAN_DEVICE = $Device
    $env:TC_OPENGL_DEVICE = $Device
    $env:TC_RHI_TEST_VIEWPORTS = if ($MultiViewport) { '1' } else { $null }
    $env:TC_IMGUI_VIEWPORTS = $null
    $env:PATH = (Join-Path $repositoryRoot 'vendor/VulkanSDK/Bin') + ';' + $env:PATH
    $rhiExe = Join-Path (Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target 'RHIRegression') 'RHIRegression.exe'
    $rhiArguments = @()
    if ($Backend -ne 'auto') { $rhiArguments += @('--expect-backend', $Backend) }
    & $rhiExe @rhiArguments
    if ($LASTEXITCODE -ne 0) { throw "RHI regression failed ($Backend, exit $LASTEXITCODE)" }
    $renderer3DArguments = @('--gpu')
    if ($Backend -ne 'auto') { $renderer3DArguments += @('--expect-backend', $Backend) }
    $renderer3DExe = Join-Path (Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target 'Renderer3DRegression') 'Renderer3DRegression.exe'
    & $renderer3DExe @renderer3DArguments
    if ($LASTEXITCODE -ne 0) { throw "3D regression failed ($Backend, exit $LASTEXITCODE)" }
    if ($Editor3D) {
        $editor3DExe = Join-Path (Get-TomCatTargetOutputDirectory -RepositoryRoot $repositoryRoot -Configuration $Configuration -Target 'Editor3DRegression') 'Editor3DRegression.exe'
        & $editor3DExe
        if ($LASTEXITCODE -ne 0) { throw "3D editor regression failed ($Backend, exit $LASTEXITCODE)" }
    }
}
finally {
    foreach ($name in $savedEnvironment.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnvironment[$name], 'Process') }
    Pop-Location
}
