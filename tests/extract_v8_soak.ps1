# Run from the repository root after building. Read only the source plan and
# local recordings. All generated PNGs go under build/qa, outside the archives.
$ErrorActionPreference='Stop'
$folder = Join-Path $PSScriptRoot '../build/qa/v8-soak'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
$cuts = Import-Csv -LiteralPath "$PSScriptRoot/../qa/v8_soak_30m/soak_plan.tsv" -Delimiter "`t"
function Export-SoakFrames([int]$first,[int]$count=1,[string]$prefix=''){
    $cut = $cuts | Where-Object {[int]$_.out_start -le $first -and $first -lt [int]$_.out_end}
    $file = Join-Path "$PSScriptRoot/../refs/video" $cut.source
    $time=([int]$cut.src_start + $first - [int]$cut.out_start)/30.0
    $pts=$time.ToString('F6',[cultureinfo]::InvariantCulture)
    $filter='scale=in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24'
    if($prefix -eq 'header-'){$filter='crop=800:200:0:0,'+$filter}
    $missing = $first..($first+$count-1) | Where-Object { -not (Test-Path -LiteralPath "$folder/$prefix$_.png") }
    if(!$missing){return}
    ffmpeg -nostdin -loglevel error -threads 4 -ss $pts -i $file -frames:v $count -an -sn -vf $filter -start_number $first -compression_level 1 -threads 2 -y "$folder/$prefix%d.png"
    if($LASTEXITCODE){throw "Failed to extract F$first"}
}
foreach($frame in 3054,3075,4500,6563,6570,8005,8040,9629,9640,11160,16065,18127,19140,21257,22691,22706,27033,30518,33759,33767,35071,35250,36097,36526,37711,38285,38286,41834,43384,43385,43530,43597,46333,46340,50209,52010,52011,52474,52479,53541){
    Export-SoakFrames $frame
}
Export-SoakFrames 8006 31 'seq-'
Export-SoakFrames 8037 50 'seq-'
Export-SoakFrames 9630 10
Export-SoakFrames 9641 12
Export-SoakFrames 22698 7
Export-SoakFrames 52262 6
Export-SoakFrames 52446 3
Export-SoakFrames 52469 5
Export-SoakFrames 52475 4
Export-SoakFrames 15841 37 'seq-'
Export-SoakFrames 18126 1 'seq-'
Export-SoakFrames 36327 2 'seq-'
Export-SoakFrames 30517 1 'seq-'
Export-SoakFrames 41833 1 'seq-'
Export-SoakFrames 43531 12 'seq-'
Export-SoakFrames 38287 7 'seq-'
Export-SoakFrames 35150 135 'header-'
foreach($frame in 6558,18363,18446,20138,20220,25716,44300,44306,52244,52250,52439,52445,52451,52457,52458,52459,52460,52468,52480){
    Export-SoakFrames $frame
}
