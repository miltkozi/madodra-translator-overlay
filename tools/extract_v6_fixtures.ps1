# Supplement the six native keyframe folders with missing boundary frames.
param(
    [Parameter(Mandatory)][string]$Video,
    [string]$ShopVideo
)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $PSScriptRoot '../build/qa'
New-Item -ItemType Directory -Path $folder -Force | Out-Null

function Export-OverlayFrame([string]$Source, [string]$Seconds, [string]$Prefix) {
    $path = Join-Path $folder "$Prefix$Seconds.png"
    if (Test-Path -LiteralPath $path) { return }
    $filter = 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24'
    ffmpeg -nostdin -loglevel error -threads 4 -ss $Seconds -i $Source -frames:v 1 -an -sn -vf $filter -compression_level 1 -threads 2 -n $path
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath $path)) { throw "Missing frame at $Seconds seconds in $Source" }
}

$times = @(
    '125.4', '419', '1229.5', '1316', '1498', '1507',
    '3232.7', '3232.8', '3232.9', '3233',
    '3631.4', '3631.5', '3631.6', '3631.7', '3631.8',
    '4283.4', '4285', '4298', '4368', '4368.3', '4392', '4816', '5396', '5538', '4269', '520.6', '521.5', '3230.7', '3232', '2702'
)
foreach ($pts in $times) { Export-OverlayFrame $Video $pts '' }

# V6 has no purchase confirmation. Use the previous store visit for it.
if (!$ShopVideo) {
    $ShopVideo = Join-Path (Split-Path -Parent (Resolve-Path -LiteralPath $Video).Path) 'MadokaExedra 2026.12.27 - 18.35.38.05.mp4'
}
if (Test-Path -LiteralPath $ShopVideo) {
    foreach ($pts in '1071', '1072.4', '1077') { Export-OverlayFrame $ShopVideo $pts 'shop-' }
}

# Full-rate lossless sequences for the notice fade and the animated grid.
function Export-OverlaySequence([string]$Cut,[string]$Start,[int]$Count) {
    $dest = Join-Path $folder "v6-$Cut"
    New-Item -ItemType Directory -Path $dest -Force | Out-Null
    if ((Get-ChildItem -LiteralPath $dest -File -Filter '*.png').Count -eq $Count) { return }
    $filter = 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24'
    ffmpeg -v error -nostdin -y -threads 4 -ss $Start -i $Video -an -sn -vf $filter -fps_mode passthrough -frames:v $Count -compression_level 1 -threads 4 -start_number 0 (Join-Path $dest '%d.png')
    if ($LASTEXITCODE -or (Get-ChildItem -LiteralPath $dest -File -Filter '*.png').Count -ne $Count) {
        throw "Incomplete sequence $Cut"
    }
}
# Match the production replay clock with 36 preroll frames at 30 fps.
Export-OverlaySequence 'C02' '516.8' 216
Export-OverlaySequence 'C03a' '3227.8' 186
Export-OverlaySequence 'C03b' '3263.8' 126
Export-OverlaySequence 'C04c' 3196 120
Export-OverlaySequence 'C07' 4270 180
