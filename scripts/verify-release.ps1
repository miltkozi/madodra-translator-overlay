#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ZipPath,
    [string]$ModelPath = 'F:\Local LLM\models\PLaMo-3-Translate-0.8B\plamo-3-translate-0.8b-Q4_K_M.gguf',
    [string]$Model2Path = 'F:\Local LLM\models\PLaMo-3-Translate-2B\plamo-3-translate-2b-Q4_K_M.gguf',
    [string]$Model8Path = 'F:\Local LLM\models\PLaMo-3-Translate-8B\plamo-3-translate-8b-Q4_K_M.gguf',
    [string]$CudaBin = "$env:ProgramFiles\NVIDIA GPU Computing Toolkit\CUDA\v13.3\bin\x64",
    [string]$Dumpbin,
    [switch]$ArtifactsOnly,
    [Parameter(DontShow)][IO.FileStream]$PublisherLock,
    [ValidateNotNullOrEmpty()][string]$ApkPath,
    [ValidatePattern('\A[0-9a-fA-F]{64}\z')][string]$ExpectedCertSha256
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. "$PSScriptRoot/release-common.ps1"

# Keep the exact input set locked from the first lookup until extraction
# completes. The packager already owns this lock when checking private staging.
function Read-ReleaseSnapshot {
    $resolvedZip = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ZipPath)
    $folder = [IO.DirectoryInfo]::new([IO.Path]::GetDirectoryName($resolvedZip))
    $dist = $folder.FullName
    $ownLock = $null
    if ($PublisherLock) {
        $dist = [IO.Path]::GetFullPath("$repo/dist")
        if (!$ArtifactsOnly -or !$PublisherLock.CanWrite -or $PublisherLock.Name -ne "$dist.lock" -or
            $folder.Parent.FullName -ne [IO.Path]::GetFullPath($repo) -or
            $folder.Name -cnotmatch '^\.dist-v\d+\.\d+\.\d+-[0-9a-f]{32}$') {
            throw 'Invalid release staging lock'
        }
    } else {
        try {
            $ownLock = [IO.FileStream]::new("$dist.lock", [IO.FileMode]::OpenOrCreate,
            [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
        } catch [IO.IOException] {
            throw "Release snapshot locked or inaccessible: $dist.lock"
        }
    }
    try {
        foreach ($candidate in [IO.Directory]::GetDirectories([IO.Path]::GetDirectoryName($dist),'.dist-v*')) {
            if ([IO.File]::Exists("$candidate/.publishing")) {
                throw "Incomplete release publication. Run package-release.ps1 to recover $candidate"
            }
        }
        $zip = Get-Item -LiteralPath $ZipPath
        if ($zip.Name -cnotmatch '^MadodraOverlay-(v\d+\.\d+\.\d+)-win64\.zip$') { throw 'Unexpected Windows ZIP filename' }
        $version = $Matches[1]
        Assert-ReleaseVersion $version
        $apkName = "MadodraOverlay-$version-android.apk"
        $sibling = Join-Path $zip.DirectoryName $apkName
        if (!$ApkPath) { $ApkPath = $sibling }
        $apk = Get-Item -LiteralPath $ApkPath
        if (!$apk.Name.Equals($apkName) -or !$apk.DirectoryName.Equals($zip.DirectoryName, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Expected $apkName beside $($zip.Name)"
        }
        $expected = @(
            Get-ChecksumLine $zip.FullName $zip.Name
            Get-ChecksumLine $apk.FullName $apk.Name
        )
        $manifest = [IO.File]::ReadAllBytes("$($zip.DirectoryName)/SHA256SUMS.txt")
        if ($manifest.Length -ge 3 -and $manifest[0] -eq 0xef -and $manifest[1] -eq 0xbb -and $manifest[2] -eq 0xbf) {
            throw 'SHA256SUMS.txt must not have a UTF-8 BOM'
        }
        if ($manifest -contains 0x0d) { throw 'SHA256SUMS.txt must use LF line endings only' }
        $expectedBytes = [Text.Encoding]::UTF8.GetBytes(($expected -join "`n") + "`n")
        if (![Linq.Enumerable]::SequenceEqual($manifest, $expectedBytes)) {
            throw 'SHA256SUMS.txt does not exactly match the release artifacts'
        }
        Write-Host "SHA256SUMS.txt OK: $($expected.Count) artifact(s)."
        Test-ReleaseApk $apk.FullName $version $ExpectedCertSha256
        if ($ArtifactsOnly) {
            $archive = [IO.Compression.ZipFile]::OpenRead($zip.FullName)
            try {
                if (!$archive.GetEntry('MadodraOverlay.exe')) { throw 'Missing release executable' }
                foreach ($entry in $archive.Entries) {
                    $stream = $entry.Open()
                    try { $stream.CopyTo([IO.Stream]::Null) } finally { $stream.Dispose() }
                }
            } finally { $archive.Dispose() }
            return
        }
        [IO.Compression.ZipFile]::ExtractToDirectory($zip.FullName,$root)
    } finally {
        if ($ownLock) { $ownLock.Dispose() }
    }
}

if ($ArtifactsOnly) { Read-ReleaseSnapshot; return }
if (!$Dumpbin) {
    $Dumpbin = Get-Command dumpbin.exe -CommandType Application -ErrorAction Ignore | Select-Object -First 1 -ExpandProperty Source
    if (!$Dumpbin) {
        $Dumpbin = Get-ChildItem "$env:ProgramFiles\Microsoft Visual Studio\2022\*\VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe" |
            Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
    }
}
if (!$Dumpbin) { throw 'Specify -Dumpbin with the full path to x64 dumpbin.exe.' }
$Dumpbin = (Get-Item -LiteralPath $Dumpbin).FullName
$root = Join-Path ([IO.Path]::GetTempPath()) "Madodra clean $([guid]::NewGuid().ToString('N'))"
$fast = Join-Path $root 'runtime\plamo3-fast'
$python = "$fast\python\python.exe"
$overlay = "$root\MadodraOverlay.exe"
$cuda = "$root\runtime\cuda13"
$models = @{
    '0.8b' = @($ModelPath,'70891EC70DC7AB4205745A38307867C2881B99239F20327927633ABFE4BC9EC6')
    '2b'   = @($Model2Path,'1FFD9073AFCC70E35CCC942428AA2B73D7AA2B9EA779BF504B775369E0276C13')
    '8b'   = @($Model8Path,'94E5D3F91B421F7C8900DDAAC27B11A19F7441426C954BBB25A2FD60A1640187')
}
$system = [Environment]::SystemDirectory

function Get-UserFileState {
    foreach ($name in 'config.json','cache.json') {
        $file = Get-Item -LiteralPath "$repo/$name" -ErrorAction Ignore
        if ($file) { "$name $($file.LastWriteTimeUtc.Ticks) $((Get-FileHash -LiteralPath $file.FullName).Hash)" }
    }
}

function Test-PortBusy {
    return 18082 -in [Net.NetworkInformation.IPGlobalProperties]::GetIPGlobalProperties().GetActiveTcpListeners().Port
}

function Test-Imports {
    # Explicit OS list. Installed redistributables in System32 must never mask missing app-local files.
    $os = ('advapi32 bcrypt cabinet comctl32 crypt32 d2d1 d3d12 dbghelp directwrite dwmapi dwrite dxgi ' +
        'gdi32 imm32 iphlpapi kernel32 msi msvcrt ntdll ole32 oleaut32 propsys psapi rpcrt4 secur32 ' +
        'setupapi shell32 shlwapi user32 userenv version windowscodecs winhttp winmm ws2_32 wtsapi32') -split ' '
    $counts = [ordered]@{Windows=0; Bundled=0; CUDA=0; External=0}
    $images = @(Get-ChildItem -LiteralPath $root -Recurse -File -Force | Where-Object Extension -in '.exe','.dll','.pyd')
    $ordinalCount = 0
    foreach ($pe in $images) {
        $lines = & $Dumpbin /nologo /imports $pe.FullName
        if ($LASTEXITCODE) { throw "dumpbin failed on $pe" }
        $libraries = @()
        foreach ($line in $lines) {
            if ($line -match '^\s+(\S+\.dll)\s*$') {
                $dll = $Matches[1]
                $libraries += $dll
                $exports = $null
            } elseif ($pe.FullName -eq $overlay) {
                # Keep in sync with tests/tests_model.cpp, including import-by-ordinal.
                if ($line -match '^\s+Ordinal\s+(\d+)\s*$') {
                    $number = $Matches[1]
                    if (!$exports) { $exports = & $Dumpbin /nologo /exports "$system\$dll" }
                    $symbol = $exports -match "^\s+$number\s+[0-9a-f]+\s+[0-9a-f]+\s+\S+"
                    if (!$symbol) { throw "Unresolved $dll ordinal $number" }
                    $line = $symbol[0]
                    $ordinalCount++
                }
                if ($line -match '\b(OpenProcess|ReadProcessMemory|WriteProcessMemory|VirtualAllocEx|CreateRemoteThread|SetWindowsHookEx|SendInput|keybd_event|mouse_event|InjectTouchInput|InjectSyntheticPointerInput)') {
                    throw "Forbidden overlay import: $line"
                }
            }
        }
        if ($pe.Name -eq 'python3.dll') {
            # The stable ABI DLL only forwards functions to the versioned runtime.
            $targets = & $Dumpbin /nologo /exports $pe.FullName | ForEach-Object {
                if ($_ -match '\(forwarded to ([^.]+)\.') { "$($Matches[1]).dll" }
            } | Sort-Object -Unique
            if ('python312.dll' -notin $targets) { throw 'Missing Python ABI forwarders' }
            $libraries += $targets
        }
        if (!$libraries.Count) { throw "No imports parsed for $pe" }
        foreach ($dll in $libraries) {
            # Nested extension modules also see the hosting python.exe directory.
            if ((Test-Path -LiteralPath "$($pe.DirectoryName)\$dll" -PathType Leaf) -or
                ($pe.Extension -eq '.pyd' -and (Test-Path -LiteralPath "$fast\python\$dll" -PathType Leaf))) { $class = 'Bundled' }
            elseif ($dll -in $cudaFiles) { $class = 'CUDA' }
            elseif ($dll -like 'api-ms-win-*.dll' -or [IO.Path]::GetFileNameWithoutExtension($dll) -in $os) { $class = 'Windows' }
            else { $class = 'External'; Write-Warning "$($pe.Name) requires external $dll" }
            $counts[$class]++
            Write-Verbose "$($pe.Name) -> $dll ($class)"
        }
    }
    Write-Host "$($images.Count) PE files (normal + delayed imports): $($counts | ConvertTo-Json -Compress)"
    if ($counts.External) { throw 'Unexpected external DLL imports' }
    if (!$ordinalCount) { throw 'Expected overlay ordinal imports' }
    Write-Host "Overlay: $ordinalCount ordinals resolved, no blocked imports."
}

function New-TestProcess([string]$File) {
    $start = [Diagnostics.ProcessStartInfo]::new($File)
    $start.WorkingDirectory = $root
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $start.RedirectStandardError = $true
    $start.StandardOutputEncoding = $start.StandardErrorEncoding = [Text.Encoding]::UTF8
    return $start
}

function Stop-TestProcess($Process) {
    if (!$Process.HasExited) { $Process.Kill($true) }
    if (!$Process.WaitForExit(10000)) { throw "Could not stop PID $($Process.Id)" }
    $Process.Dispose()
}

function Invoke-Smoke([string]$File,[string[]]$Arguments) {
    $start = New-TestProcess $File
    foreach ($arg in $Arguments) { $start.ArgumentList.Add($arg) }
    $process = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if ($Arguments[0] -eq '--test-image') {
            # Observe the real OCR process while the DirectML session is active.
            $timer = [Diagnostics.Stopwatch]::StartNew()
            $seen = @{}
            while (!$process.WaitForExit(30) -and $timer.Elapsed.TotalSeconds -lt 15) {
                $process.Refresh()
                try {
                    foreach ($module in $process.Modules) {
                        if ($module.ModuleName -match '^(msvcp140|vcruntime140)(_1)?\.dll$') {
                            $seen[$module.ModuleName] = $module.FileName
                        }
                    }
                } catch { if (!$process.HasExited) { throw } }
                if ($seen.Count -eq 4) { break }
            }
            foreach ($dll in 'msvcp140.dll','msvcp140_1.dll','vcruntime140.dll','vcruntime140_1.dll') {
                if ($seen[$dll] -ne "$root\ocr_gpu\$dll") { throw "Expected OCR-local $dll, observed $($seen[$dll])" }
            }
            Write-Host 'All four VC++ runtime DLLs loaded from ocr_gpu.'
        }
        if (!$process.WaitForExit(90000)) { throw "Timeout: $File $Arguments" }
        if ($process.ExitCode) { throw "$File exited $($process.ExitCode): $($stderr.Result) $($stdout.Result)" }
        return $stdout.Result.Trim()
    } finally { Stop-TestProcess $process }
}

function Test-Overlay {
    $idle = Invoke-Smoke $overlay @('--idle-probe') | ConvertFrom-Json
    if ($idle.capture_exclusion -ne $true) { throw 'WDA_EXCLUDEFROMCAPTURE failed' }
    $null = Invoke-Smoke $overlay @('--test-settings-gui','settings.png')
    $png = [IO.File]::ReadAllBytes("$root\settings.png")
    if ($png.Length -lt 1000 -or [BitConverter]::ToString($png,0,8) -ne '89-50-4E-47-0D-0A-1A-0A') { throw 'Bad settings preview' }
    $ocr = Invoke-Smoke $overlay @('--test-image','settings.png','--mode','ui','--ocr-backend','auto','--out','ocr.png') | ConvertFrom-Json
    if (!$ocr.ocr_adapter -or $ocr.ocr_adapter -match 'CPU' -or $ocr.ocr_model -eq 'winrt') { throw "GPU OCR failed: $($ocr.ocr_status)" }
    Write-Host "Overlay OK: WDA 0x11, settings PNG, GPU OCR $($ocr.ocr_adapter) $($ocr.ocr_model)"
}

function Get-OverlayPlan {
    $plan = Invoke-Smoke $overlay @('--test-fast-launch') | ConvertFrom-Json
    $terms = "$fast\glossaries\madoka_exedra.txt"
    if ($plan.terms -ne $terms -or $plan.editor.Replace('/','\') -ne $terms -or
        !$plan.command.StartsWith('cmd.exe /d /v:off /s /c ""' + $fast + '\plamo3-madoka.cmd" ') -or
        !$plan.command.EndsWith(' --glossary "' + $terms + '""') -or $plan.command -notmatch ' --device \d+ ') {
        throw "Overlay did not select bundled Fast launcher and glossary: $plan"
    }
    return $plan.command.Substring('cmd.exe '.Length)
}

function Test-FastServer([object[]]$AllowedGpus,[string]$Size,[int]$K,[switch]$ForceGpu,[string]$Plan) {
    if (Test-PortBusy) { throw 'Port 18082 is already in use' }
    $start = New-TestProcess "$system\cmd.exe"
    $start.Environment['CUDA_PATH'] = $cuda
    if ($ForceGpu) { $start.Environment['CUDA_VISIBLE_DEVICES'] = $AllowedGpus[0].uuid }
    elseif ($start.Environment.ContainsKey('CUDA_VISIBLE_DEVICES')) { throw 'Unexpected GPU override' }
    $model = "plamo-3-translate-$Size-Q4_K_M.gguf"
    if ($Plan) {
        if (!$Plan.Contains($model)) { throw "Unexpected overlay command: $Plan" }
        $start.Arguments = $Plan
    } else {
        $draft = if ($K) { '"models\plamo-3-translate-0.8b-Q4_K_M.gguf"' } else { 'none' }
        $start.Arguments = '/d /v:off /s /c ""{0}\plamo3-madoka.cmd" --host 127.0.0.1 --port 18082 --slots 4 --max-ctx 4096 --model "models\{1}" --draft {2} --k {3} --glossary "{0}\glossaries\madoka_exedra.txt""' -f $fast,$model,$draft,$K
    }
    $server = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $server.StandardOutput.ReadToEndAsync()
        $stderr = $server.StandardError.ReadToEndAsync()
        $url = 'http://127.0.0.1:18082'
        $timer = [Diagnostics.Stopwatch]::StartNew()
        while ($true) {
            if ($server.HasExited) { throw "Server failed: $($stderr.Result) $($stdout.Result)" }
            if ($timer.Elapsed.TotalSeconds -gt 90) { throw 'Server startup timed out' }
            if (Test-PortBusy) {
                try { if ((Invoke-RestMethod "$url/health" -NoProxy -TimeoutSec 3).status -eq 'ok') { break } }
                catch { Write-Verbose "$_" }
            }
            Start-Sleep -Milliseconds 250
        }
        $props = Invoke-RestMethod "$url/props" -NoProxy -TimeoutSec 5
        # CUDA, DXGI and nvidia-smi can enumerate equal-memory cards differently.
        $Gpu = $AllowedGpus | Where-Object uuid -eq $props.gpu_uuid
        if (!$Gpu) { throw "Unexpected GPU for $Size K=$K : $($props.gpu_uuid)" }
        $sm = $Gpu.cap.Replace('.','')
        if ($props.glossary_entries -ne $expectedTerms -or $props.total_slots -ne 4 -or $props.speculative_k -ne $K -or
            $props.build_info -ne "plamo3-fast-cuda-sm_$sm") {
            throw "Unexpected device or server properties for $($Gpu.name), $Size K=$K : $props"
        }
        $body = @{
            model='plamo-3-translate'; messages=@(@{role='user';content='今日はいい天気ですね。'})
            chat_template_kwargs=@{source_lang='ja';target_lang='ko'}
            temperature=0; max_tokens=64; stream=$false
        } | ConvertTo-Json -Depth 5
        $answer = Invoke-RestMethod "$url/v1/chat/completions" -Method Post -NoProxy -TimeoutSec 60 -Body ([Text.Encoding]::UTF8.GetBytes($body)) -ContentType 'application/json; charset=utf-8'
        $ko = $answer.choices[0].message.content
        if ($ko -notmatch '[가-힣]') { throw "Expected Korean: $ko" }
        $child = Get-Process -Name python -ErrorAction Ignore | Where-Object Path -eq $python
        $loaded = $child.Modules.FileName
        foreach ($lib in "$fast\plamo3_engine.dll","$cuda\bin\x64\cublas64_13.dll","$cuda\bin\x64\cublasLt64_13.dll") {
            if ($lib -notin $loaded) { throw "Not loaded from test directory: $lib. Loaded: $($loaded -match 'cublas|plamo3_engine')" }
        }
        $mode = if ($Plan) { 'overlay' } elseif ($ForceGpu) { 'visible device' } else { 'automatic' }
        Write-Host "$Size K=$K $mode $($Gpu.name) sm_$sm OK: health, $expectedTerms terms, staged engine and cuBLAS, JP -> KO: $ko"
        return $Gpu
    } finally {
        Stop-TestProcess $server
        for ($i=0; $i -lt 50 -and (Test-PortBusy); $i++) { Start-Sleep -Milliseconds 100 }
        if (Test-PortBusy) { throw 'Port 18082 still open' }
    }
}

$before = (Get-UserFileState) -join '|'
$original = @{}
try {
    Read-ReleaseSnapshot
    foreach ($variable in Get-ChildItem Env: | Where-Object Name -Match '^(PATH|CUDA_.*|PYTHON.*|VIRTUAL_ENV|CONDA_PREFIX)$') {
        $original[$variable.Name] = $variable.Value
        Remove-Item -LiteralPath "Env:$($variable.Name)"
    }
    $env:PATH = "$system;$env:SystemRoot"
    Test-ReleaseTree $root
    Test-Imports
    Test-Overlay
    $null = Get-OverlayPlan
    Write-Host 'Pre-setup overlay launcher, server glossary and editor glossary are bundled.'
    $code = @'
import os, sys, pathlib, jinja2, markupsafe, plamo3_tokenizer, plamo3_engine_py, plamo3_server, portable_cuda
base = pathlib.Path(sys.executable).resolve().parent.parent
assert not {'CUDA_PATH','PYTHONHOME','PYTHONPATH','VIRTUAL_ENV','CONDA_PREFIX'} & os.environ.keys()
assert os.environ['PATH'].lower().split(';') == [os.environ['SYSTEMROOT'].lower() + r'\system32', os.environ['SYSTEMROOT'].lower()]
assert sys.flags.isolated and sys.flags.no_user_site and sys.flags.ignore_environment
assert all(pathlib.Path(p).resolve().is_relative_to(base) for p in sys.path)
# Check duplicates with the packaged parser, leaving the real glossary untouched.
import tempfile
with tempfile.TemporaryDirectory() as tmp:
    terms = pathlib.Path(tmp) / 'duplicates.txt'
    terms.write_text('cat => first\ndog => second\ncat => later\n', encoding='utf-8')
    assert plamo3_server.load_glossary(terms) == [
        {'source': 'cat', 'target': 'first'}, {'source': 'dog', 'target': 'second'}]
# Test-ReleaseTree has verified this glossary against release-inputs.sha256.
entries = plamo3_server.load_glossary(base / 'glossaries' / 'madoka_exedra.txt')
for line in pathlib.Path(sys.argv[1]).read_text(encoding='utf-8').splitlines():
    phrase, expected = line.split('|')
    for ordered in (entries, entries[::-1]):
        hits = plamo3_server.select_glossary(ordered, [{'role': 'user', 'content': phrase}])
        assert sorted(e['source'] for e in hits) == sorted(filter(None, expected.split(','))), (phrase, hits)
print(len(entries))
'@
    $expectedTerms = [int](Invoke-Smoke $python @('-s','-c',$code,"$repo/tests/glossary_cases.txt"))
    if ($expectedTerms -lt 1) { throw 'Empty release glossary' }
    Write-Host 'Embedded Python isolated imports OK'
    [void][IO.Directory]::CreateDirectory("$root\models")
    [void][IO.Directory]::CreateDirectory("$cuda\bin\x64")
    foreach ($size in $models.Keys) {
        $dest = "$root\models\plamo-3-translate-$size-Q4_K_M.gguf"
        Copy-Item -LiteralPath $models[$size][0] -Destination $dest
        Assert-Digest $dest $models[$size][1]
    }
    foreach ($dll in $cudaFiles) { Copy-Item -LiteralPath "$CudaBin\$dll" -Destination "$cuda\bin\x64" }
    $loaderCheck = @'
import os, pathlib, struct, plamo3_engine_py as engine, portable_cuda
cuda = pathlib.Path.cwd() / 'runtime' / 'cuda13'
assert portable_cuda.dll_folders(cuda, cuda)[0] == cuda
# Corrupt only synthetic copies in the temporary extraction. The two other
# files must be valid DLLs so each position is independently exercised.
bad = cuda.parent / 'bad-cuda'
folder = bad / 'bin/x64'
folder.mkdir(parents=True)
os.environ['CUDA_PATH'] = str(bad)
image = pathlib.Path(engine.find_dll()).with_name('python').joinpath('vcruntime140.dll').read_bytes()
wrong_machine = bytearray(image)
pe, = struct.unpack_from('<I', image, 60)
struct.pack_into('<H', wrong_machine, pe + 4, 0x14c)
names = ('cudart64_13.dll', 'cublas64_13.dll', 'cublasLt64_13.dll')
for name in names:
    (folder / name).write_bytes(image)
assert portable_cuda.dll_folders(cuda, cuda) == [folder]
for name, broken in zip(names, (b'corrupt', wrong_machine, image[:pe + 24])):
    (folder / name).write_bytes(broken)
    fallback = portable_cuda.dll_folders(cuda / 'bin/x64', cuda)
    assert folder not in fallback and cuda / 'bin/x64' in fallback, fallback
    (folder / name).write_bytes(image)
    # Even a valid managed Toolkit cannot bypass a corrupt engine sibling.
    sibling = bad / name
    sibling.write_bytes(broken)
    try:
        portable_cuda.dll_folders(bad, cuda)
    except RuntimeError as error:
        assert str(sibling) in str(error), error
    else:
        raise AssertionError(f'Accepted invalid engine sibling: {sibling}')
    finally:
        sibling.unlink()
os.environ['CUDA_PATH'] = str(cuda)
registered = []
register = os.add_dll_directory
def observe(path):
    registered.append(pathlib.Path(path))
    return register(path)
os.add_dll_directory = observe
lib = engine._load_dll(engine.find_dll())
assert registered == [(cuda / 'bin' / 'x64').resolve()], registered
print('OK')
'@
    if ((Invoke-Smoke $python @('-s','-c',$loaderCheck)) -ne 'OK') { throw 'CUDA directory registration failed' }
    Write-Host 'Invalid engine siblings rejected. CUDA fallback passed for corrupt, wrong-machine and truncated DLLs. Valid managed runtime registered only bin/x64.'
    $gpus = @(& "$system\nvidia-smi.exe" --query-gpu=name,uuid,compute_cap,memory.total --format=csv,noheader,nounits |
        ConvertFrom-Csv -Header name,uuid,cap,memory |
        Where-Object { $_.cap -in '7.5','8.6','8.9' -or [double]$_.cap -ge 12 } |
        Sort-Object { [int]$_.memory } -Descending)
    if (!$gpus.Count) { throw 'No suitable CUDA GPUs detected' }
    $best = @($gpus | Where-Object { [int]$_.memory -eq [int]$gpus[0].memory })
    $selected = Test-FastServer $best '0.8b' 0
    foreach ($other in ($gpus | Where-Object uuid -ne $selected.uuid)) {
        $null = Test-FastServer $other '0.8b' 0 -ForceGpu
    }
    $null = Test-FastServer $best '2b' 5
    # Only the temporary extraction gets a settings file. Run the exact
    # configured command from the EXE, without overriding GPU visibility.
    $settings = @{translation_server=@{backend='plamo3-fast';model='8b';blackwell=($selected.cap -eq '12.0');draft=$true}}
    [IO.File]::WriteAllText("$root\config.json",($settings | ConvertTo-Json))
    $null = Test-FastServer $best '8b' 7 -Plan (Get-OverlayPlan)
} finally {
    foreach ($key in $original.Keys) { [Environment]::SetEnvironmentVariable($key,$original[$key]) }
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
    if ((Test-Path -LiteralPath $root) -or (Get-Process -Name python,MadodraOverlay -ErrorAction Ignore | Where-Object Path -in $python,$overlay)) {
        throw 'Test process or temporary extraction remains'
    }
    if (((Get-UserFileState) -join '|') -ne $before) { throw 'Workspace config.json or cache.json changed' }
}
Write-Host 'PASS: temporary files removed, no test processes, port 18082 closed, config/cache unchanged.'
