# Optional lossless V5 source frames for the production transition regressions.
param([Parameter(Mandatory)][string]$Video, [switch]$ArchivedAv1)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $PSScriptRoot '../build/qa/v5-replay'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
function Export-ReplayFrames([int]$Cut,[string]$Start,[int[]]$Frames) {
    $prefix = 'c{0:00}_' -f $Cut
    $missing = @($Frames | Where-Object { -not (Test-Path -LiteralPath (Join-Path $folder ($prefix + ('{0:000}.png' -f $_)))) })
    if (!$missing.Count) { return }
    $expr = ($missing | ForEach-Object { 'eq(n\,' + $_ + ')' }) -join '+'
    # The archived 30 fps AV1 transcode lags the original replay clock.
    # Align to the first changed underline (C03), first Result crossfade (C08)
    # and the switch to the narrow plate (C11). Keep original IDs on disk.
    $offset = if (!$ArchivedAv1) { 0 } elseif ($Cut -eq 11) { 2 } else { 1 }
    $filter = "fps=30:start_time=0:round=up,trim=start_frame=$offset,select=$expr,scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24"
    $temp = Join-Path $folder ([guid]::NewGuid().ToString())
    ffmpeg -nostdin -v error -n -threads 4 -ss $Start -i $Video -an -sn -vf $filter -fps_mode passthrough -frames:v $missing.Count -compression_level 1 -threads 2 -start_number 0 "$temp-%d.png"
    if ($LASTEXITCODE) { throw "V5 extraction failed on cut $Cut" }
    for ($i=0; $i -lt $missing.Count; $i++) {
        Rename-Item -LiteralPath "$temp-$i.png" -NewName ($prefix + ('{0:000}.png' -f $missing[$i]))
    }
}
Export-ReplayFrames 2 '384' @(8,12,35,46,47,69,101,102,103,107,119,213,230)
Export-ReplayFrames 3 '6495' @(0,8,16,18,20,21,24,35,43,71,73,74,75,77,85,91,92,94,96,97,98,108,118,128,130,140,174)
Export-ReplayFrames 4 '7343' @(35,45,62,80,88,89,130,145,326,328,329)
Export-ReplayFrames 5 '7444.5' @(55,100,106,110,111,117,144)
Export-ReplayFrames 6 '7749' @(261,265)
Export-ReplayFrames 7 '7585.5' @(33,77,104,155,177)
Export-ReplayFrames 8 '7927' @(0,6,10,15,26,28,29,73,100,138,167,168,170,180,194)
Export-ReplayFrames 11 '7957' @(102,104)
Export-ReplayFrames 12 '5091.5' @(233,242,400,440)

