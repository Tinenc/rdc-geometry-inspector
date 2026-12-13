# PBZ frame 1909: check the real import, the same label used by the tooltip,
# and a 3D probe read back from the integer MRT after depth testing.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Exe,[Parameter(Mandatory)][string]$PBZ)
$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $Exe).Path
$cap = (Resolve-Path -LiteralPath $PBZ).Path
$key = (Get-FileHash -LiteralPath $cap -Algorithm SHA256).Hash.ToLowerInvariant()
$base = Join-Path (Split-Path $bin) "cache/$key/wire"
function Probe($xy,$expected,$shader,[bool]$whole) {
    $start = [DateTime]::UtcNow
    $args0 = "--headless --snapshot --event-colour --event-probe=$xy"
    if ($whole) { $args0 += ' --whole-frame' }
    $process = Start-Process $bin -ArgumentList ($args0 + ' "' + $cap + '"') -WindowStyle Hidden -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Viewer exit $($process.ExitCode)" }
    $dir = Join-Path $base ((Get-Content -LiteralPath (Join-Path $base 'active') -Raw).Trim())
    $m = Get-Content -LiteralPath (Join-Path $dir 'manifest.json') -Raw | ConvertFrom-Json
    if ($m.frame -ne 1909 -or $m.profile -ne 'pbz-nanite-v1' -or $m.visibilityEventLimitHit) { throw 'Wrong sample or incomplete trace' }
    $f = Get-ChildItem -LiteralPath (Join-Path $dir 'sessions') -Recurse -Filter 'event-colour.txt' |
        Where-Object LastWriteTimeUtc -ge $start | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (!$f) { throw 'Fresh probe output missing' }
    $txt = Get-Content -LiteralPath $f.FullName -Raw
    if (!$txt.Contains($expected) -or !$txt.Contains($shader)) { throw "Unexpected event at $xy (3D=$whole): $txt" }
    if (($txt -notmatch 'attributed_pixels (\d+)') -or [int64]$Matches[1] -lt 460000) { throw 'Pixel attribution regression' }
    if ((Get-Item -LiteralPath (Join-Path $f.DirectoryName 'event-colour.tga')).Length -lt 19) { throw 'Missing event render' }
    "$xy (3D=$whole): $expected / $shader"
}
Probe '693,455' 'Dispatch EID 16299' 'CS: MicropolyRasterize' $false
Probe '320,212' 'Draw EID 8399' 'VS: MainVertexShader__OPTIMIZED' $false
# Interior probes: reconstructed geometry and display resolution can shift an edge in 3D.
Probe '82,328' 'Dispatch EID 16299' 'CS: MicropolyRasterize' $true
Probe '320,212' 'Draw EID 8399' 'VS: MainVertexShader__OPTIMIZED' $true
