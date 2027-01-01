# AI 에이전트용 Madodra 설치 지침

Claude, Codex, Antigravity 등이 “내 PC나 폰에 설치해 줘”라는 요청을 받으면 **요청한 플랫폼만** 처리하세요. [공통 검증](#공통-검증) → [Windows](#windows-설치) 또는 [Android](#android-설치) → [설치 후 점검](#설치-후-점검) 순서입니다.

## 절대 원칙

- **공식 최신 정식 [GitHub Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)의 ZIP 또는 APK만 사용합니다.** 같은 릴리스의 `SHA256SUMS.txt`와 SHA-256이 일치하기 전에는 압축 해제·전송·실행·설치하지 마세요. 검증에 실패하면 중단합니다. 미러나 구버전으로 대체하지 마세요.
- **소스 빌드 금지.** 사용자가 개발·빌드를 명시적으로 요청했을 때만 [개발 문서](development.md)를 사용하세요. 일반 설치에는 저장소 복제, MSVC, CUDA Toolkit, Gradle, NDK, 시스템 Python이 필요하지 않습니다.
- **게임과 격리합니다.** `SteamLibrary` 등 게임 설치 폴더의 열람·검색·쓰기·수정, 게임 프로세스 메모리 접근, 인젝션, 후킹, 보호 화면 우회는 금지합니다. 게임은 사용자가 직접 실행합니다.
- **기존 데이터를 보존합니다.** `config.json`, `cache.json`, 용어집, 모델, Android 앱 데이터를 덮어쓰거나 삭제하지 마세요. 기존 폴더에 압축을 풀지 마세요. ADB는 `adb install -r`로 설치하고 `adb uninstall`, 데이터 초기화, 다운그레이드는 금지합니다.
- **실행 중인 오버레이와 서버를 허락 없이 종료하지 마세요.** 앱 내 업데이트와 외부 API 전환도 관리 서버를 종료할 수 있습니다. 실행 중인 Android 앱 교체도 먼저 사용자와 시점을 맞추세요.
- **API 키·토큰은 사용자가 앱에 직접 입력합니다.** 값을 요청하거나 읽어 내지 마세요. 대화, 명령 인수, 파일, 로그, 캡처, 저장소에 평문으로 남기거나 커밋하지 마세요. 키 입력 중 화면 기록도 중지합니다. 라이선스 동의, 유료 서비스 선택, USB 승인과 화면 공유는 사용자가 결정합니다.

## 공통 검증

일반 권한의 **PowerShell 7**에서 공통 블록을 실행하고 해당 플랫폼의 명령만 이어서 실행하세요. 같은 세션에서 대상별로 한 번씩 검증합니다. 폰 설치라면 첫 블록의 `$target`을 `'android'`로 바꾸세요. 오류가 나면 이후 명령을 실행하지 마세요.

```powershell
$ErrorActionPreference = 'Stop'
$expected = $null
$artifact = $null
$target = 'windows'  # 폰은 'android'
$suffix = switch -CaseSensitive ($target) {
    'windows' { 'win64.zip' }
    'android' { 'android.apk' }
    default { throw 'Unknown platform' }
}
$repo = 'miltkozi/madodra-translator-overlay'
$release = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/latest"
$tag = [string]$release.tag_name
if ($release.draft -or $release.prerelease -or $tag -cnotmatch '^v[0-9]+\.[0-9]+\.[0-9]+$') {
    throw 'Unexpected release'
}
$name = "MadodraOverlay-$tag-$suffix"
$stage = Join-Path ([IO.Path]::GetTempPath()) ("Madodra-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $stage | Out-Null
foreach ($file in @('SHA256SUMS.txt', $name)) {
    $asset = @($release.assets | Where-Object { $_.name -ceq $file })
    $url = "https://github.com/$repo/releases/download/$tag/$file"
    if ($asset.Count -ne 1 -or $asset[0].browser_download_url -cne $url) {
        throw "Missing or unexpected asset: $file"
    }
    $path = Join-Path $stage $file
    Invoke-WebRequest -Uri $url -OutFile $path
    if ((Get-Item -LiteralPath $path).Length -ne $asset[0].size) {
        throw "Size mismatch: $file"
    }
}
$artifact = Join-Path $stage $name
$manifest = Get-Content -LiteralPath (Join-Path $stage 'SHA256SUMS.txt')
$rows = @($manifest | Where-Object { $_ -clike "*  $name" })
$pattern = '^([a-fA-F0-9]{64})  ' + [regex]::Escape($name) + '$'
if ($rows.Count -ne 1 -or $rows[0] -cnotmatch $pattern) {
    throw 'Missing, duplicate or malformed checksum'
}
$expected = $Matches[1]
function Assert-MadodraArtifact {
    if ((Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash -ine $expected) {
        throw "SHA-256 mismatch: $name"
    }
}
Assert-MadodraArtifact
Write-Output "SHA-256 OK  $name"
```

`MadodraOverlay-v*-win64.zip`과 `MadodraOverlay-v*-android.apk` 중 요청한 파일의 행만 사용합니다. 체크섬 형식은 해시 64자리, 공백 두 칸, 정확한 파일명입니다. 인증서 오류를 무시하거나 시스템 보호 기능을 끄지 마세요.

## Windows 설치

### 1. 기존 설치와 PC 환경 확인

Windows 10 버전 2004 이상 또는 Windows 11 x64인지 확인합니다. 기존 설치 여부는 사용자가 알려 준 앱 위치와 실행 상태로 확인하고 디스크 전체를 검색하지 마세요. 이미 설치됐다면 새 폴더 설치를 건너뛰세요. 업데이트를 원하면 서버 중지 가능 여부를 확인한 뒤 기존 앱의 **업데이트 확인 → 지금 업데이트**를 사용합니다. 앱도 공식 ZIP의 SHA-256을 검증합니다.

```powershell
Get-Process -Name MadodraOverlay -ErrorAction SilentlyContinue | Select-Object Id, ProcessName
Get-CimInstance -ClassName Win32_VideoController | Select-Object Name, AdapterRAM, DriverVersion
Get-NetConnectionProfile | Select-Object NetworkCategory, IPv4Connectivity, IPv6Connectivity
if (Get-Command nvidia-smi -ErrorAction SilentlyContinue) {
    nvidia-smi --query-gpu=name,memory.total,memory.free,driver_version --format=csv
}
```

`AdapterRAM`은 큰 VRAM을 정확히 나타내지 못할 수 있습니다. NVIDIA는 `nvidia-smi`의 GPU별 용량과 앱의 감지 결과를 우선합니다. 여러 GPU의 메모리를 합산하지 마세요.

현재 PC의 GPU, 남은 VRAM, 인터넷과 사설망 연결 상태를 직접 확인하세요. **가장 적합한 조합 하나를 이유와 함께 추천하고 사용자 확인을 받은 뒤 진행하세요.** GPU와 VRAM에 여유가 있으면 인터넷 왕복 지연과 번역료가 없는 로컬 서버를 우선 추천합니다. 사설망 연결을 허용한 별도 PC 서버는 같은 Wi-Fi의 Android 폰과도 연동할 수 있습니다. 로컬 실행이 버겁고 인터넷이 안정적이면 외부 API를 권하세요.

| GPU와 VRAM | 로컬 원클릭 설치 추천 | 외관과 동작 → OCR 모델 |
| --- | --- | --- |
| NVIDIA RTX 12 GB 이상 | PLaMo-3 8B + Fast(CUDA), 여유가 있으면 0.8B 드래프트 추가 | GPU · v6 Medium |
| NVIDIA 8 GB급 | PLaMo-3 2B, Fast 지원 시 사용 | GPU · v6 Medium 또는 Hybrid 5S |
| 4~6 GB 또는 Fast 미지원 외장 GPU (AMD·Intel 등) | Vulkan 지원 시 llama.cpp + 2B 또는 0.8B, 버거우면 PFN 공식 PLaMo API 등 | 자동 또는 Hybrid 5S |
| 내장 GPU만 사용 (전용 VRAM 3 GB 미만) | 로컬 PLaMo-3 0.8B는 자동으로 **CPU 모드**로 실행 | **자동** 선택 시 **ONNX (CPU) + Hybrid 5S** 적용 |

### 2. 새 폴더 설치

**반드시 사용자에게 설치 경로를 먼저 물어보세요.** 사용자가 경로를 지정하면 아래 `$dest`를 해당 절대 경로로 바꿉니다. “아무 데나”, “알아서 해 줘”처럼 위치를 맡기면 Windows의 기본 **다운로드** 폴더 아래에 `MadodraOverlay`를 새로 만드세요. 다운로드 폴더가 이동된 경우에는 탐색기에 표시되는 실제 위치에 맞게 `$dest`를 바꾸세요.

게임·시스템·저장소 폴더 밖에 쓰기 가능한 새 경로만 사용하세요. Fast 실행을 위해 경로에 `%`가 없어야 합니다. 기본 경로라도 이미 존재하면 덮어쓰지 말고 다른 새 경로를 확인하세요.

```powershell
if ($target -cne 'windows') { throw 'Verify the Windows ZIP first' }
$dest = Join-Path $env:USERPROFILE 'Downloads\MadodraOverlay'
if ($dest.Contains('%') -or (Test-Path -LiteralPath $dest)) { throw 'Choose a new path' }
if (Get-Process -Name MadodraOverlay -ErrorAction SilentlyContinue) { throw 'Overlay already running' }
Assert-MadodraArtifact
New-Item -ItemType Directory -Path $dest | Out-Null
Expand-Archive -LiteralPath $artifact -DestinationPath $dest
$exe = Join-Path $dest 'MadodraOverlay.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Overlay executable missing' }
Start-Process -FilePath $exe -WorkingDirectory $dest
```

### 3. 첫 화면에서 번역 설정

**로컬 번역**은 **제어 및 설정 → 로컬 원클릭 설치...**로 마법사를 엽니다. GPU와 드라이버 감지 결과에 맞춰 모델과 런타임을 고릅니다. 사용자가 공식 배포처와 라이선스를 확인하고 동의하면 **설치 및 적용**을 누릅니다. 다운로드가 끝나면 **서버 시작**을 누르세요.

기본 주소는 `http://127.0.0.1:18082`입니다. 이미 포트를 사용하는 프로그램이 있으면 임의로 중지하거나 포트를 바꾸지 마세요. 앱에서 시작한 서버가 준비되면 아래 검사를 실행하세요.

```powershell
$health = Invoke-RestMethod -Uri 'http://127.0.0.1:18082/health' -NoProxy -TimeoutSec 5
if ($health.status -ne 'ok') { throw 'Local server not ready' }
```

**외부 번역**은 모델 다운로드와 로컬 포트 검사를 생략합니다. **외부 API / 서버...**에서 [서비스별 입력 방법](development.md#external-api)을 따라 **연결 테스트 → 저장 및 적용**을 선택합니다. 외부 API에는 문장과 필요한 문맥이 전송되며 테스트에도 비용이 들 수 있습니다.

새로 설치하면 **빠른 제어**의 **스토리 자동 번역**, **좌상단 에피소드 제목 포함**, **자동 UI 스캔**이 모두 기본으로 켜집니다. 기존 설치에서는 사용자가 저장한 설정을 유지하세요.

사용자가 일본어 게임을 창 모드로 열면 단축키를 누르지 않고 스토리 대사와 메뉴·전투가 자동 번역되는지 확인하세요. **Alt+S**는 스토리 자동 번역, **Alt+A**는 자동 UI 스캔을 켜거나 끕니다. 이미 켜진 상태에서 누르면 해당 기능이 꺼집니다. **Alt+T**는 한 화면 스캔, **Alt+H**는 숨김, **Alt+R**은 영역 조정, **Esc**는 취소입니다.

## Android 설치

**베타 (불안정) / Beta (Unstable)** 버전입니다. [모바일 안내](../android/README.md)를 함께 제공하세요. 공통 검증을 `$target = 'android'`로 완료한 뒤 진행합니다.

### 1. 연결과 기기 확인

USB 디버깅을 허용한 PC에서만 ADB를 사용합니다. ADB가 없거나 미연결이면 2단계의 수동 설치로 이동하세요. `unauthorized`라면 사용자가 기기에서 승인해야 합니다. 기기가 여러 대면 사용자가 지정한 한 대만 선택합니다. 일련번호는 보고서에 남기지 마세요.

```powershell
adb devices
```

대상 상태가 `device`이면 해당 일련번호를 로컬에서 입력합니다. 단일 기기의 `adb shell getprop ro.build.version.sdk`와 같은 조회에 대상 지정 옵션을 추가합니다.

```powershell
$serial = Read-Host 'Target device serial'
if (!$serial -or (adb -s $serial get-state) -ne 'device') { throw 'Device not ready' }
$sdk = [int](adb -s $serial shell getprop ro.build.version.sdk)
$abis = adb -s $serial shell getprop ro.product.cpu.abilist
if ($sdk -lt 31 -or !$abis -or $abis -notmatch '(^|,)(arm64-v8a|x86_64)(,|$)') { throw 'Unsupported Android or ABI' }
adb -s $serial shell getprop ro.soc.manufacturer
adb -s $serial shell getprop ro.soc.model
adb -s $serial shell getprop ro.hardware.chipname
adb -s $serial shell getprop ro.hardware
adb -s $serial shell getprop ro.board.platform
```

### 2. 데이터 보존 설치

**ADB 연결 시** 검증한 APK를 `adb install -r <apk>`로 설치합니다. 서명 불일치, 버전 하락, 공간 부족 등으로 실패하면 원인을 보고하고 중단하세요. 기존 앱을 삭제해 해결하지 마세요.

```powershell
if ($target -cne 'android') { throw 'Verify the Android APK first' }
Assert-MadodraArtifact
adb -s $serial install -r $artifact
if ($LASTEXITCODE -ne 0) { throw 'APK installation failed' }
adb -s $serial shell am start -n dev.miltkozi.madodra/.MainActivity
if ($LASTEXITCODE -ne 0) { throw 'Check app launch on the phone' }
```

**ADB 미연결 시** Android 12 이상과 지원 ABI(arm64-v8a 또는 x86_64)를 확인하고 검증한 APK를 USB 파일 전송 등으로 해당 폰의 다운로드 폴더에 복사합니다. 사용자가 파일을 열고 필요한 경우 해당 파일 앱에만 설치 권한을 잠시 허용합니다. 설치 또는 업데이트를 직접 승인한 후 임시 권한은 원래대로 돌립니다. 폰에 연결할 수 없다면 검증한 파일을 사용자에게 안내하고 설치 상태는 미확인으로 남깁니다.

### 3. 메인 화면 1·2단계와 문자 인식

**1단계 · 권한 허용**에서 사용자가 **다른 앱 위에 표시 허용**을 선택하도록 안내합니다. 이 권한은 필수입니다. Android 13 이상에서는 알림을 권장합니다. 알림만 거부하면 버튼이 남지만 번역을 시작할 수 있습니다.

**2단계 · 번역 방식**에서 아래 방법 중 하나를 고릅니다. 기존 설정은 **번역 설정 변경**으로 엽니다.

> 온디바이스 번역은 v9.0.1 이후 개발 버전에 추가됐습니다. **v9.0.1 APK**라면 **2단계 · 번역 서버**에서 외부 API 또는 PC 서버를 안내하세요. 기존 설정은 **서버 설정 변경**으로 엽니다.

- **온디바이스 PLaMo-3 0.8B (오프라인)** — ARM64 폰 단독 사용 시 가장 먼저 추천합니다. 서버 주소나 API 키가 필요 없습니다.
  1. 여유 공간을 약 650 MB 확보하고 **모델 다운로드 (522 MB)**를 누릅니다. 공식 `Q4_0` 모델 다운로드와 무결성 검사가 끝날 때까지 기다리세요.
  2. **자동 (NPU 우선)** 또는 **CPU**를 선택하고 **저장**을 누릅니다. 자동 모드는 지원하는 Snapdragon 기기에서 Hexagon NPU로 가속합니다. 가속을 지원하지 않거나 추론에 실패하면 ARM64 CPU로 자동 전환합니다.
- **외부 API** — PFN PLaMo API, OpenAI 호환 API, DeepL, Azure AI Translator, Google Cloud Translation 중 사용자가 선택한 서비스에 연결합니다. OpenAI 호환은 주소와 모델, DeepL은 요금제, Azure는 필요한 리전을 확인합니다. 키는 사용자가 앱에서 직접 입력합니다. 저장 키를 읽지 못하면 새 키 입력 또는 **저장 키 삭제**를 안내합니다. **저장 및 연결 테스트**를 누르세요. PFN과 Azure 테스트는 짧은 문장을 실제로 번역합니다.
- **같은 Wi-Fi의 PC 서버** — PC에서 `Get-NetIPConfiguration`으로 활성 네트워크의 사설 IPv4를 확인합니다. 폰에서 **원격 PLaMo-3 서버**를 선택하고 예시 `http://192.168.1.50:18082`의 IP를 실제 PC 주소로 바꾼 뒤 **저장 및 연결 테스트**를 누릅니다. 폰의 `127.0.0.1`은 폰 자체입니다.

**PC 서버 연결 시 주의사항** — Windows 오버레이가 시작한 서버는 `127.0.0.1` 전용이므로 방화벽 설정만으로는 폰에서 연결할 수 없습니다. 별도로 사설 IP에서 연결을 받는 PLaMo-3 호환 서버가 있어야 합니다. PC에서 `Get-NetTCPConnection -LocalPort 18082 -State Listen`으로 확인하세요. 방화벽 변경이 필요하면 사용자 승인 후 개인 네트워크에서 해당 폰 IP와 TCP 18082로만 허용 범위를 제한합니다. 방화벽 전체 해제, 공유기 포트 포워딩, 인터넷 공개는 하지 마세요. HTTP는 평문입니다. 키나 민감한 내용에는 HTTPS를 쓰세요.

문자 인식은 처음 설치하면 **자동 추천**입니다. 스냅드래곤에서 QNN을 지원하면 **v6 Small + NPU**로 시작하고, NPU 초기화 또는 검출에 실패하면 **Hybrid 5S + CPU**로 자동 전환합니다. 그 외 기기는 **Hybrid 5S + CPU**로 시작합니다. ONNX가 시작되지 않으면 현재 공유에 한해 ML Kit 일본어 OCR을 사용합니다.

기존 수동 설정은 유지하세요. 사용자가 자동 추천을 원하면 **고급 설정 → 자동 추천으로 복원 → 고급 설정 저장**을 선택합니다. **고급 설정 → 기기 진단 및 연결 테스트 → OCR 속도 검사 · 일본어 예문**에서 현재 조합을 확인하세요.

### 4. 메인 화면 3단계와 게임 내 모드

**3단계 · 게임 번역 시작**에서 **▶ 번역 시작하기**를 누르고 사용자가 직접 공유 범위를 선택하도록 하세요.

- **Android 14(API 34) 이상** — 단일 앱 공유 지원 시(14 QPR2 이상 등) 게임 하나만 선택합니다. **고급 설정 → 실시간 원본 치환**은 기본으로 켜져 있습니다. 오버레이 제외 검사 통과 후 **자동**에서 스토리·UI·전투가 번역됩니다.
- **Android 12~13(API 31~33)** 또는 단일 앱 공유 미지원·전체 화면 공유·검사 실패 — **하이브리드**로 스토리 자동 자막과 수동 **UI 스캔**을 사용합니다. 민감한 화면을 열기 전에 앱에서 **■ 번역 중지**를 누르세요.

## 설치 후 점검

- [ ] 대상 태그·파일명·크기·SHA-256 일치를 확인했습니다.
- [ ] 앱의 첫 화면 또는 기존 설치의 버전을 확인했습니다. 설정과 캐시, 기존 앱 데이터가 보존됐습니다.
- [ ] Windows 로컬은 서버 상태와 18082 응답을, 외부 API는 연결 테스트를 확인했습니다.
- [ ] Android는 **고급 설정 → 기기 진단 및 연결 테스트**에서 일본어 OCR을 확인했습니다. 필요하면 단일 앱 오버레이 제외 검사를 실행했습니다.
- [ ] Android 온디바이스 번역은 **기기 진단 → 온디바이스 속도 검사**에서 실제 가속기(Hexagon NPU 또는 ARM64 CPU)와 일본어 예문의 한국어 번역 결과를 확인했습니다.
- [ ] Android 외부 API 또는 PC 서버는 **저장 및 연결 테스트**에서 연결 성공을 확인했습니다.
- [ ] 사용자가 게임의 일본어 메뉴 한 곳과 스토리 한 줄에서 한국어 표시를 확인했습니다.
- [ ] 문제가 있으면 Windows **로그 폴더 열기**에서 `overlay.log`와 필요 시 `server.log`를 로컬로 확인했습니다. 민감한 경로·문장·키가 포함될 수 있으니 원본을 공유하지 마세요.

플랫폼별로 해당하는 항목만 확인합니다. 결과 보고에는 설치 버전, 검증 결과, 선택한 모델·번역 방식, 실제로 확인한 동작과 사용자 승인이 남은 단계만 적으세요. 실행하지 못한 검사는 미확인으로 표시합니다.
