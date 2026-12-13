# Local GPU integration test; the two named regression captures are not redistributed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$PBZ,
    [Parameter(Mandatory)][string]$GoW,
    [string]$Ordinary
)
$ErrorActionPreference = 'Stop'
$exePath = (Resolve-Path -LiteralPath $Exe).Path
function Open-TestFrame($file, $profile, $snapshot) {
    $path = (Resolve-Path -LiteralPath $file).Path
    $started = [DateTime]::UtcNow
    $p = Start-Process $exePath -ArgumentList ('--headless --snapshot "' + $path + '"') -WindowStyle Hidden -PassThru -Wait
    if ($p.ExitCode -ne 0) { throw "Replay failed: $path (exit $($p.ExitCode))" }
    $key = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    $base = Join-Path (Split-Path $exePath) "cache/$key/wire"
    $dir = Join-Path $base ((Get-Content -LiteralPath (Join-Path $base 'active') -Raw).Trim())
    $meta = Get-Content -LiteralPath (Join-Path $dir 'manifest.json') -Raw | ConvertFrom-Json
    $shot = Get-ChildItem -LiteralPath (Join-Path $dir 'sessions') -Recurse -Filter $snapshot |
        Where-Object { $_.LastWriteTimeUtc -ge $started -and $_.Length -gt 18 } | Select-Object -First 1
    if ($meta.profile -ne $profile -or !$shot) { throw "Unexpected profile or missing new rendered snapshot: $path" }
    return @{ dir = $dir; meta = $meta }
}
$pb = Open-TestFrame $PBZ 'pbz-nanite-v1' 'group.tga'
if ($pb.meta.frame -ne 1909 -or $pb.meta.width -ne 960 -or $pb.meta.height -ne 540) { throw 'Expected PBZ frame 1909' }
$r = [IO.BinaryReader]::new([IO.File]::OpenRead((Join-Path $pb.dir 'main_hits.bin')))
try {
    $null = $r.BaseStream.Seek(((212 * 960 + 320) * 12), [IO.SeekOrigin]::Begin)
    $eid = $r.ReadUInt32(); $tri = $r.ReadUInt32(); $z = $r.ReadSingle()
} finally { $r.Dispose() }
if ($eid -ne 8399 -or !$tri -or [Math]::Abs($z - .030473381) -gt 1e-6 -or
    (Get-Item (Join-Path $pb.dir "main_$eid.tri")).Length -lt 36 * $tri) { throw 'PBZ: missing foreground head triangle' }
"PBZ: head at (320,212) -> EID $eid, device depth $z"
$gw = Open-TestFrame $GoW 'gow-nanite-v1' 'group.tga'
if ($gw.meta.frame -ne 4254 -or $gw.meta.instances -ne 1773 -or $gw.meta.visibleTriangleKeys -ne 322524 -or
    $gw.meta.hwBatches -ne 55) { throw 'GoW: original Nanite geometry changed' }
"GoW: $($gw.meta.instances) instances, $($gw.meta.hwBatches) HW batches"
if ($Ordinary) {
    $d = Open-TestFrame $Ordinary 'generic-draw-v1' 'event-colour.tga'
    if (!$d.meta.genericMeshes -or $d.meta.instances -or (Test-Path (Join-Path $d.dir 'main_hits.bin'))) { throw 'Generic Draw fallback regression' }
    "Non-Nanite: $($d.meta.genericMeshes) ordinary draw(s)"
}
