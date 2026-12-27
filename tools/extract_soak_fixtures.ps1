# Reproduce native source frames from the continuous QA plan.
param(
    [string]$Plan = "$PSScriptRoot\..\..\madodra-overlay\qa\v6_soak_30m\soak_plan.tsv",
    [string]$Videos = "$PSScriptRoot\..\..\madodra-overlay\refs\video"
)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $PSScriptRoot '../build/qa/soak'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
$cuts = Import-Csv -LiteralPath $Plan -Delimiter "`t"
foreach ($frame in 54,7708,16805,17190,19710,20382,28334,33092,33111,34316,34345,34420,34445,35965,36724,38260,38976,39010,39249,44426,48886,48999,49000,49012,49088,49473,53940,53979,53999) {
    $path = Join-Path $folder "$frame.png"
    if (Test-Path -LiteralPath $path) { continue }
    $cut = $cuts | Where-Object { [int]$_.out_start -le $frame -and $frame -lt [int]$_.out_end }
    $source = Join-Path $Videos $cut.source
    $time = ([int]$cut.src_start + $frame - [int]$cut.out_start) / 30.0
    $pts = $time.ToString('F6', [cultureinfo]::InvariantCulture)
    ffmpeg -nostdin -loglevel error -threads 4 -ss $pts -i $source -frames:v 1 -an -sn -vf 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24' -compression_level 1 -threads 2 -n $path
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $path)) {throw "Missing frame $frame"}
}

# Include preroll before the narrow first line, at the original 30 fps.
if (!(Test-Path -LiteralPath (Join-Path $folder 'map-74.png'))) {
    $first = $cuts[0]
    $video = Join-Path $Videos $first.source
    ffmpeg -nostdin -loglevel error -threads 4 -ss $first.src_pts_start -i $video -an -sn -vf 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24' -fps_mode passthrough -frames:v 75 -start_number 0 -compression_level 1 -threads 2 -y (Join-Path $folder 'map-%d.png')
    if ($LASTEXITCODE) {throw 'Cannot extract Map typing sequence'}
}
