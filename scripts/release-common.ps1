# Shared by package-release.ps1 and verify-release.ps1.
$repo = Split-Path $PSScriptRoot
$fastRelative = 'runtime/plamo3-fast'
$glossary = 'glossaries/madoka_exedra.txt'
$cudaFiles = 'cudart64_13.dll','cublas64_13.dll','cublasLt64_13.dll'
$inputs = foreach ($line in Get-Content -LiteralPath "$PSScriptRoot/release-inputs.sha256") {
    if ($line -notmatch '^([0-9A-F]{64})  ([a-z0-9_./-]+)$' -or $line.Contains('..')) {
        throw "Invalid release input: $line"
    }
    $source = $Matches[2]
    $target = $source -replace '^fast/',"$fastRelative/" -replace '^crt/','ocr_gpu/'
    [pscustomobject]@{ Source = $source; Target = $target; Hash = $Matches[1] }
}

function Assert-Digest([string]$File, [string]$Expected) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ne $Expected) {
        throw "SHA-256 mismatch: $File"
    }
}

function Test-ReleaseTree([string]$Root) {
    $files = @(Get-ChildItem -LiteralPath $Root -File -Recurse -Force)
    $required = $inputs.Target + @('README.md','LICENSE','THIRD_PARTY_LICENSES.md',$glossary,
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
        if ($file.Extension -notin '.exe','.dll','.pyd','.onnx','.zip','.cat') {
            $body = [IO.File]::ReadAllText($file.FullName)
            if ($body -match 'F:[\\/]+(Local LLM|workspace)|kato megumi|C:[\\/]+Python312|GPU-[0-9a-f]{8}|[a-z]:[\\/]+Users[\\/]+') {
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
