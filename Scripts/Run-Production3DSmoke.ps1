param(
    [ValidateSet('Debug','Release','Dist')][string]$Configuration='Release',
    [ValidateRange(600,100000)][int]$Frames=900,
    [switch]$Windowed
)
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'CMakeTools.ps1')
$output=Join-Path $repo "build/production3d-smoke-$([guid]::NewGuid().ToString('N'))"
$project=Join-Path $output 'authoring'
$cli=Join-Path (Get-TomCatTargetOutputDirectory -RepositoryRoot $repo -Configuration $Configuration -Target 'TomCatCLI') 'TomCatCLI.exe'
New-Item -ItemType Directory -Path $output | Out-Null
Copy-Item -LiteralPath (Join-Path $repo 'Samples/Production3D') -Destination $project -Recurse
$template=Join-Path $output 'template'
& (Join-Path $PSScriptRoot 'Build-PlayerTemplate.ps1') -Configuration $Configuration -Destination $template
$entry=Join-Path $project 'Project.tcproj'
& $cli cook --project $entry --output (Join-Path $output 'Game.tcpak')
if($LASTEXITCODE) {throw "Sample cook failed ($LASTEXITCODE)"}
& $cli build --project $entry --template $template
if($LASTEXITCODE) {throw "Player export failed ($LASTEXITCODE)"}
$standalone=Join-Path ([IO.Path]::GetTempPath()) ("TomCat-Production3D-"+[guid]::NewGuid().ToString('N'))
Copy-Item -LiteralPath (Join-Path $project 'Build/Production3D') -Destination $standalone -Recurse
$oldRenderer=$env:TC_RENDERER
$oldValidation=$env:TC_VULKAN_VALIDATION
$oldPath=$env:PATH
try {
    $env:PATH=(Join-Path $repo 'vendor/VulkanSDK/Bin')+';'+$env:PATH
    Add-Type -AssemblyName System.Drawing
    $slowBackends=@()
    foreach($backend in 'opengl','vulkan') {
        $env:TC_RENDERER=$backend
        $env:TC_VULKAN_VALIDATION=if($backend -eq 'vulkan') {'1'} else {$null}
        $trace=Join-Path $output "$backend.json"
        $log=Join-Path $output "$backend.log"
        $shot=Join-Path $output "$backend.png"
        $playerArguments=@('--frames',$Frames,'--frame-trace',('"'+$trace+'"'),'--screenshot',('"'+$shot+'"'))
        # Uncapped GPUs can finish before the first animation transition in wall time.
        # Frame pacing is measured from the trace timestamps independently of simulation time.
        if(!$Windowed){$playerArguments=@('--headless','--fixed-delta','0.016666667')+$playerArguments}
        $process=Start-Process -FilePath (Join-Path $standalone 'Production3D.exe') -WorkingDirectory $standalone -Wait -PassThru -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError "$log.err" -ArgumentList $playerArguments
        $text=(Get-Content -Raw -LiteralPath $log)+(Get-Content -Raw -LiteralPath "$log.err")
        if($process.ExitCode -ne 0 -or $text -match 'Validation Error|VUID-|Unhandled exception' -or
            ($Windowed -and $text -notmatch 'Startup video completed') -or
            $text -notmatch "Renderer: $backend" -or $text -notmatch '\[Production3D\] Walk frame event' -or
            $text -notmatch '\[Production3D\] Attack' -or $text -notmatch '\[Production3D\] Idle' -or !(Test-Path $shot)) {
            throw "Standalone $backend acceptance failed (exit $($process.ExitCode)). See $log"
        }
        $devicePattern=if($backend -eq 'opengl'){'(?m)TomCat: Renderer: (?!OpenGL \()([^\r\n]+)'}else{'(?m)TomCat: Vulkan device: ([^\r\n]+)'}
        $device=[regex]::Match($text,$devicePattern)
        if($device.Success){Write-Host "$backend device: $($device.Groups[1].Value)"}
        # An empty environment can render quickly and still produce a valid PNG.
        # Check for horizontal silhouettes across the sphere matrix and armature.
        $bitmap=[Drawing.Bitmap]::new($shot)
        try {
            if($bitmap.Width -ne 1280 -or $bitmap.Height -ne 720){throw "Unexpected Player output size: $shot"}
            $contrastingRows=0
            foreach($y in (270..490 | Where-Object {$_ % 10 -eq 0})) {
                $background=$bitmap.GetPixel(120,$y)
                for($x=390;$x -le 920;$x+=10) {
                    $pixel=$bitmap.GetPixel($x,$y)
                    if(([Math]::Abs([int]$pixel.R-$background.R)+[Math]::Abs([int]$pixel.G-$background.G)+[Math]::Abs([int]$pixel.B-$background.B)) -gt 70) {
                        $contrastingRows++; break
                    }
                }
            }
            if($contrastingRows -lt 6){throw "Expected visible objects across the sample image: $shot"}
        } finally {$bitmap.Dispose()}
        $events=(Get-Content -Raw -LiteralPath $trace | ConvertFrom-Json).traceEvents
        $poll=@($events | Where-Object {$_.name -like '*WindowsWindow::PollEvents*'} | ForEach-Object {$_.ts})
        if($poll.Count -lt 120) {throw "Incomplete frame trace in $trace"}
        $post=@($events | Where-Object {$_.name -eq 'HDR 3D post-processing'})
        if($post.Count -lt $poll.Count-1) {throw "Missing HDR passes in the normal Player frame trace: $trace"}
        $intervals=@(for($i=1;$i -lt $poll.Count;$i++){($poll[$i]-$poll[$i-1])/1000})
        $ordered=@($intervals | Sort-Object)
        $mean=($intervals | Measure-Object -Average).Average
        $p95=$ordered[[int][Math]::Ceiling(.95*$ordered.Count)-1]
        $p99=$ordered[[int][Math]::Ceiling(.99*$ordered.Count)-1]
        $missed=@($intervals | Where-Object {$_ -gt (1000/60)}).Count
        if($mean -gt 1000/60 -or $p95 -gt 1000/60) {$slowBackends+=$backend}
        Write-Host ("{0}: {1:N1} fps, P95 {2:N2} ms, P99 {3:N2} ms, max {4:N2} ms, over 16.67 ms {5}/{6}" -f $backend,(1000/$mean),$p95,$p99,$ordered[-1],$missed,$ordered.Count)
    }
    Write-Host "Exported Player: $standalone"
    Write-Host "Traces, screenshots and logs: $output"
    if($slowBackends.Count){throw "Mean or P95 Player frame time exceeded the 60 fps budget on $slowBackends"}
} finally {
    $env:TC_RENDERER=$oldRenderer
    $env:TC_VULKAN_VALIDATION=$oldValidation
    $env:PATH=$oldPath
}
