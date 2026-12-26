param(
    [string]$Template = 'build/windows/bin/Release/TomCatInut/Packages/PlayerTemplates/win-x64',
    [ValidateSet('vulkan', 'opengl')][string]$Renderer = 'vulkan'
)

# Run from a Release checkout. Test callbacks are injected into an isolated copy only.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$out = Join-Path $root ('build/PathVillageSmoke-' + [guid]::NewGuid().ToString('N'))
$copy = Join-Path $out 'Sample'
$previousRenderer = $env:TC_RENDERER
Push-Location $root
try {
    New-Item -ItemType Directory -Path $copy | Out-Null
    foreach ($name in 'Project.tcproj', 'Assets', 'ProjectSettings') {
        Copy-Item -LiteralPath (Join-Path 'Samples/PathVillage' $name) -Destination $copy -Recurse
    }
    $meta = Get-Content (Join-Path $copy 'Assets/Scenes/VillageRoom.tomcat.tcmeta') -Raw
    if ($meta -notmatch '(?m)^  Handle: (\d+)') { throw 'Missing room asset handle' }
    $probe = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'PlayerProbe.cs.txt')).Replace('ROOM_HANDLE', $Matches[1])
    $path = Join-Path $copy 'Assets/Scripts/PlayerMover.cs'
    $source = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    $update = "    public void Update()`n    {"
    if (!$source.Contains($update)) { throw 'PlayerMover.Update insertion point changed' }
    [IO.File]::WriteAllText($path, $source.Replace($update, $probe + "`n" + $update + "`n        RunProbe();"))
    $env:TC_RENDERER = $Renderer
    & ./build/windows/bin/Release/TomCatCLI/TomCatCLI.exe build --project (Join-Path $copy 'Project.tcproj') --template $Template *> "$out/build.log"
    if ($LASTEXITCODE -ne 0) { throw "Build failed. See $out/build.log" }
    $exe = Join-Path $copy 'Build/PathVillage/PathVillage_Data/TomCatPlayer.exe'
    $proc = Start-Process -FilePath $exe -WorkingDirectory $out -WindowStyle Hidden -PassThru -Wait `
        -ArgumentList "--headless --frames 60 --fixed-delta 0.016666667 --screenshot `"$out/frame.png`"" `
        -RedirectStandardOutput "$out/player.log" -RedirectStandardError "$out/player.err"
    $log = [IO.File]::ReadAllText("$out/player.log") + [IO.File]::ReadAllText("$out/player.err")
    if ($proc.ExitCode -ne 0 -or !(Test-Path "$out/frame.png") -or $log -notmatch 'PathVillage gameplay PASS' -or
        $log -match 'Duplicate AttachmentID|script operation .*failed|runtime fault|Ignoring runtime update|Exception:|callback .*failed') {
        throw "Player smoke failed. See $out/player.log and $out/player.err"
    }
    # The HUD survives a broken world camera. Sample the world below the minimap
    # and above the help text, allowing modest differences in backend tone mapping.
    Add-Type -AssemblyName System.Drawing
    $frame = [Drawing.Bitmap]::new("$out/frame.png")
    try {
        $playerPixels = 0
        $doorPixels = 0
        for ($y = [int]($frame.Height * 0.39); $y -lt $frame.Height * 0.86; $y += 3) {
            for ($x = [int]($frame.Width * 0.16); $x -lt $frame.Width * 0.80; $x += 3) {
                $pixel = $frame.GetPixel($x, $y)
                if ($pixel.R -gt 100 -and $pixel.R -gt 1.7 * $pixel.G -and $pixel.G -gt $pixel.B) { ++$playerPixels }
                if ($pixel.B -gt 100 -and $pixel.B -gt 2 * $pixel.R -and $pixel.B -gt $pixel.G) { ++$doorPixels }
            }
        }
        if ($playerPixels -lt 8 -or $doorPixels -lt 8) {
            throw "Missing player or village geometry. Inspect $out/frame.png"
        }
    }
    finally { $frame.Dispose() }
    Write-Output "PASS $Renderer gameplay. Evidence in $out"
}
finally {
    $env:TC_RENDERER = $previousRenderer
    Pop-Location
}
