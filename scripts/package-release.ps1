#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._+-]*$')][string]$Version,
    [string]$FastDir = 'F:\Local LLM\runtimes\plamo3-fast',
    [string]$CrtDir = "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT",
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$ApkPath,
    [ValidatePattern('\A[0-9a-fA-F]{64}\z')][string]$ExpectedCertSha256
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/release-common.ps1"

$cache = "$repo/build/release-cache"
$dist = "$repo/dist"
$pending = "$repo/.dist-$Version-$([guid]::NewGuid().ToString('N'))"
$name = "MadodraOverlay-$Version-win64.zip"
$apkName = "MadodraOverlay-$Version-android.apk"
$stage = "$cache/stage-$([guid]::NewGuid().ToString('N'))"
$fast = "$stage/$fastRelative"
$python = "$fast/python"
$partial = "$stage.zip"

# The publisher holds dist.lock across staging and publication. Only these
# three leaf names ever change in dist. The checksum manifest moves last.
function Get-ReleaseFiles([string]$Tag) {
    "MadodraOverlay-$Tag-win64.zip"
    "MadodraOverlay-$Tag-android.apk"
    'SHA256SUMS.txt'
}

function Resolve-ReleaseStage([string]$PendingDir, [string]$DistDir) {
    if (![IO.Directory]::Exists($PendingDir)) { return }
    $dir = Get-Item -LiteralPath $PendingDir -Force
    if ($dir.Name -cnotmatch '^\.dist-(v\d+\.\d+\.\d+)-[0-9a-f]{32}$' -or
        ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }
    $files = @(Get-ReleaseFiles $Matches[1])
    $allowed = $files + @('old-0','old-1','old-2','restore.tmp','plan.tmp','.publishing')
    foreach ($entry in $dir.GetFileSystemInfos()) {
        if ($entry.Name -cnotin $allowed -or
            ($entry.Attributes -band ([IO.FileAttributes]::Directory -bor [IO.FileAttributes]::ReparsePoint))) {
            if ([IO.File]::Exists("$PendingDir/.publishing")) { throw "Inspect interrupted release at $PendingDir" }
            return
        }
    }
    if ([IO.File]::Exists("$PendingDir/.publishing")) {
        # A consumed staging slot means the rename completed. Keep all
        # backups until rollback finishes, so another interruption is safe.
        $plan = [IO.File]::ReadAllLines("$PendingDir/.publishing")
        if ($plan.Length -ne $files.Count) { throw "Incomplete release record in $PendingDir" }
        $undo = @()
        for ($i=0; $i -lt $files.Count; $i++) {
            $file = $files[$i]
            if ($plan[$i] -cnotmatch '^([0-9A-F]{64}|-) ([0-9A-F]{64})$') { throw "Invalid release record in $PendingDir" }
            $old = $Matches[1]
            $new = $Matches[2]
            if ([IO.File]::Exists("$PendingDir/$file")) { continue }
            if ($old -ne '-' -and $old -cne (Get-FileHash -LiteralPath "$PendingDir/old-$i").Hash) {
                throw "Missing or damaged backup for $file"
            }
            $live = "$DistDir/$file"
            if (![IO.File]::Exists($live)) {
                if ($old -ne '-') { $undo += $i }
                continue
            }
            if ([IO.File]::GetAttributes($live) -band [IO.FileAttributes]::ReparsePoint) { throw "Linked artifact $live" }
            $current = (Get-FileHash -LiteralPath $live).Hash
            if ($current -ceq $old) { continue }
            if ($current -cne $new) { throw "Preserving modified release file $live and backup $PendingDir" }
            $undo += $i
        }
        foreach ($i in $undo) {
            $file = $files[$i]
            if (!$plan[$i].StartsWith('- ')) {
                [IO.File]::Copy("$PendingDir/old-$i","$PendingDir/restore.tmp",$true)
                [IO.File]::Move("$PendingDir/restore.tmp","$DistDir/$file",$true)
            } else {
                [IO.File]::Delete("$DistDir/$file")
            }
        }
        [IO.File]::Delete("$PendingDir/.publishing")
    }
    foreach ($leaf in $allowed) { [IO.File]::Delete("$PendingDir/$leaf") }
    [IO.Directory]::Delete($PendingDir)
}

function Initialize-ReleaseDirectory([string]$DistDir) {
    $distInfo = [IO.Directory]::CreateDirectory($DistDir)
    if ($distInfo.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked dist directory' }
    foreach ($dir in $distInfo.Parent.GetDirectories('.dist-v*')) {
        Resolve-ReleaseStage $dir.FullName $DistDir
    }
    # A previous directory-based publisher could have left arbitrary
    # archives or user files here. Never replace or remove those files.
    $legacy = "$DistDir.previous"
    if ([IO.Directory]::Exists($legacy) -and
        !([IO.File]::GetAttributes($legacy) -band [IO.FileAttributes]::ReparsePoint) -and
        ![IO.Directory]::GetFileSystemEntries($legacy).Length) {
        [IO.Directory]::Delete($legacy)
    }
}

function Publish-ReleaseSet([string]$PendingDir, [string]$DistDir, [string[]]$Artifacts) {
    $plan = @()
    for ($i=0; $i -lt $Artifacts.Count; $i++) {
        $file = $Artifacts[$i]
        if (![IO.File]::Exists("$PendingDir/$file")) { throw "Missing staged artifact $file" }
        $live = "$DistDir/$file"
        $old = '-'
        if ([IO.Directory]::Exists($live)) { throw "Invalid artifact destination $live" }
        if ([IO.File]::Exists($live)) {
            if ([IO.File]::GetAttributes($live) -band [IO.FileAttributes]::ReparsePoint) { throw "Linked artifact $live" }
            [IO.File]::Copy($live,"$PendingDir/old-$i")
            $old = (Get-FileHash -LiteralPath "$PendingDir/old-$i").Hash
        }
        $plan += "$old $((Get-FileHash -LiteralPath "$PendingDir/$file").Hash)"
    }
    [IO.File]::WriteAllLines("$PendingDir/plan.tmp",[string[]]$plan)
    [IO.File]::Move("$PendingDir/plan.tmp","$PendingDir/.publishing")
    try {
        foreach ($file in $Artifacts) { [IO.File]::Move("$PendingDir/$file","$DistDir/$file",$true) }
        [IO.File]::Delete("$PendingDir/.publishing")
    } catch {
        Resolve-ReleaseStage $PendingDir $DistDir
        throw
    }
}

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
        # Report the effective GGUFs passed to the engine, not the shared API alias.
        $Body = Set-PythonFragment $Body '        return Plamo3Server((args.host, args.port),' `
            '        server = Plamo3Server((args.host, args.port),'
        $Body = Set-PythonFragment $Body '                            default_target_lang=args.default_target_lang)' @'
                            default_target_lang=args.default_target_lang)
        server.model_filename = Path(args.model).name
        server.draft_filename = Path(args.draft).name if args.draft else ""
        return server
'@.Replace("`r`n","`n")
        $Body = Set-PythonFragment $Body 'self._reply({"status": "ok"})' `
            'self._reply({"status": "ok", "model": s.model_filename, "draft": s.draft_filename})'
        # Bound queue and generation only for the overlay's managed requests.
        # Do not treat an ordinary TCP half-close as cancellation.
        $Body = Set-PythonFragment $Body '    def _completion(self, body, chat, ids):' @'
    def _completion(self, body, chat, ids):
        value = self.headers.get("X-Madodra-Budget-Ms", "")
        budget = min(int(value), 8000) if value.isascii() and value.isdigit() and len(value) <= 5 else None
        self._completion_deadline = time.perf_counter() + budget / 1000 if budget is not None else float("inf")
'@.Replace("`r`n","`n")
        $Body = Set-PythonFragment $Body 'deadline = time.perf_counter() + s.queue_timeout' `
            'deadline = min(self._completion_deadline, time.perf_counter() + s.queue_timeout)'
        $Body = Set-PythonFragment $Body 'disconnected = self._peer_failed()' `
            'disconnected = time.perf_counter() >= self._completion_deadline or self._peer_failed()'
        $Body = Set-PythonFragment $Body 'if s.closing.is_set() or self._peer_failed():' `
            'if s.closing.is_set() or time.perf_counter() >= self._completion_deadline or self._peer_failed():'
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

try {
    $publishLock = [IO.FileStream]::new("$dist.lock", [IO.FileMode]::OpenOrCreate,
            [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
} catch [IO.IOException] {
    throw "Release snapshot locked or inaccessible: $dist.lock"
}
try {
    Initialize-ReleaseDirectory $dist
    Assert-ReleaseVersion $Version

    $digests = [IO.File]::ReadAllText("$repo/src/app/ocr_digests.h")
    $ocrInputs = @($inputs | Where-Object { $_.Target -like 'ocr_gpu/*' -and $_.Target -notlike 'ocr_gpu/licenses/*' })
    if ($ocrInputs.Count -ne [regex]::Matches($digests,'L"ocr_gpu/').Count) { throw 'Update OCR digest count mismatch' }
    foreach ($item in $ocrInputs) {
        $pair = 'L"{0}",L"{1}"' -f $item.Target,$item.Hash.ToLowerInvariant()
        if (!$digests.Contains($pair)) { throw "Update OCR digest mismatch for $($item.Target)" }
    }
    [void][IO.Directory]::CreateDirectory($cache)
    # SHA-256 from python.org's .sigstore messageDigest and PyPI's release JSON.
    $embed = Get-Artifact 'https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip' '4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3'
    $jinja = Get-Artifact 'https://files.pythonhosted.org/packages/62/a1/3d680cbfd5f4b8f15abc1d571870c5fc3e594bb582bc3b64ea099db13e56/jinja2-3.1.6-py3-none-any.whl' '85ece4451f492d0c13c5dd7c13a64681a86afae63a5f347908daf103ce6d2f67'
    $markup = Get-Artifact 'https://files.pythonhosted.org/packages/aa/5b/bec5aa9bbbb2c946ca2733ef9c4ca91c91b6a24580193e891b5f7dbe8e1e/markupsafe-3.0.3-cp312-cp312-win_amd64.whl' '26a5784ded40c9e318cfc2bdb30fe164bdb8665ded9cd64d500a34fb42067b1c'

    [void][IO.Directory]::CreateDirectory($pending)
    [IO.File]::Copy((Get-Item -LiteralPath $ApkPath).FullName,"$pending/$apkName")
    Test-ReleaseApk "$pending/$apkName" $Version $ExpectedCertSha256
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
    [IO.File]::Move($partial,"$pending/$name")
    $sums = @(
        Get-ChecksumLine "$pending/$name" $name
        Get-ChecksumLine "$pending/$apkName" $apkName
    )
    [IO.File]::WriteAllText("$pending/SHA256SUMS.txt",($sums -join "`n") + "`n")
    $verification = @{ ZipPath = "$pending/$name"; ArtifactsOnly = $true; PublisherLock = $publishLock }
    if ($ExpectedCertSha256) { $verification.ExpectedCertSha256 = $ExpectedCertSha256 }
    & "$PSScriptRoot/verify-release.ps1" @verification
    Publish-ReleaseSet $pending $dist @($name,$apkName,'SHA256SUMS.txt')
    Write-Host "Published $dist"
    $sums | ForEach-Object { Write-Host $_ }
} finally {
    try {
        Resolve-ReleaseStage $pending $dist
        if ([IO.File]::Exists($partial)) { [IO.File]::Delete($partial) }
        if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    } finally { $publishLock.Dispose() }
}
