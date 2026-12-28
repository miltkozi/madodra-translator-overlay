# Native 30 Hz frames. Uploaded JPEGs are copied byte-for-byte for regression tests.
param(
    [switch]$Force,
    [string]$Video = "$PSScriptRoot\..\refs\video\MadokaExedra 2026.12.28 - 16.02.47.mp4",
    [string]$Brain = "$env:USERPROFILE\.gemini\antigravity\brain\fa015ee6-56f9-42ab-891d-52c94e7a6f2f"
)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $PSScriptRoot '../build/qa/v7'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
foreach ($name in '1798429711876_a99d7827','1798429905821_0b6bbcaf','1798441948157_688e1d7a',
                  '1798442402586_7e2a65f3','1798442462838_abbd0cac','1798442532951_3bf34211',
                  '1798443749701_026dcca8','1798444392823_7934f9f6') {
    Copy-Item -LiteralPath "$Brain\.user_uploaded\media_$name.jpg" -Destination $folder
}
foreach ($time in 4040,4041) {
    Copy-Item -LiteralPath "$Brain\scratch\v7_bonus_scan\bonus_$time.jpg" -Destination $folder
}
$source = Get-Item -LiteralPath $Video
function Export-StoryFrames([string]$Cut,[string]$Start,[int]$Count) {
    $dest = Join-Path $folder $Cut
    New-Item -ItemType Directory -Path $dest -Force | Out-Null
    $stamp = Join-Path $dest 'source.txt'
    $identity = "$($source.FullName)|$($source.Length)|$($source.LastWriteTimeUtc.Ticks)|$Start|$Count"
    if (!$Force -and (Test-Path -LiteralPath $stamp) -and
        (Get-Content -LiteralPath $stamp -Raw) -ceq $identity -and
        (Get-ChildItem -LiteralPath $dest -File -Filter '*.png').Count -eq $Count) { return }
    Set-Content -LiteralPath $stamp -Value 'incomplete' -NoNewline
    Get-ChildItem -LiteralPath $dest -File -Filter '*.png' | Remove-Item -Force
    $filter = 'scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24'
    ffmpeg -v error -nostdin -y -threads 6 -ss $Start -i $Video -an -sn -vf $filter -fps_mode passthrough -frames:v $Count -compression_level 1 -threads 4 -start_number 0 (Join-Path $dest '%d.png')
    if ($LASTEXITCODE -or (Get-ChildItem -LiteralPath $dest -File -Filter '*.png').Count -ne $Count) {
        throw "Incomplete sequence $Cut"
    }
    Set-Content -LiteralPath $stamp -Value $identity -NoNewline
}
Export-StoryFrames 'glitch' '1090.6' 45
Export-StoryFrames 'movie' '1160.6' 42
Export-StoryFrames 'chapter' '2375.5' 60
Export-StoryFrames 'bonus' '4037' 181
