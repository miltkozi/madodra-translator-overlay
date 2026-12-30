#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._+-]*$')][string]$Version,
    [string]$FastDir = 'F:\Local LLM\runtimes\plamo3-fast',
    [string]$CrtDir = "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT",
    [ValidateNotNullOrEmpty()][string]$ApkPath,
    [ValidatePattern('\A[0-9a-fA-F]{64}\z')][string]$ExpectedCertSha256
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/release-common.ps1"

Assert-ReleaseVersion $Version

$cache = "$repo/build/release-cache"
$dist = "$repo/dist"
$name = "MadodraOverlay-$Version-win64.zip"
$apkName = "MadodraOverlay-$Version-android.apk"
$stage = "$cache/stage-$([guid]::NewGuid().ToString('N'))"
$fast = "$stage/$fastRelative"
$python = "$fast/python"
$partial = "$stage.zip"

function Get-Artifact([string]$Url, [string]$Digest) {
    $file = Join-Path $cache ([IO.Path]::GetFileName($Url))
    if (!(Test-Path -LiteralPath $file)) {
        $download = "$file.$([guid]::NewGuid()).part"
        try {
            Invoke-WebRequest -Uri $Url -OutFile $download
            Assert-Digest $download $Digest
            [IO.File]::Move($download, $file)
        } finally { [IO.File]::Delete($download) }
    }
    Assert-Digest $file $Digest
    return $file
}

function Set-PythonFragment([string]$Body, [string]$Pattern, [string]$Replacement, [switch]$Regex) {
    if (!$Regex) { $Pattern = [regex]::Escape($Pattern) }
    $rule = [regex]::new($Pattern)
    $count = $rule.Matches($Body).Count
    if ($count -ne 1) { throw "Expected one Python match for '$Pattern', found $count" }
    $result = $rule.Replace($Body, $Replacement)
    if ($result -ceq $Body) { throw "Python rewrite did not change '$Pattern'" }
    return $result
}

function ConvertTo-PortablePython([string]$ScriptName, [string]$Body) {
    $Body = $Body.Replace("`r`n","`n")
    if ($ScriptName -in 'plamo3_engine_py.py','plamo3_tokenizer.py') {
        $key = if ($ScriptName -eq 'plamo3_engine_py.py') { 'DEFAULT_DRAFT' } else { 'DEFAULT_MODEL' }
        $Body = Set-PythonFragment $Body ('(?m)^(' + $key + ') = Path\(r".*\\([^"\\\n]+\.gguf)"\)$') `
            '$1 = Path(__file__).resolve().parents[2] / "models" / "$2"' -Regex
    }
    if ($ScriptName -eq 'plamo3_engine_py.py') {
        $Body = Set-PythonFragment $Body '(?ms)^            roots = sorted\(CUDA_ROOT\.glob.*?(?=^            for folder in dict\.fromkeys)' `
            "            from portable_cuda import dll_folders`n            folders = dll_folders(path.parent, CUDA_ROOT)`n" -Regex
    } elseif ($ScriptName -eq 'plamo3_server.py') {
        # Match GlossaryMatcher: keep the first translation and insertion order.
        $Body = Set-PythonFragment $Body "    entries = []`n    seen = {}" '    entries = {}'
        $duplicates = @'
        if src in seen:
            entries[seen[src]] = {"source": src, "target": dst}
        else:
            seen[src] = len(entries)
            entries.append({"source": src, "target": dst})
    return entries
'@
        $Body = Set-PythonFragment $Body ($duplicates.Replace("`r`n","`n")) `
            ('        entries.setdefault(src, {"source": src, "target": dst})' + "`n    return list(entries.values())")
        # Filter each occurrence before it can cover a shorter valid alias.
        $matcher = [IO.File]::ReadAllText("$PSScriptRoot/portable_glossary.py").Replace("`r`n","`n")
        $Body = Set-PythonFragment $Body 'def select_glossary(' ($matcher + "`n`ndef select_glossary(")
        $Body = Set-PythonFragment $Body '            spans.append((pos, end))' @'
            if not _kana_boundary(haystack, pos, src):
                start = pos + 1
                continue
            spans.append((pos, end))
'@.Replace("`r`n","`n")
        # Standalone launches choose the same visible CUDA device as the overlay.
        $Body = Set-PythonFragment $Body 'import argparse' "import argparse`nfrom portable_cuda import default_device, bound_device_uuid"
        $Body = Set-PythonFragment $Body 'add_argument("--device", type=int, default=0)' 'add_argument("--device", type=int)'
        $Body = Set-PythonFragment $Body 'device=args.device,' 'device=default_device() if args.device is None else args.device,'
        $Body = Set-PythonFragment $Body 'self.engine = engine' "self.engine = engine`n        self.gpu_uuid = bound_device_uuid() if isinstance(engine, Plamo3Engine) else None"
        $Body = Set-PythonFragment $Body 'build_info=s.build_info,' 'build_info=s.build_info, gpu_uuid=s.gpu_uuid,'
    }
    if ($Body.Contains("`r") -or $Body -cmatch '(?m)^DEFAULT_(MODEL|DRAFT) = Path\(r"') {
        throw "Incomplete portable Python rewrite in $ScriptName"
    }
    return $Body
}

function New-PortableZip {
    $zip = [IO.Compression.ZipFile]::Open($partial, 'Create')
    try {
        [string[]]$paths = Get-ChildItem -LiteralPath $stage -File -Recurse -Force | ForEach-Object {
            [IO.Path]::GetRelativePath($stage,$_.FullName).Replace('\','/')
        }
        [Array]::Sort($paths, [StringComparer]::Ordinal)
        foreach ($path in $paths) {
            $entry = $zip.CreateEntry($path, 'Optimal')
            $entry.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $entry.ExternalAttributes = 0
            $stream = $entry.Open()
            try {
                $inputFile = [IO.File]::OpenRead("$stage/$path")
                try { $inputFile.CopyTo($stream) } finally { $inputFile.Dispose() }
            } finally { $stream.Dispose() }
        }
    } finally { $zip.Dispose() }
}

[void][IO.Directory]::CreateDirectory($cache)
[void][IO.Directory]::CreateDirectory($dist)
# SHA-256 from python.org's .sigstore messageDigest and PyPI's release JSON.
$embed = Get-Artifact 'https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip' '4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3'
$jinja = Get-Artifact 'https://files.pythonhosted.org/packages/62/a1/3d680cbfd5f4b8f15abc1d571870c5fc3e594bb582bc3b64ea099db13e56/jinja2-3.1.6-py3-none-any.whl' '85ece4451f492d0c13c5dd7c13a64681a86afae63a5f347908daf103ce6d2f67'
$markup = Get-Artifact 'https://files.pythonhosted.org/packages/aa/5b/bec5aa9bbbb2c946ca2733ef9c4ca91c91b6a24580193e891b5f7dbe8e1e/markupsafe-3.0.3-cp312-cp312-win_amd64.whl' '26a5784ded40c9e318cfc2bdb30fe164bdb8665ded9cd64d500a34fb42067b1c'

try {
    if ($ApkPath) {
        [IO.File]::Copy((Get-Item -LiteralPath $ApkPath).FullName,"$stage.apk")
        Test-ReleaseApk "$stage.apk" $Version $ExpectedCertSha256
    } elseif (Test-Path -LiteralPath "$dist/$apkName") {
        throw "An Android artifact already exists for $Version. Supply -ApkPath to include it."
    }
    # Only copy reviewed files. No recursive copies from a working installation.
    foreach ($item in $inputs) {
        $src = switch -Regex ($item.Source) {
            '^MadodraOverlay\.exe$' { "$repo/build/MadodraOverlay.exe" }
            # Both Windows copies come from the same reviewed asset as the APK.
            '^fast/glossaries/' { Join-Path "$repo/android/app/src/main/assets" $glossary; break }
            '^fast/(.*)' { Join-Path $FastDir $Matches[1] }
            '^crt/(.*)'  { Join-Path $CrtDir $Matches[1] }
            default      { Join-Path $repo $item.Source }
        }
        $dest = "$stage/$($item.Target)"
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
        [IO.File]::Copy($src,$dest)
        Assert-Digest $dest $item.Hash
    }
    foreach ($doc in 'README.md','LICENSE','THIRD_PARTY_LICENSES.md') {
        [IO.File]::WriteAllText("$stage/$doc", [IO.File]::ReadAllText("$repo/$doc").Replace("`r`n","`n"))
    }
    [void][IO.Directory]::CreateDirectory("$stage/docs/screenshots")
    foreach ($image in $releaseScreenshots) {
        [IO.File]::Copy("$repo/$image","$stage/$image")
    }
    [void][IO.Directory]::CreateDirectory("$stage/glossaries")
    [IO.File]::Copy("$fast/$glossary","$stage/$glossary")
    $helper = [IO.File]::ReadAllText("$PSScriptRoot/portable_cuda.py")
    [IO.File]::WriteAllText("$fast/portable_cuda.py",(ConvertTo-PortablePython 'portable_cuda.py' $helper))
    foreach ($script in 'plamo3_engine_py.py','plamo3_tokenizer.py','plamo3_server.py') {
        $body = [IO.File]::ReadAllText("$fast/$script")
        [IO.File]::WriteAllText("$fast/$script",(ConvertTo-PortablePython $script $body))
    }
    $command = '"%~dp0python\python.exe" -s "%~dp0plamo3_server.py" --glossary "%~dp0glossaries\madoka_exedra.txt" --default-source-lang ja --default-target-lang ko %*'
    [IO.File]::WriteAllText("$fast/plamo3-madoka.cmd","@echo off`r`n$command`r`n")

    [IO.Compression.ZipFile]::ExtractToDirectory($embed,$python)
    [IO.File]::WriteAllText("$python/python312._pth","python312.zip`r`n.`r`nLib\site-packages`r`n..`r`n")
    foreach ($wheel in $jinja,$markup) {
        $archive = [IO.Compression.ZipFile]::OpenRead($wheel)
        try {
            foreach ($entry in $archive.Entries) {
                if ($entry.FullName -notmatch '^(jinja2|markupsafe)/[\w.-]+\.(py|pyd)$') { continue }
                $dest = "$python/Lib/site-packages/$($entry.FullName)"
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$dest)
            }
        } finally { $archive.Dispose() }
    }
    Test-ReleaseTree $stage
    New-PortableZip
    $sums = @(Get-ChecksumLine $partial $name)
    if ($ApkPath) {
        $sums += Get-ChecksumLine "$stage.apk" $apkName
        [IO.File]::Move("$stage.apk","$dist/$apkName",$true)
    }
    [IO.File]::Move($partial,"$dist/$name",$true)
    [IO.File]::WriteAllText("$dist/SHA256SUMS.txt",($sums -join "`n") + "`n")
    $sums | ForEach-Object { Write-Host $_ }
} finally {
    [IO.File]::Delete("$stage.apk")
    [IO.File]::Delete($partial)
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
