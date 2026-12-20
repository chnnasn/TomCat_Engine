param(
    [Parameter(Mandatory)][string]$Player,
    [Parameter(Mandatory)][string]$Output,
    [ValidateSet('vulkan', 'opengl')][string]$Backend = 'vulkan',
    [int[]]$Seconds = @(7200, 28800)
)
$ErrorActionPreference = 'Stop'
$Player = (Resolve-Path -LiteralPath $Player).Path
if (Test-Path -LiteralPath $Output) { throw "Use a new output directory" }
$Output = (New-Item -ItemType Directory -Path $Output).FullName
$failed = 0
foreach ($duration in $Seconds) {
    if ($duration -lt 1) { throw "Positive duration required" }
    $directory = Join-Path $Output "$duration"
    $status = @{ startedUtc = [DateTime]::UtcNow.ToString('o'); seconds = $duration; backend = $Backend; runnerPid = $PID }
    $status | ConvertTo-Json | Set-Content "$Output/current.json"
    & python -B "$PSScriptRoot/Soak.py" $Player $directory --1080p --strict --seconds $duration --backend $Backend > "$Output/$duration.log"
    $status.exitCode = $LASTEXITCODE
    $status.finishedUtc = [DateTime]::UtcNow.ToString('o')
    $status | ConvertTo-Json | Set-Content "$Output/$duration-status.json"
    if ($LASTEXITCODE) {
        $failed = 1
        if (!(Test-Path "$directory/summary.json")) { break }
        $report = Get-Content "$directory/summary.json" -Raw | ConvertFrom-Json
        # Keep the next duration for performance alerts, stop after a launch or correctness failure.
        if ($report.exitCode -ne 0 -or ($report.errors | Where-Object { $_ -ne 'timing or memory regression' })) { break }
    }
}
@{ exitCode = $failed; finishedUtc = [DateTime]::UtcNow.ToString('o') } | ConvertTo-Json | Set-Content "$Output/current.json"
exit $failed
