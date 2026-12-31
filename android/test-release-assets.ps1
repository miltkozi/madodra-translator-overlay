# Exercise the release hash checks without signing, extracting or changing an APK.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../scripts/release-common.ps1"

$windows5s = 'ocr_gpu/models_5s/det.onnx'
$android5s = 'android/app/src/main/assets/ocr_5s/det.onnx'
if ($windows5s -cnotin $inputs.Source -or $android5s -cin $inputs.Source) { throw 'Wrong 5S detector in Windows inputs' }
if ((Get-Item -LiteralPath "$repo/$windows5s").Length -ne 2394845) { throw "Unexpected FP16 model size: $windows5s" }
if ((Get-Item -LiteralPath "$repo/$android5s").Length -ne 4819576) { throw "Unexpected FP32 model size: $android5s" }
foreach ($file in $windows5s, $android5s) {
    Assert-Digest "$repo/$file" (Get-ReleaseHash $file)
}
Write-Host 'Verified Windows FP16 and Android FP32 5S detector sizes and SHA-256 hashes.'

$shared = 'v6_small/det.onnx', 'v6_small/rec.onnx', 'v6_small/dict.txt'
foreach ($file in $shared) {
    $hash = Get-ReleaseHash "ocr_gpu/models_$file"
    Assert-Digest "$repo/ocr_gpu/models_$file" $hash
    Assert-Digest "$PSScriptRoot/app/src/main/assets/ocr_$file" $hash
}
$models = $shared + '5s/det.onnx'
foreach ($corrupt in @('', 'windows5s') + $models) {
    $buffer = [IO.MemoryStream]::new()
    try {
        $zip = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Create, $true)
        try {
            foreach ($file in $models) {
                $path = "assets/ocr_$file"
                $data = [IO.File]::ReadAllBytes("$PSScriptRoot/app/src/main/$path")
                if ($corrupt -eq 'windows5s' -and $file -eq '5s/det.onnx') {
                    $data = [IO.File]::ReadAllBytes("$repo/$windows5s")
                }
                if ($file -eq $corrupt) { $data[0] = $data[0] -bxor 1 }
                $stream = $zip.CreateEntry($path, [IO.Compression.CompressionLevel]::NoCompression).Open()
                try { $stream.Write($data, 0, $data.Length) }
                finally { $stream.Dispose() }
            }
        } finally { $zip.Dispose() }

        $buffer.Position = 0
        $archive = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Read)
        try {
            Assert-ApkOcrAssets $archive
            if ($corrupt) { throw "Accepted altered asset: $corrupt" }
        } catch {
            $expected = if ($corrupt -eq 'windows5s') { 'Unexpected FP32 model size: assets/ocr_5s/det.onnx' }
                        else { "SHA-256 mismatch: assets/ocr_$corrupt" }
            if (!$corrupt -or $_.Exception.Message -cne $expected) { throw }
        } finally { $archive.Dispose() }
    } finally { $buffer.Dispose() }
}
Write-Host 'Passed 6 OCR asset checks (originals, Windows detector swap and one byte altered in each file).'

# Small synthetic DSP files keep these checks independent of the Gradle cache.
function Add-TestAsset([IO.Compression.ZipArchive]$Zip, [string]$Path, [byte[]]$Data) {
    $stream = $Zip.CreateEntry($Path).Open()
    try { $stream.Write($Data, 0, $Data.Length) }
    finally { $stream.Dispose() }
}

$cases = 'valid','missing','malformed','truncated','duplicate','wrongName','wrongSize','wrongHash','changedBinary'
foreach ($case in $cases) {
    $buffer = [IO.MemoryStream]::new()
    try {
        $zip = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Create, $true)
        try {
            $rows = foreach ($v in 69,73,75,79,81) {
                $name = "libQnnHtpV${v}Skel.bin"
                $data = [byte[]]@(1, $v)
                $inputStream = [IO.MemoryStream]::new($data)
                try { $hash = (Get-FileHash -InputStream $inputStream -Algorithm SHA256).Hash.ToLowerInvariant() }
                finally { $inputStream.Dispose() }
                if ($case -eq 'changedBinary' -and $v -eq 81) { $data[0] = 0 }
                Add-TestAsset $zip "assets/hexagon/$name" $data
                "$name 2 $hash"
            }
            switch ($case) {
                'malformed' { $rows[4] = 'invalid' }
                'truncated' { $rows = $rows[0..3] }
                'duplicate' { $rows[4] = $rows[0] }
                'wrongName' { $rows[4] = $rows[4].Replace('Skel.bin','skel.bin') }
                'wrongSize' { $rows[4] = $rows[4].Replace(' 2 ',' 3 ') }
                'wrongHash' { $rows[4] = $rows[4].Replace($hash, ('0' * 64)) }
            }
            if ($case -ne 'missing') {
                Add-TestAsset $zip 'assets/qnn/hexagon.sha256' ([Text.Encoding]::UTF8.GetBytes($rows -join "`n"))
            }
        } finally { $zip.Dispose() }

        $buffer.Position = 0
        $archive = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Read)
        try {
            Assert-ApkQnnAssets $archive
            if ($case -ne 'valid') { throw "Accepted invalid QNN asset set: $case" }
        } catch {
            if ($case -eq 'valid' -or $_.Exception.Message -cnotlike 'Invalid QNN manifest:*') { throw }
        } finally { $archive.Dispose() }
    } finally { $buffer.Dispose() }
}
Write-Host "Passed $($cases.Count) QNN manifest checks."
