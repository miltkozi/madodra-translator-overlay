#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._+-]*$')][string]$Version,
    [string]$FastDir = 'F:\Local LLM\runtimes\plamo3-fast',
    [string]$CrtDir = "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT"
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/release-common.ps1"

$cache = "$repo/build/release-cache"
$dist = "$repo/dist"
$name = "MadodraOverlay-$Version-win64.zip"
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
    # Only copy reviewed files. No recursive copies from a working installation.
    foreach ($item in $inputs) {
        $src = switch -Regex ($item.Source) {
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
    [void][IO.Directory]::CreateDirectory("$stage/glossaries")
    [IO.File]::Copy("$fast/$glossary","$stage/$glossary")
    $helper = [IO.File]::ReadAllText("$PSScriptRoot/portable_cuda.py")
    [IO.File]::WriteAllText("$fast/portable_cuda.py",$helper.Replace("`r`n","`n"))
    foreach ($script in 'plamo3_engine_py.py','plamo3_tokenizer.py','plamo3_server.py') {
        $body = [IO.File]::ReadAllText("$fast/$script")
        $body = $body -replace '(?m)^(DEFAULT_(?:MODEL|DRAFT)) = Path\(r".*\\([^"\\]+\.gguf)"\)', '$1 = Path(__file__).resolve().parents[2] / "models" / "$2"'
        if ($script -eq 'plamo3_engine_py.py') {
            $body = $body -replace '(?s)            roots = sorted\(CUDA_ROOT\.glob.*?(?=            for folder in dict\.fromkeys)', (
                "            from portable_cuda import dll_folders`n            folders = dll_folders(path.parent, CUDA_ROOT)`n")
        } elseif ($script -eq 'plamo3_server.py') {
            # The overlay supplies a visible CUDA ordinal. Standalone launches
            # use the same capability policy and rank by total device memory.
            $body = $body.Replace('import argparse',"import argparse`nfrom portable_cuda import default_device, bound_device_uuid")
            $body = $body.Replace('add_argument("--device", type=int, default=0)','add_argument("--device", type=int)')
            $body = $body.Replace('device=args.device,','device=default_device() if args.device is None else args.device,')
            $body = $body.Replace('self.engine = engine',"self.engine = engine`n        self.gpu_uuid = bound_device_uuid() if isinstance(engine, Plamo3Engine) else None")
            $body = $body.Replace('build_info=s.build_info,','build_info=s.build_info, gpu_uuid=s.gpu_uuid,')
        }
        [IO.File]::WriteAllText("$fast/$script",$body.Replace("`r`n","`n"))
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
    $digest = (Get-FileHash -LiteralPath $partial).Hash.ToLowerInvariant()
    [IO.File]::Move($partial,"$dist/$name",$true)
    [IO.File]::WriteAllText("$dist/SHA256SUMS.txt","$digest  $name`n")
    Write-Host "$digest  $dist/$name ($((Get-Item -LiteralPath "$dist/$name").Length) bytes)"
} finally {
    [IO.File]::Delete($partial)
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
