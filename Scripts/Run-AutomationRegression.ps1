param(
    [ValidateSet('Debug','Release','Dist')][string]$Configuration = 'Release',
    [switch]$SkipBuild,
    [switch]$SkipTemplate,
    [string]$Python = 'python',
    [string]$CMakePath = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'CMakeTools.ps1')
$editorDirectory = Get-TomCatTargetOutputDirectory -RepositoryRoot $root -Configuration $Configuration -Target 'TomCatInut'
$editor = Join-Path $editorDirectory 'TomCatInut.exe'
if (-not $SkipBuild) {
    Invoke-TomCatCMakeBuild -RepositoryRoot $root -Configuration $Configuration -Targets @('TomCatInut') -CMakePath $CMakePath
}
if (-not $SkipTemplate) {
    & (Join-Path $PSScriptRoot 'Build-PlayerTemplate.ps1') -Configuration $Configuration -Build:(-not $SkipBuild) `
        -CMakePath $CMakePath -Destination (Join-Path $editorDirectory 'Packages/PlayerTemplates/win-x64')
    if ($LASTEXITCODE -ne 0) { throw 'Player template staging failed' }
}
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('TomCat-Automation-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null
$variables = @('TOMCAT_AUTOMATION_PORT','TOMCAT_AUTOMATION_TOKEN','TOMCAT_AUTOMATION_WORKSPACE','TOMCAT_PROJECT','PYTHONIOENCODING')
$previous = @{}
foreach ($name in $variables) { $previous[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
$process = $null
$copiedOpenGL = @()
try {
    if ($env:TC_TEST_OPENGL_DIRECTORY) {
        foreach ($driver in (Get-ChildItem -LiteralPath $env:TC_TEST_OPENGL_DIRECTORY -Filter '*.dll' -File)) {
            $destination = Join-Path $editorDirectory $driver.Name
            if (-not (Test-Path -LiteralPath $destination)) {
                Copy-Item -LiteralPath $driver.FullName -Destination $destination
                $copiedOpenGL += $destination
            }
        }
    }
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $env:TOMCAT_AUTOMATION_PORT = [string]$listener.LocalEndpoint.Port
    $listener.Stop()
    $env:TOMCAT_AUTOMATION_TOKEN = [guid]::NewGuid().ToString('N')
    $env:TOMCAT_AUTOMATION_WORKSPACE = $testRoot
    $env:TOMCAT_PROJECT = ''
    $env:PYTHONIOENCODING = 'utf-8'
    $process = Start-Process -FilePath $editor -WorkingDirectory $editorDirectory -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $testRoot 'editor.stdout.log') -RedirectStandardError (Join-Path $testRoot 'editor.stderr.log')
    & $Python (Join-Path $root 'Tests/Automation/workflow_test.py')
    if ($LASTEXITCODE -ne 0) { throw "Automation regression failed. Project and diagnostics: $testRoot" }
    Write-Host "Automation regression passed. Project and artifacts: $testRoot"
} finally {
    foreach ($name in $variables) { [Environment]::SetEnvironmentVariable($name, $previous[$name], 'Process') }
    if ($process) {
        try {
            if (-not $process.HasExited) { Stop-Process -InputObject $process }
            # Stop-Process requests termination; loaded Mesa DLLs can remain locked
            # until the OS has finished tearing down the Editor process.
            if (-not $process.WaitForExit(10000)) { throw 'Editor did not exit within 10 seconds; copied OpenGL drivers were retained.' }
        } finally { $process.Dispose() }
    }
    foreach ($driver in $copiedOpenGL) { Remove-Item -LiteralPath $driver }
}
