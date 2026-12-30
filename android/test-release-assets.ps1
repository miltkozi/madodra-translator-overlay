# Exercise the release hash checks without signing, extracting or changing an APK.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../scripts/release-common.ps1"

foreach ($corrupt in '', 'det.onnx', 'rec.onnx', 'dict.txt') {
    $buffer = [IO.MemoryStream]::new()
    try {
        $zip = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Create, $true)
        try {
            foreach ($file in 'det.onnx', 'rec.onnx', 'dict.txt') {
                $path = "assets/ocr_v6_small/$file"
                $data = [IO.File]::ReadAllBytes("$PSScriptRoot/app/src/main/$path")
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
            if (!$corrupt -or $_.Exception.Message -cne "SHA-256 mismatch: assets/ocr_v6_small/$corrupt") { throw }
        } finally { $archive.Dispose() }
    } finally { $buffer.Dispose() }
}
Write-Host 'Passed 4 OCR asset checks (originals and one byte altered in each file).'
