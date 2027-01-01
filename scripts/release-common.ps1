# Shared by package-release.ps1 and verify-release.ps1.
$repo = Split-Path $PSScriptRoot
$fastRelative = 'runtime/plamo3-fast'
$glossary = 'glossaries/madoka_exedra.txt'
$qnnHtpVersions = 69,73,75,79,81
$plamoSkels = foreach ($v in 73,75,79,81) { "libggml-htp-v$v.so" }
$plamoLicense = 'assets/licenses/llama.cpp-LICENSE.txt'
$plamoLibs = @('libllama.so','libggml.so','libggml-base.so','libggml-hexagon.so','libc++_shared.so')
foreach ($cpu in '8.0_1','8.2_1','8.2_2','8.6_1','9.0_1','9.2_1','9.2_2') {
    $plamoLibs += "libggml-cpu-android_armv$cpu.so"
}
$releaseScreenshots = @(
    'docs/screenshots/01_story.jpg','docs/screenshots/02_battle_command.jpg',
    'docs/screenshots/03_battle_skill.jpg','docs/screenshots/04_party_formation.jpg',
    'docs/screenshots/05_character_profile.jpg','docs/screenshots/06_settings.png',
    'docs/screenshots/07_setup.png','docs/screenshots/08_update.png','docs/screenshots/09_external.png'
)
$cudaFiles = 'cudart64_13.dll','cublas64_13.dll','cublasLt64_13.dll'
$releaseInputs = foreach ($line in Get-Content -LiteralPath "$PSScriptRoot/release-inputs.sha256") {
    if ($line -notmatch '^([0-9A-F]{64})  ([a-z0-9_./-]+)$' -or $line.Contains('..')) {
        throw "Invalid release input: $line"
    }
    $source = $Matches[2]
    $target = $source -replace '^fast/',"$fastRelative/" -replace '^crt/','ocr_gpu/'
    [pscustomobject]@{ Source = $source; Target = $target; Hash = $Matches[1] }
}
# Only desktop inputs are staged and required in the Windows ZIP.
$inputs = @($releaseInputs | Where-Object Source -NotLike 'android/*')

function Get-ReleaseHash([string]$Source) {
    $pins = @($releaseInputs | Where-Object Source -ceq $Source)
    if ($pins.Count -ne 1) { throw "Expected one release hash for $Source" }
    return $pins[0].Hash
}

function Assert-Digest([string]$File, [string]$Expected) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ne $Expected) {
        throw "SHA-256 mismatch: $File"
    }
}

function Get-ChecksumLine([string]$File, [string]$Name) {
    $hash = (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
    return "$hash  $Name"
}

function Get-AndroidVersionCode([string]$Version) {
    if ($Version -cnotmatch '\Av(0|[1-9][0-9]*)\.(0|[1-9][0-9]?)\.(0|[1-9][0-9]?)\z') {
        throw "Expected vMAJOR.MINOR.PATCH with minor and patch below 100, got '$Version'."
    }
    return [int]([long]$Matches[1] * 10000 + [int]$Matches[2] * 100 + [int]$Matches[3])
}

function Assert-ReleaseVersion([string]$Version) {
    $code = Get-AndroidVersionCode $Version
    $name = $Version.Substring(1)
    $header = [IO.File]::ReadAllText("$repo/src/app/updater.h")
    $desktop = [regex]::Matches($header, '(?m)^\s*inline\s+constexpr\s+std::wstring_view\s+appVersion\s*=\s*L"([^"]+)"\s*;')
    $gradle = [IO.File]::ReadAllText("$repo/android/app/build.gradle.kts")
    $names = [regex]::Matches($gradle, '(?m)^\s*versionName\s*=\s*"([^"]+)"\s*$')
    $codes = [regex]::Matches($gradle, '(?m)^\s*versionCode\s*=\s*([0-9]+)\s*$')
    if ($desktop.Count -ne 1 -or !$desktop[0].Groups[1].Value.Equals($name)) {
        throw "Expected appVersion $name in src/app/updater.h."
    }
    if ($names.Count -ne 1 -or !$names[0].Groups[1].Value.Equals($name) -or
        $codes.Count -ne 1 -or $codes[0].Groups[1].Value -cne "$code") {
        throw "Expected versionName $name and versionCode $code in android/app/build.gradle.kts."
    }
}

function Get-AndroidBuildTools {
    $signer = foreach ($sdk in $env:ANDROID_HOME,$env:ANDROID_SDK_ROOT,"$env:LOCALAPPDATA\Android\Sdk") {
        if ($sdk -and (Test-Path -LiteralPath "$sdk/build-tools/35.0.1/apksigner.bat" -PathType Leaf)) {
            "$sdk/build-tools/35.0.1/apksigner.bat"
            break
        }
    }
    if (!$signer) {
        $signer = Get-Command apksigner.bat -CommandType Application -ErrorAction Ignore |
            Select-Object -First 1 -ExpandProperty Source
    }
    if (!$signer) { throw 'apksigner required. Set ANDROID_HOME or add Android Build Tools to PATH.' }
    $tools = Split-Path $signer
    foreach ($tool in 'apksigner.bat','aapt2.exe','zipalign.exe') {
        if (!(Test-Path -LiteralPath "$tools/$tool" -PathType Leaf)) { throw "Missing required Android Build Tool: $tool" }
    }
    return $tools
}

function Assert-ApkOcrAssets([IO.Compression.ZipArchive]$Archive) {
    foreach ($file in 'v6_small/det.onnx','v6_small/rec.onnx','v6_small/dict.txt','5s/det.onnx') {
        $path = "assets/ocr_$file"
        # Only v6 Small is byte-identical across Android and Windows.
        $source = if ($file -eq '5s/det.onnx') { "android/app/src/main/$path" } else { "ocr_gpu/models_$file" }
        $expected = Get-ReleaseHash $source
        $entry = $Archive.GetEntry($path)
        if (!$entry -or !$entry.Length) { throw "Missing or empty APK entry: $path" }
        if ($file -eq '5s/det.onnx' -and $entry.Length -ne 4819576) { throw "Unexpected FP32 model size: $path" }
        if ($file.EndsWith('.onnx') -and $entry.CompressedLength -ne $entry.Length) {
            throw "Cannot memory-map compressed APK model: $path"
        }
        $stream = $entry.Open()
        try { $digest = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
        finally { $stream.Dispose() }
        if ($digest -ne $expected) { throw "SHA-256 mismatch: $path" }
    }
    foreach ($duplicate in 'rec.onnx','dict.txt') {
        if ($Archive.GetEntry("assets/ocr_5s/$duplicate")) { throw "Unexpected duplicate 5S asset: $duplicate" }
    }
}

function Assert-ApkQnnAssets([IO.Compression.ZipArchive]$Archive) {
    $names = foreach ($v in $qnnHtpVersions) { "libQnnHtpV${v}Skel.bin" }
    Assert-DspManifest $Archive 'QNN' 'assets/qnn/hexagon.sha256' 'assets/hexagon' $names
}

function Assert-ElfMachine([string]$Path, [byte[]]$Header) {
    $machine = switch -CaseSensitive -Wildcard ($Path) {
        'lib/arm64-v8a/*.so' { 183 }
        'lib/x86_64/*.so' { 62 }
        'assets/htp/*.so' { 164 }
        default { throw "Unexpected ELF location: $Path" }
    }
    $class = if ($machine -eq 164) { 1 } else { 2 }
    if ($Header.Length -lt 20 -or [BitConverter]::ToUInt32($Header,0) -ne 0x464C457F -or
        $Header[4] -ne $class -or $Header[5] -ne 1 -or [BitConverter]::ToUInt16($Header,18) -ne $machine) {
        throw "Invalid ELF class or e_machine: $Path (expected $machine)"
    }
}

function Assert-ApkPlamoAssets([IO.Compression.ZipArchive]$Archive) {
    $license = @($Archive.Entries | Where-Object FullName -CEQ $plamoLicense)
    if ($license.Count -ne 1 -or !$license[0].Length) { throw 'Invalid llama.cpp license: missing or duplicate' }
    $stream = $license[0].Open()
    try { $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
    finally { $stream.Dispose() }
    Assert-Digest "$repo/android/app/src/main/$plamoLicense" $hash
    Assert-DspManifest $Archive 'HTP' 'assets/htp/manifest.txt' 'assets/htp' $plamoSkels
    $required = @($plamoLibs | ForEach-Object { "lib/arm64-v8a/$_" }) + 'lib/x86_64/libc++_shared.so'
    foreach ($path in $required) {
        $entries = @($Archive.Entries | Where-Object FullName -CEQ $path)
        if ($entries.Count -ne 1 -or !$entries[0].Length) { throw "Missing or duplicate PLaMo library: $path" }
    }
    foreach ($entry in $Archive.Entries) {
        if ($entry.Name -like 'libggml-htp-*.so' -and
            ($entry.Name -cnotin $plamoSkels -or $entry.FullName -cne "assets/htp/$($entry.Name)")) {
            throw "Misplaced DSP library: $entry"
        }
        if ($entry.FullName.EndsWith('.so')) {
            $reader = [IO.BinaryReader]::new($entry.Open())
            try { Assert-ElfMachine $entry.FullName ($reader.ReadBytes(20)) }
            finally { $reader.Dispose() }
        }
    }
}

function Assert-DspManifest($Archive, $Kind, $ManifestPath, $Directory, $Names) {
    $manifest = @($Archive.Entries | Where-Object FullName -CEQ $ManifestPath)
    if ($manifest.Count -ne 1 -or !$manifest[0].Length -or $manifest[0].Length -gt 1024) {
        throw "Invalid $Kind manifest: missing, duplicate or invalid size"
    }
    # Match the cache loader's exact filenames and lowercase SHA-256 format.
    $pending = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($name in $Names) { [void]$pending.Add($name) }
    $reader = [IO.StreamReader]::new($manifest[0].Open(), [Text.UTF8Encoding]::new($false, $true), $false)
    try {
        while ($null -ne ($line = $reader.ReadLine())) {
            if ($line -cnotmatch '^([^ ]+) ([1-9][0-9]*) ([0-9a-f]{64})$' -or !$pending.Remove($Matches[1])) {
                throw "Invalid $Kind manifest: malformed, unexpected or duplicate entry"
            }
            $path = "$Directory/$($Matches[1])"
            $entries = @($Archive.Entries | Where-Object FullName -CEQ $path)
            if ($entries.Count -ne 1 -or $entries[0].Length.ToString() -cne $Matches[2]) {
                throw "Invalid $Kind manifest: missing, duplicate or wrong size for $path"
            }
            $stream = $entries[0].Open()
            try { $digest = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
            finally { $stream.Dispose() }
            if ($digest -ne $Matches[3]) { throw "Invalid $Kind manifest: SHA-256 mismatch for $path" }
        }
        if ($pending.Count) { throw "Invalid $Kind manifest: missing entry" }
    } finally { $reader.Dispose() }
}

# zipalign checks ZIP offsets only. Validate PT_LOAD alignment separately,
# including compressed JNI libraries extracted by the package installer.
function Assert-ApkElfAlignment([IO.Compression.ZipArchive]$Archive) {
    foreach ($entry in $Archive.Entries) {
        if (!$entry.FullName.EndsWith('.so')) { continue }
        $reader = [IO.BinaryReader]::new($entry.Open())
        try { $header = $reader.ReadBytes(65536) }
        finally { $reader.Dispose() }
        Assert-ElfMachine $entry.FullName $header
        # Only the four checked DSP programs are exempt from Android PT_LOAD alignment.
        if ($entry.Name -cin $plamoSkels -and $entry.FullName -ceq "assets/htp/$($entry.Name)") { continue }
        if ($header.Length -lt 64) { throw "Truncated ELF header: $entry" }
        $offset = [BitConverter]::ToUInt64($header,32)
        $stride = [BitConverter]::ToUInt16($header,54)
        $count = [BitConverter]::ToUInt16($header,56)
        if ($stride -lt 56 -or $offset + $count * $stride -gt $header.Length) {
            throw "Invalid ELF program header table: $entry"
        }
        $loaded = $false
        for ($i = 0; $i -lt $count; $i++) {
            $p = $offset + $i * $stride
            if ([BitConverter]::ToUInt32($header,$p) -ne 1) { continue }
            $loaded = $true
            $align = [BitConverter]::ToUInt64($header,($p + 48))
            $fileOffset = [BitConverter]::ToUInt64($header,($p + 8))
            $address = [BitConverter]::ToUInt64($header,($p + 16))
            if ($align -lt 16384 -or $align % 16384 -ne 0 -or $fileOffset % 16384 -ne $address % 16384) {
                throw "ELF PT_LOAD not 16 KiB aligned: $entry"
            }
        }
        if (!$loaded) { throw "No ELF PT_LOAD segment: $entry" }
    }
}

function Test-ReleaseApk([string]$File, [string]$Version, [string]$ExpectedCertSha256) {
    if (!$ExpectedCertSha256) {
        $ExpectedCertSha256 = '2a488ae5d53db10ca8e0d4d01ebcdd357c34e3ee315c7a94ded39e2cafc0f0d8'
    }
    $tools = Get-AndroidBuildTools
    $code = Get-AndroidVersionCode $Version
    $name = [regex]::Escape($Version.Substring(1))
    $identity = & "$tools/aapt2.exe" dump badging $File
    if ($LASTEXITCODE -or !$identity -or
        $identity[0] -cnotmatch "^package: name='dev\.miltkozi\.madodra' versionCode='$code' versionName='$name'( |$)") {
        throw "Expected dev.miltkozi.madodra $Version (versionCode $code)"
    }
    if ($identity -match '^\s*application-debuggable\b') { throw 'Debuggable APK rejected' }
    & "$tools/zipalign.exe" -c -P 16 4 $File
    if ($LASTEXITCODE) { throw 'APK failed 16 KiB native library alignment check' }
    # At minSdk 31 apksigner only checks v3. Include API 24 to verify v2 as well.
    $schemes = & "$tools/apksigner.bat" verify --verbose --print-certs --min-sdk-version 24 $File
    if ($LASTEXITCODE) { throw 'APK signature verification failed' }
    if (!($schemes -match '^Verified using v2 scheme .*: true$') -or
        !($schemes -match '^Verified using v3 scheme .*: true$')) { throw 'Expected valid APK v2 and v3 signatures' }
    $certs = @($schemes -match '^Signer #\d+ certificate SHA-256 digest:')
    if ($certs.Count -ne 1 -or $certs[0] -notmatch '^Signer #1 certificate SHA-256 digest: ([0-9a-f]{64})$' -or
        !$Matches[1].Equals($ExpectedCertSha256, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'APK signer does not match the pinned release certificate'
    }
    Write-Host $certs[0]

    $models = 'assets/mlkit-google-ocr-models'
    $lines = "$models/gocr/gocr_models/line_recognition_legacy_mobile"
    $required = @(
        "assets/$glossary",
        "assets/ocr_v6_small/PaddleOCR.txt",
        "assets/ocr_v6_small/Model-Changes.txt",
        "assets/ocr_v6_small/OnnxRuntime.txt",
        "assets/ocr_v6_small/ORT-Notices.txt",
        "assets/qnn/NOTICE.txt",
        "assets/qnn/LICENSE.pdf",
        "assets/qnn/hexagon.sha256",
        "$models/taser_tflite_gocrjapanese_and_latin_mbv2_aksara_layout_gcn_mobile_engine.binarypb",
        "$lines/Jpan_ctc_cpu.binarypb",
        "$lines/Jpan_ctc/optical/assets.extra/LabelMap.pb",
        "$lines/Jpan_ctc/optical/conv_model.fb",
        "$lines/Jpan_ctc/optical/lstm_model.fb"
    )
    foreach ($abi in 'arm64-v8a','x86_64') {
        $required += "lib/$abi/libmadodra_android.so","lib/$abi/libmlkit_google_ocr_pipeline.so"
        $required += "lib/$abi/libonnxruntime.so","lib/$abi/libonnxruntime4j_jni.so"
    }
    foreach ($backend in 'Htp','HtpPrepare','System','Gpu') {
        $required += "lib/arm64-v8a/libQnn$backend.so"
    }
    foreach ($v in $qnnHtpVersions) {
        $required += "lib/arm64-v8a/libQnnHtpV${v}Stub.so","assets/hexagon/libQnnHtpV${v}Skel.bin"
    }
    $archive = [IO.Compression.ZipFile]::OpenRead($File)
    try {
        foreach ($entry in $required) {
            $item = $archive.GetEntry($entry)
            if (!$item -or !$item.Length) { throw "Missing or empty APK entry: $entry" }
        }
        Assert-ApkOcrAssets $archive
        Assert-ApkQnnAssets $archive
        Assert-ApkPlamoAssets $archive
        Assert-ApkElfAlignment $archive
        $stream = $archive.GetEntry("assets/$glossary").Open()
        try { $digest = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
        finally { $stream.Dispose() }
        Assert-Digest "$repo/android/app/src/main/assets/$glossary" $digest
    } finally { $archive.Dispose() }
    Write-Host "Android $Version ($code) OK: non-debuggable, pinned v2 + v3 signer, arm64-v8a + x86_64, 16 KiB ZIP alignment, Japanese OCR and glossary."
}

function Test-ReadmeImages([string]$Root) {
    $body = [IO.File]::ReadAllText("$Root/README.md")
    foreach ($image in [regex]::Matches($body,'!\[[^\]]*\]\((?!https?://)([^)]+)\)')) {
        $path = $image.Groups[1].Value
        if ($path -cnotin $releaseScreenshots -or !(Test-Path -LiteralPath "$Root/$path" -PathType Leaf)) {
            throw "Missing or unexpected README image: $path"
        }
    }
}

function Test-ReleaseTree([string]$Root) {
    Test-ReadmeImages $Root
    $files = @(Get-ChildItem -LiteralPath $Root -File -Recurse -Force)
    $required = $inputs.Target + $releaseScreenshots + @('README.md','LICENSE','THIRD_PARTY_LICENSES.md',$glossary,
        "$fastRelative/plamo3-madoka.cmd","$fastRelative/portable_cuda.py","$fastRelative/python/python312._pth","$fastRelative/python/LICENSE.txt")
    foreach ($file in $files) {
        $path = [IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\','/')
        if ($path -match '^(models/|runtime/(cuda13|llama-vulkan)/)|(^|/)(logs|qa|refs|build|dist|__pycache__|backup_[^/]*|\.git)/' -or
            $file.Name -match '^(config\.json|cache\.json|cudart|cublas)|\.(gguf|log|pdb|pyc|part|tmp|h)$') {
            throw "Forbidden release file: $path"
        }
        if ($path -notin $required -and $path -notmatch '^runtime/plamo3-fast/python/([\w.-]+\.(dll|pyd)|pythonw?\.exe|python312\.zip|python\.cat|Lib/site-packages/(jinja2|markupsafe)/[\w.-]+\.(py|pyd))$') {
            throw "Unexpected release file: $path"
        }
        if ($file.Extension -notin '.exe','.dll','.pyd','.onnx','.zip','.cat','.png','.jpg') {
            $body = [IO.File]::ReadAllText($file.FullName)
            if ($body -match 'F:[\\/]+(Local LLM|workspace)|C:[\\/]+Python312|GPU-[0-9a-f]{8}|(?:[a-z]:[\\/]+Users[\\/]+|/(?:Users|home)/)[^\\/\r\n]+[\\/]') {
                throw "Personal path or device UUID: $path"
            }
            if ($file.Extension -eq '.cmd' -and $body -match 'CUDA_VISIBLE_DEVICES|[a-z]:[\\/]') {
                throw "Nonportable launcher: $path"
            }
        }
    }
    foreach ($item in $inputs) {
        # The packager checks the three source hashes before adapting the staged Python files.
        if ($item.Source -notin 'fast/plamo3_engine_py.py','fast/plamo3_tokenizer.py','fast/plamo3_server.py') {
            Assert-Digest "$Root/$($item.Target)" $item.Hash
        }
    }
    Assert-Digest "$Root/$glossary" ($inputs | Where-Object Source -eq "fast/$glossary").Hash
    foreach ($name in $required) {
        if (!(Test-Path -LiteralPath "$Root/$name" -PathType Leaf)) { throw "Missing $name" }
    }
    Write-Host "Hygiene OK: $($files.Count) files, no forbidden files or personal paths in text."
}
