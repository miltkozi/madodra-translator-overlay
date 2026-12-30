# Madodra Overlay

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)
[![Android](https://img.shields.io/badge/Android-12%2B%20Beta%20(Unstable)-f59e0b.svg)](https://github.com/miltkozi/madodra-translator-overlay/blob/v8.3.0/android/README.md)
[![Release](https://img.shields.io/badge/Release-v8.3.0-2ea44f.svg)](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support-FFDD00?logo=buy-me-a-coffee&logoColor=black)](https://buymeacoffee.com/miltkozir)

마기아 엑세드라의 일본어 대사와 메뉴를 한국어로 표시하는 Windows x64 및 Android 앱입니다. Windows 10 버전 2004 이상에서는 기본 OCR 엔진으로 PP-OCR을 사용합니다. Windows OCR을 사용하려면 일본어 OCR 언어 팩을 설치하세요.

**비공식 팬 프로젝트**입니다. 게임 제작사·배급사와 제휴 관계가 없습니다. 자체 소스 코드는 [MIT 라이선스](LICENSE)로 제공합니다. 모델, 런타임, OCR 구성 요소에는 [각 배포처의 라이선스](THIRD_PARTY_LICENSES.md)가 적용됩니다. 앱은 무료이며 외부 API 사용료는 각 서비스의 요금제에 따릅니다. 상단 후원 링크는 오픈소스 개발에 대한 순수 자발적 응원 용도입니다.

> **화면 캡처 방식과 게임 이용 정책**
> 앱은 Windows 데스크톱에 표시된 픽셀을 읽어 OCR을 실행하고, 별도의 투명한 최상위 창에 번역을 표시합니다. 게임 파일을 바꾸거나 게임 프로세스의 메모리를 읽고 쓰지 않습니다. 빌드 검증에서는 실행 파일의 일반·지연 임포트를 검사해 메모리 접근, 코드 주입, 후킹 관련 금지 API가 0건인지 확인합니다. `dumpbin /imports build\MadodraOverlay.exe`로도 임포트 목록을 볼 수 있습니다.
>
> 게임 운영 정책의 해석과 제재 여부는 게임사와 배급사가 결정합니다. 사용 전에 최신 이용 약관과 운영 정책을 확인하세요.

## 미리보기

| 스토리 번역 | 전투 커맨드 |
| --- | --- |
| ![스토리 번역](docs/screenshots/01_story.jpg) | ![전투 커맨드](docs/screenshots/02_battle_command.jpg) |

| 전투 스킬 배너 | 파티 편성 |
| --- | --- |
| ![전투 스킬 배너](docs/screenshots/03_battle_skill.jpg) | ![파티 편성](docs/screenshots/04_party_formation.jpg) |

<details>
<summary>캐릭터 프로필·메뉴 미리보기 더 보기</summary>

![캐릭터 프로필](docs/screenshots/05_character_profile.jpg)

</details>

## Android 베타 (불안정) / Beta (Unstable)

> 기기와 Android 버전, 게임 최적화 설정, 발열 상태에 따라 번역이 늦어지거나 글자 인식과 오버레이 위치에 오차가 생길 수 있습니다.

[GitHub Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)에서 **`MadodraOverlay-v8.3.0-android.apk`**를 설치하세요. 다른 앱 위에 표시를 허용하고 번역 서비스를 선택한 뒤 화면 공유를 시작합니다. 일본어 글자는 기기에서 인식하고 번역할 문장과 관련 용어·문맥은 선택한 서버로 보냅니다.

기본 OCR은 **ONNX v6 Small**(`v6_small`)입니다. 더 빠른 검출을 원하면 경량 검출기를 쓰는 **Hybrid 5S**를 선택하세요. 두 모델은 인식기와 일본어 사전을 공유합니다. **ML Kit 일본어 OCR**도 직접 선택할 수 있으며, ONNX 초기화에 실패하면 현재 화면 공유에 한해 ML Kit으로 자동 전환합니다.

두 ONNX 모델의 검출 가속기는 **CPU / NPU / GPU** 중에서 선택합니다. 기본값은 **CPU**입니다. 지원되는 Snapdragon 기기에서는 Qualcomm QNN으로 NPU 또는 GPU를 사용할 수 있습니다. 가속을 사용할 수 없거나 오류가 발생하면 CPU로 자동 전환합니다. **기기 진단 및 연결 테스트 → OCR 속도 검사**에서 현재 선택한 조합을 확인하세요.

- **Android 12 이상(API 31+) · 하이브리드** — 스토리 대사는 자동 자막으로 읽고 메뉴와 전투 화면은 **UI 스캔**을 눌러 번역합니다.
- **Android 14 QPR2 이상 · 실시간 자동 모드** — **실시간 원본 치환**을 켜고 게임 한 개만 공유하세요. 오버레이 제외 검사에 통과하면 대사와 UI를 장면에 맞춰 자동으로 번역합니다. 전체 화면 공유 또는 검사 실패 시 하이브리드로 동작합니다.
- **GitHub 원클릭 업데이트** — **업데이트 확인** 후 **업데이트 다운로드 및 설치**를 누르세요. 앱이 APK의 크기와 SHA-256, 앱 ID, 버전을 확인하면 Android 설치 화면에서 승인합니다.

권한 설정과 번역 서버 연결 방법은 [Android 사용 안내](https://github.com/miltkozi/madodra-translator-overlay/blob/v8.3.0/android/README.md)를 참고하세요.

## Windows 시스템 요구 사양 (추정)

### 외부 번역 API / 원격 서버

게임과 OCR은 이 PC에서 실행하고 번역은 [외부 API / 서버](#외부-api--서버)에 맡깁니다. 게임을 원활하게 실행할 수 있다면 전용 VRAM 4 GB급 외장 GPU나 Radeon 780M급 고성능 내장 GPU에서도 사용할 수 있습니다.

| 항목 | 예상 사양 |
| --- | --- |
| 로컬 번역 모델 VRAM | **0 GB** |
| 네트워크와 계정 | PFN PLaMo API, Azure 번역(F0), Google Cloud Translation(v2 Basic), DeepL API, OpenAI 호환(OpenRouter 등)은 인터넷 연결과 해당 서비스의 API 키가 필요합니다. 원격 PLaMo-3는 다른 PC의 `llama.cpp` 등 호환 서버에 연결합니다. |
| 게임 외 추가 OCR 메모리 | DirectML OCR 약 0.2~0.3 GB(경량 모델 기준), Windows OCR은 전용 VRAM 0 GB |
| 시스템 RAM | 8~16 GB |
| 앱 저장 공간 | 약 0.3~0.4 GB. 수 GB의 번역 모델을 내려받을 필요가 없습니다. |

### 로컬 번역 서버

아래 표는 **로컬 번역 서버**와 OCR, 게임을 함께 실행할 때의 권장 사양입니다. 수치는 자체 측정 VRAM과 속도를 바탕으로 한 **추정치**이며, 게임 해상도(1080p/4K)와 그래픽 옵션·드라이버에 따라 달라질 수 있습니다.

| 항목 | 최소 사양 (추정 · `0.8B`) | 권장 사양 (추정 · `2B`) | 최고 품질 권장 (추정 · `8B + 0.8B`) |
| --- | --- | --- | --- |
| **OS** | Windows 10 (2004 이상) / Windows 11 64-bit | Windows 10 / 11 64-bit | Windows 10 / 11 64-bit |
| **GPU** | NVIDIA GTX 16 시리즈 / RTX 2060 이상 (`sm_75`+) 또는 Vulkan 지원 AMD/Intel GPU | NVIDIA RTX 3060 / 4060 / 3060 Ti 이상 (`sm_86`+) 또는 동급 AMD RX 6600 / 7600 이상 | NVIDIA RTX 3060 12GB / 4070 / 5070 이상 (`sm_86`+) |
| **전용 VRAM** | **4~6 GB** 이상 *(4 GB급은 1080p + 게임 옵션 하향 권장)* | **8~10 GB** 이상 | **12~16 GB** 이상 |
| **시스템 RAM** | 16 GB 이상 | 16~32 GB | 32 GB 권장 |
| **저장 공간** | 약 1.5 GB *(앱 + `0.8B` 모델 + 런타임)* | 약 3 GB *(앱 + `2B` 모델 + 런타임)* | 약 7 GB *(앱 + `8B`·`0.8B` 모델 + 런타임)* |
| **예상 엔진 VRAM (4K 4슬롯)** | 약 0.9 GB (`0.8B`) + OCR | 약 2.4~3.0 GB (`2B` / `2B K=5`) + OCR | 약 6.3~6.9 GB (`8B` / `8B K=7`) + OCR (~0.8 GB) |

- **GPU 드라이버**: NVIDIA Fast 엔진은 CUDA 13.0 이상을 지원하는 최신 드라이버가 필요합니다. 미지원 GPU(AMD·Intel·GTX 10 시리즈 이하)는 원클릭 설치에서 `llama.cpp` Vulkan 백엔드를 자동으로 안내합니다.
- **권장 조합**: 일반적인 게이밍 PC(VRAM 8 GB급)에서는 속도와 번역 품질 균형이 좋은 **`2B` 모델 + GPU OCR (`5S`)** 조합을, VRAM 12 GB 이상에서는 **`8B` (+ `0.8B` 추측 디코딩) + GPU OCR (`v6M`)** 조합을 추천합니다.

## 모델·런타임 원클릭 설치

GitHub Releases에서 `MadodraOverlay-v8.3.0-win64.zip`을 받아 쓰기 가능한 폴더에 **전체 압축을 풀고** `MadodraOverlay.exe`를 실행하세요. Fast는 경로에 `%`가 있으면 시작하지 않습니다. 배포본에는 OCR 모델, 용어집, Fast 엔진과 전용 Python이 포함됩니다. 시스템 Python이나 pip는 필요 없습니다.

| 제어 및 설정 화면 | 모델·런타임 원클릭 설치 화면 |
| --- | --- |
| ![제어 및 설정](docs/screenshots/06_settings.png) | ![모델·런타임 원클릭 설치](docs/screenshots/07_setup.png) |

> **CUDA Toolkit을 따로 설치할 필요는 없습니다.** NVIDIA 그래픽 드라이버만 CUDA 13.0 이상을 지원하는 최신 버전으로 유지해 두시면, 원클릭 설치 창의 **`CUDA 13 런타임 DLL 설치 (미설치 시)`** 체크박스 한 번으로 필요한 DLL 3종(`cudart64_13.dll`, `cublas64_13.dll`, `cublasLt64_13.dll`)만 공식 배포처에서 자동 설치됩니다. 이미 PC에 설치되어 있으면 자동으로 체크 해제(0 MB)됩니다.

앱은 VC++ 런타임을 정적으로 링크합니다(/MT). GPU OCR에 필요한 x64 `msvcp140.dll`, `msvcp140_1.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`은 `ocr_gpu/`에, Python용 VCRUNTIME 두 파일은 전용 Python 폴더에 들어 있습니다. 별도 VC++ 설치는 필요 없습니다. OCR DLL이 누락되면 압축을 다시 풀거나 [Microsoft VC++ 재배포 가능 패키지(x64)](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist)를 확인하세요.

외부 API를 사용하거나 번역 서버가 이미 있다면 로컬 모델 설치를 건너뛰세요. 설치 창은 설정에서 직접 열 때만 표시됩니다.

1. **제어 및 설정**에서 **`로컬 원클릭 설치...`**를 누르세요. 감지된 GPU, 전용 VRAM, CUDA 지원 여부와 권장 서버(`PLaMo-3 Fast (CUDA)` 또는 `llama.cpp (Vulkan)`)가 자동 표시됩니다.
2. 번역 모델을 고르세요. 전용 VRAM이 10 GiB 이상이면 **8B**, 6 GiB 이상 10 GiB 미만이면 **2B**, 6 GiB 미만이면 **0.8B**를 권장합니다. 모델 파일은 각각 약 5.28 GB, 1.81 GB, 0.57 GB입니다. Fast에서 8B를 쓰고 VRAM이 12 GiB 이상이면 추측 디코딩용 **`0.8B 드래프트 함께 설치`**를 선택해 번역 속도를 크게 높일 수 있습니다.
3. NVIDIA GPU인데 CUDA DLL이 미설치 상태라면 **`CUDA 13 런타임 DLL 설치 (미설치 시)`**가 자동으로 체크됩니다. (AMD/Intel·구형 GPU는 `llama.cpp (Vulkan)` 서버 설치가 자동 체크됩니다.)
4. **공식 Hugging Face**와 **PLaMo Community License**를 확인하고([런타임의 별도 약관](THIRD_PARTY_LICENSES.md) 포함) **`공식 배포처 다운로드 및 라이선스 확인 동의`**를 체크한 뒤 **`설치 및 적용`**을 누르세요. 모델이나 설치 옵션을 바꾸면 동의가 초기화됩니다.
5. 설치가 끝나면 설정 창 상단의 **`서버 시작`**을 누르세요. *(다음 실행부터 자동으로 켜려면 `앱 실행 시 서버 자동 시작` 토글을 켜 두세요.)* 관리 서버가 실행 중이면 상단에 현재 서버가 표시되며, 다른 서버로 바꾼 경우 서버를 중지했다가 다시 시작하세요. 외부에서 시작한 서버의 종료와 재시작은 직접 관리하세요.

| GPU와 드라이버 | 권장 서버 | 설치 범위 |
| --- | --- | --- |
| NVIDIA `sm_75`, `sm_86`, `sm_89`, `sm_120` 이상(major ≥ 12), CUDA 드라이버 API 13.0 이상 | `plamo3-fast` (CUDA) | 지원 GPU가 여러 개면 전용 VRAM이 가장 큰 GPU를 선택해 실행기에 전달합니다. CUDA 13 DLL 세 개가 모두 있으면 런타임 다운로드는 0 MB입니다. |
| AMD, Intel, 그 외 NVIDIA(`sm_80` A100, `sm_90` H100 등) 또는 CUDA 13을 지원하지 않는 드라이버 | `llama.cpp` (Vulkan) | Vulkan 지원 드라이버가 필요합니다. 로컬 서버가 없으면 Windows x64 서버와 필요한 DLL을 설치합니다. |

설치 창은 CUDA 연산 능력 major 12 이상을 Fast 후보로 표시합니다. 현재 엔진의 major 12 이후 세대 호환성은 확인되지 않았습니다. 실행되지 않으면 Vulkan을 선택하세요. Fast 실행기를 직접 실행할 때도 `--device`를 생략하면 CUDA에 보이는 지원 GPU 중 메모리가 가장 큰 장치를 사용합니다.

원클릭 설치를 적용하면 Fast는 배포본의 `runtime/plamo3-fast/plamo3-madoka.cmd`로 8B, 2B, 0.8B 주 모델을 실행할 수 있습니다. 앱은 `runtime/plamo3-fast/`, `plamo3-fast/` 순으로 각 폴더의 `blackwell/` 또는 `multi-arch/` 하위 폴더를 먼저 확인하고 상위 폴더의 실행기를 찾습니다. 기존 외부 Blackwell 실행기는 **8B 주 모델 전용**입니다. CUDA DLL 설치에는 GPU 드라이버가 포함되지 않습니다.

모델은 `models/`에, CUDA DLL은 `runtime/cuda13/bin/x64/`에, Vulkan 서버는 `runtime/llama-vulkan/`에 저장됩니다. 기존 모델의 SHA-256이 공식 정보와 같으면 다시 받지 않습니다. 진행 중인 다운로드를 취소하거나 검증에 실패하면 해당 `.part` 파일을 삭제합니다. 갑자기 종료돼 임시 파일이 남아도 같은 파일을 다시 받을 수 있습니다. 이미 검증을 마친 파일은 남을 수 있습니다. 설치가 성공하면 선택한 서버와 모델을 `config.json`에 저장하며 설치 중에는 번역 캐시를 초기화하지 않습니다.

**런타임 복구**가 필요하면 서버를 중지하고 설치 창을 다시 여세요. 앱이 Vulkan 서버 파일 24개 또는 CUDA DLL 3개 중 누락되거나 형식이 잘못된 파일을 발견하면 설치 항목을 미리 선택합니다. 감지를 통과했지만 실행에 문제가 있다면 **복구 설치**를 직접 선택하세요. 기존 런타임을 그대로 사용할 때도 설정을 저장하기 직전에 필요한 파일을 다시 검사합니다.

복구 설치 도중 취소하거나 교체에 실패하면 이미 바꾼 파일을 이전 상태로 되돌립니다. 사용 중인 파일 때문에 원상 복구도 실패하면 설치 창에 백업 폴더 경로가 표시됩니다. 경로를 복사하고 서버를 종료한 뒤 백업 파일을 확인하세요. 이 경우 새 서버 설정은 저장하지 않습니다.

Fast가 사용하는 CUDA 검색 위치는 앱의 로컬 런타임, 실제 엔진 DLL 폴더, `CUDA_PATH` 및 표준 NVIDIA CUDA Toolkit 설치 폴더의 `bin/x64`와 `bin`입니다. 일반 `PATH`에만 있는 DLL은 설치된 것으로 처리하지 않습니다.

## 처음 실행하기

1. 게임에서 일본어를 선택하고 창 모드 또는 테두리 없는 전체 화면으로 실행하세요.
2. **MadodraOverlay.exe**를 실행하세요. 로컬 서버에서 **앱 실행 시 서버 자동 시작**을 켠 경우에만 설정 창을 열지 않고 트레이에서 시작합니다. 외부 번역 모드에서는 로컬 서버 자동 시작 설정과 관계없이 **제어 및 설정**이 열립니다. 실행 중에는 바로가기를 다시 실행하거나 화면 왼쪽 위 별이나 트레이 아이콘을 클릭해 설정 창을 열 수 있습니다.
3. 로컬 서버 상태가 ‘중지됨’이면 **서버 시작**을 누르세요. 다음에도 자동으로 시작하려면 **앱 실행 시 서버 자동 시작**을 켜세요.
4. 설정 창을 닫고 게임으로 돌아가세요. 스토리와 에피소드 제목은 기본으로 켜져 있습니다. 처음에는 메뉴를 열고 **Alt+T**로 번역해 보세요.

창 오른쪽 위 **×**를 눌러도 트레이에서 계속 작동합니다. 왼쪽 위 별(`✦`)을 펼쳐 **캡처**를 누르면(또는 트레이 메뉴의 **오버레이 포함 캡처**) 캡처 제외(`WDA`)를 끄지 않고도 현재 번역 오버레이가 합성된 PNG 스크린샷이 `screenshots/` 폴더에 저장됩니다. 앱을 끝내려면 설정 또는 트레이 메뉴의 **완전 종료**를 사용하세요.

## 자동 업데이트 알림 및 원클릭 업데이트

앱을 실행하면 백그라운드에서 [GitHub Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)의 최신 정식 버전을 한 번 확인합니다. 오프라인에서는 알림 없이 넘어갑니다. 새 버전이 있으면 설정 창 하단과 트레이 메뉴에 버전 번호가 표시됩니다.

**업데이트 확인 → 지금 업데이트**를 선택하세요. 새 버전 알림이 보이면 버전 번호를 눌러도 같은 창이 열립니다. 아래 버전과 변경 사항은 예시입니다.

![업데이트 창에서 현재 버전과 최신 버전, 변경 사항을 확인하고 지금 업데이트를 선택하는 예시](docs/screenshots/08_update.png)

앱이 공식 GitHub 릴리스 ZIP을 내려받고 `SHA256SUMS.txt`에 기록된 SHA-256 값과 일치하는지 확인합니다. 검증을 통과하면 앱이 관리하는 서버를 종료하고 파일을 교체한 뒤 자동으로 다시 시작합니다. 새 버전이 시작되지 않으면 이전 버전으로 자동 복구합니다.

**업데이트 후에도 다음 항목은 유지됩니다.**

- 설정과 번역 캐시(`config.json`, `cache.json`), 스크린샷(`screenshots/`), 로그(`logs/`)
- 번역 모델(`models/`), CUDA 런타임(`runtime/cuda13/`), Vulkan 서버(`runtime/llama-vulkan/`)
- 두 기본 용어집에 직접 추가한 원문과 번역, 해당 항목의 분류. 같은 원문의 번역이 다르면 새 공식 번역을 적용하고 이전 번역은 각 용어집 옆의 `madoka_exedra.conflicts.txt`에 백업합니다.

## 문제 신고용 로그

문제를 재현한 뒤 설정 창 아래쪽이나 트레이 메뉴에서 **로그 폴더 열기**를 누르세요. 문제가 발생한 시각과 함께 실행 파일 옆 `logs` 폴더의 `overlay.log`를 첨부하세요. 이전 기록은 `overlay.prev.log`에 남습니다. 각 파일은 최대 1 MiB이며 원문과 번역문은 기록하지 않습니다.

앱에서 시작한 번역 서버에 문제가 있으면 `server.log`도 확인하세요. 서버를 다시 시작하면 직전 기록은 `server.prev.log`로 이동합니다. 서버 출력에는 파일 경로나 입력 내용이 포함될 수 있으니 공유 전에 민감한 부분을 지우세요.

## 단축키

| 단축키 | 기능 |
|---|---|
| Alt+S | 스토리 자동 번역 전환 |
| Alt+T | 전체 화면을 한 번 번역하거나 스캔 취소 |
| Alt+A | 자동 UI 스캔 전환. 기본은 꺼짐 |
| Alt+R | 화자·대사·선택지 영역 조정. Tab 또는 겹친 곳을 클릭해 대상을 선택하고 모서리로 크기를 바꾸고 Enter 또는 Alt+R로 저장 |
| Esc | 영역 조정 취소 또는 표시 중인 UI 번역 닫기 |
| Alt+H | 오버레이 숨기기·표시 |
| Alt+O | 스토리 일본어 원문 함께 표시 |
| Alt+G | 용어집 빠른 추가 |

## 번역과 설정

- **외관과 동작 → OCR 엔진**에서 − / +로 GPU 자동, 장치별 GPU, Windows OCR (CPU)를 선택합니다. 자동은 보조 외장 GPU를 우선하며 장치가 하나면 해당 GPU를 씁니다. 첫 준비에는 수 초가 걸립니다. 설정은 즉시 저장되고 엔진은 백그라운드에서 교체됩니다. `ocr_gpu`의 DLL이나 모델이 없거나 초기화가 실패하면 Windows OCR로 전환합니다.
- **외관과 동작 → OCR 모델**에서 − / +로 자동, v6 Medium, Hybrid 5S, v6 Small, v5 Mobile을 선택합니다. `config.json`의 `ocr_model` 값은 각각 `auto`, `v6m`, `5s`, `v6s`, `v5`입니다. 기존 설정에 이 항목이 없으면 자동입니다.
- 자동은 전용 메모리가 8,192 MiB 이상인 GPU에서 v6M, 그보다 작은 GPU에서 5S, ONNX CPU에서 v5를 사용합니다. 모델 파일이 없거나 초기화에 실패하면 같은 장치에서 v5를 시도하고, 이마저 실패하면 Windows OCR로 전환합니다. Windows OCR에는 별도 모델 선택이 적용되지 않습니다. 모델 이름 옆의 표시는 현재 실행 중인 모델입니다.
- `config.json`의 `ocr_backend`에는 `auto`, `winrt`, `gpu:NVIDIA GeForce RTX 3060`, `gpu#1`처럼 실제 이름이나 DXGI 인덱스를 지정할 수 있습니다. ONNX CPU 실행은 `cpu`로 지정합니다. 다른 PC로 옮길 때 실행 파일과 함께 `ocr_gpu` 폴더 전체를 복사하세요.
- **대사 갱신** 시 첫 글자나 화자 이름이 교체되면 다음 화면 확인 시점에 이전 자막을 지웁니다. 같은 대사가 이어지면 번역을 유지합니다. 비어 있는지 불확실하면 70ms 후 다시 확인합니다. 게임에 포커스가 있으면 기본 확인 간격은 25ms입니다. 기존 100ms 기본값도 같은 방식으로 처리하며 설정 파일을 덮어쓰지 않습니다.
- **스토리 표시**는 중앙 내레이션과 하단 키 안내를 지원합니다. 키 안내는 정해진 한국어 문구와 UI 캐시를 사용합니다. 화자 이름은 장식 안에 맞추며 대사 기본 글자 크기는 이전보다 13% 작습니다.
- **대사 입력 대기 시간**은 기본 210ms입니다. 줄바꿈 중 잠깐 멈춘 문장을 먼저 번역하지 않도록 마지막 글자 영역 변화부터 시간을 잽니다. 오른쪽 아래 진행 표시(✦)가 보이면 60ms 이상 안정된 시점에 바로 인식합니다. 기존 `config.json`의 값은 유지합니다. 이전 기본값 150ms를 사용 중이라면 앱을 종료하고 `"debounce_ms": 210`으로 변경한 뒤 다시 실행하세요.
- **흰색 화면 전환** 중에는 기존 번역을 숨기고 인식과 번역을 일시 중지합니다. 상하단을 제외한 표본 중 92% 이상이 밝기 242 이상일 때 적용합니다. 전투 상단 스킬명이 잠시 잘려도 같은 위치에서 이전 이름의 접두어나 짧은 일부만 인식되면 기존 전체 번역을 유지합니다.
- **이름 보정**은 용어집의 일본어 원문을 사용합니다. 화자와 짧은 UI 이름은 한 글자 차이의 후보가 하나일 때 보정합니다. 문장 안에서는 용어집에 있는 가나 이형 표기와 확인된 이름 오인식만 바꿉니다. 앱에서 용어를 추가하면 다음 인식부터 보정에 반영됩니다.
- **하단 키 안내**는 키와 마우스 그림을 남기고 일본어 문구만 번역합니다. 다른 창에서도 표시를 유지하더라도 게임이나 오버레이에 포커스가 있을 때만 Esc를 등록합니다.
- **OCR 장치 상태**는 설정 창과 트레이 메뉴에서 확인할 수 있습니다. 엔진을 빠르게 전환하면 마지막 선택 후 약 300ms 뒤 준비를 시작합니다. 일시적인 오류는 재시도하고, 장치 연결이 끊어지거나 같은 모드에서 오류가 세 번 연속 발생하면 Windows OCR로 전환합니다.

- **스토리**에서 대사나 화자 이름이 인식되면 왼쪽 위 에피소드 제목을 확인합니다. 제목은 영역 변화가 없으면 OCR을 생략합니다. 위아래에 깊은 검은 띠가 있는 동영상은 하단 자막만 인식합니다. 하단만 검은 시네마틱은 화자와 대사 위치를 화면 높이의 6.1%만큼 올립니다. 선택지 번역을 켜면 두 버튼이 있는 PC 확인창을 인식합니다. 위치가 다르면 Alt+R로 맞춰 주세요.
- **자동 UI 스캔**은 메뉴가 약 170ms, 지도 말풍선은 약 160ms 동안 안정되면 시작합니다. 일반적인 재스캔 간격은 900ms입니다. 가챠 배경 영상과 배너 전환을 구분하고, 파티 번호처럼 일부만 달라지면 새 번역이 준비될 때 바꿉니다. 메뉴나 명령 화면에서 표시 중인 항목의 절반 이상이 동시에 바뀌면 이전 번역을 먼저 지웁니다. 흰 전환 화면에서도 왼쪽 위 보상 알림은 읽습니다. **Alt+T**로 표시한 번역은 Esc 또는 Alt+T로 닫습니다.
- **전체 UI**는 GPU 모드에서 원본 프레임을 전달하고 동일한 인식 입력을 재사용합니다. Windows OCR은 4K 화면을 1080p로 줄인 뒤 작거나 흐린 글자를 원본에서 다시 확인합니다. 두 모드 모두 캐시에서 찾은 번역부터 표시합니다. 같은 문구는 한 번만 요청하고 서버 슬롯 수에 맞춰 최대 4개까지 동시에 처리합니다. 번역 요청은 건당 로컬 12초, 외부 18초로 제한합니다. 외부 서버 오류로 남은 요청을 중단해도 화면이 그대로라면 완료된 UI 번역을 캐시에 저장하고 수동 스캔에서도 계속 표시합니다. 화면이 바뀌거나 스캔을 취소하면 검증되지 않은 결과는 버립니다.
- **외관과 동작**에서 글꼴, 크기 80~150%, 배경 불투명도를 조절해 미리 볼 수 있습니다. 설정은 실행 파일 옆 `config.json`에 바로 저장됩니다. 기본값 복원은 표시 영역과 번역 동작을 초기화하며 용어집과 캐시는 보존합니다.
- **용어집과 캐시**에서 원문과 번역을 각각 511자 이내로 입력하고 추가하세요. 같은 원문은 중복 등록하지 않습니다. **Fast**는 앱 폴더 안에서 실행할 때 해당 `plamo3-madoka.cmd` 폴더의 `glossaries\madoka_exedra.txt`를 우선합니다. 기존 외부 Fast 실행기와 **Vulkan**은 앱 폴더의 `glossaries\madoka_exedra.txt`를 우선합니다. 한쪽에만 파일이 있으면 그 파일을 사용합니다. Fast를 시작할 때는 앱에서 선택한 파일을 마지막 `--glossary` 인자로 전달합니다. 두 위치에 모두 파일이 없으면 Fast 시작 시 앱 폴더에 빈 용어집을 만듭니다.
- 관리 서버가 실행 중일 때는 **용어집 파일 열기**와 용어 추가가 현재 서버의 파일을 사용합니다. 다음 실행에 사용할 서버를 바꾼 경우 현재 서버를 중지하면 새 설정에 맞는 용어집으로 전환합니다.
- 앱이 실행한 **Vulkan** 서버에는 현재 요청에 등장한 용어만 [PLaMo의 공식 용어집 옵션](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF#specifying-terms-with-a-glossary)인 `chat_template_kwargs.glossary`로 보냅니다. 긴 용어 안에서만 발견된 짧은 용어는 제외합니다. 앱에서 추가한 용어는 다음 새 번역부터 사용합니다. **Fast**는 실행기가 지정한 용어집을 서버 시작 시 읽습니다. 직접 실행한 로컬 서버에는 앱이 용어집을 보내지 않습니다.
- 기존 결과까지 다시 번역하려면 **번역 캐시 비우기**를 누르고 0.25~4초 안에 다시 눌러 확인하세요. 창을 벗어나면 취소됩니다. 읽기 오류가 발생하면 저장을 중단하며 손상된 파일은 `.corrupt` 사본을 남긴 뒤 초기화합니다. `cache.json`에는 원문과 번역이 최대 2만 건 저장됩니다.

## 외부 API / 서버

**제어 및 설정 → 외부 API / 서버...**를 열고 번역 서비스를 선택하세요. 아래 예시는 **OpenAI 호환**을 선택하고 API 키를 입력하기 전의 화면입니다.

![OpenAI 호환을 선택한 외부 번역 설정 창. OpenRouter 주소와 Qwen 모델이 표시되고 API 키는 비어 있습니다.](docs/screenshots/09_external.png)

### 서비스별 입력 방법

**PFN 공식 PLaMo API**를 사용하려면 **PFN PLaMo API**를 선택하고 API 키를 입력하세요. 기본 주소는 `https://api.platform.preferredai.jp/v1/chat/completions`입니다. 모델 칸을 비우면 [2027년 1월 31일까지 무료인 체험 모델](https://plamo.preferredai.jp/api) `plamo-3.0-translate-trial`을 사용합니다. 체험 종료 후에는 요금을 확인하고 유료 모델 `plamo-3.0-translate`를 직접 지정하세요. 연결 테스트도 짧은 문장을 번역합니다.

**Azure 번역 · Google 번역 · DeepL API**는 공식 HTTPS 주소를 자동으로 사용합니다. 모델 이름은 입력하지 않아도 됩니다. 세 서비스 모두 화자 이름과 원문이 정확히 일치하는 UI 문구에 이 PC의 용어집을 적용합니다.

| 서비스 | 설정 방법 | 무료 한도와 요금 |
| --- | --- | --- |
| **Azure 번역** (Azure AI Translator v3) | [Azure 계정](https://azure.microsoft.com/ko-kr/pricing/purchase-options/azure-account/)을 만들 때 전화번호와 카드로 본인 인증을 합니다. Translator 리소스를 **F0**로 만들고 키를 입력하세요. [지역 또는 다중 서비스 리소스](https://learn.microsoft.com/ko-kr/azure/ai-services/translator/quickstart-translator)는 **키 및 엔드포인트**에 표시된 리전(예: `koreacentral`)도 입력합니다. 글로벌 단일 서비스 리소스는 비워 두세요. | [F0 무료 티어](https://azure.microsoft.com/ko-kr/pricing/details/translator/)는 **매월 200만 자**로 갱신됩니다. F0를 유지하면 한도에 도달해도 번역 요금이 부과되지 않고 요청이 중지됩니다. |
| **Google 번역** (Cloud Translation v2 Basic) | [Google Cloud 프로젝트에 결제 계정을 연결하고 Cloud Translation API를 활성화](https://docs.cloud.google.com/translate/docs/setup?hl=ko)한 뒤 API 키를 입력하세요. 키는 [`X-Goog-Api-Key` 헤더](https://docs.cloud.google.com/docs/authentication/api-keys-use?hl=ko)로 전송됩니다. | [매월 첫 50만 자](https://cloud.google.com/products/translate/pricing?hl=ko)는 무료입니다. 매월 미화 10달러 크레딧이 적용되며 초과분은 유료입니다. |
| **DeepL API** | [API 요금제](https://developers.deepl.com/docs/getting-started/quickstart)에 따라 **Developer / Free**(`api-free.deepl.com`) 또는 **Growth / Pro**(`api.deepl.com`)를 선택하세요. `:fx`로 끝나는 키는 **Developer / Free**용입니다. | 신규 **Developer**는 카드 없이 **총 100만 자**를 한 번만 제공합니다. 기존 **Free**는 **매월 50만 자**로 갱신됩니다. [Growth / Pro는 유료입니다.](https://support.deepl.com/hc/en-us/articles/360020685720-Usage-count-and-billing-in-DeepL-API) |

**OpenAI 호환**은 서비스별 기본 URL과 모델 ID를 직접 지정할 수 있습니다. 새 설정은 OpenRouter로 시작하며, 이미 저장한 주소와 모델은 유지됩니다. 키에는 `Bearer`를 붙이지 마세요.

| OpenAI 호환 서비스 | 기본 URL | 모델 이름 |
| --- | --- | --- |
| [OpenRouter](https://openrouter.ai/docs/quickstart) (기본값) | `https://openrouter.ai/api/v1` | `qwen/qwen3-30b-a3b-instruct-2507` |
| [OpenAI](https://platform.openai.com/docs/api-reference/chat/create) | `https://api.openai.com` | 계정에서 사용 가능한 채팅 모델 ID |
| [Gemini의 OpenAI 호환 API](https://ai.google.dev/gemini-api/docs/openai) | `https://generativelanguage.googleapis.com/v1beta/openai` | Gemini API에서 제공하는 모델 ID |

OpenRouter의 [기본 Qwen 모델](https://openrouter.ai/qwen/qwen3-30b-a3b-instruct-2507)은 토큰 단위로 과금됩니다. 예를 들어 일본어 50만 자를 번역하면서 프롬프트와 문맥을 포함해 입력 500만 토큰, 출력 50만 토큰을 쓰면 **약 US$0.60**입니다(100만 토큰당 입력 $0.09, 출력 $0.30 가정). 실제 비용은 문장 길이, 요청 횟수, 문맥과 공급자 단가에 따라 달라집니다.

**원격 PLaMo-3**는 다른 PC에서 PLaMo-3를 실행하는 `llama.cpp` 등 호환 서버의 기본 URL을 입력하세요. 같은 사설망이라면 `http://192.168.1.50:18082`처럼 입력합니다. 모델 이름을 비우면 `plamo-3-translate`를 사용하며 서버가 인증을 요구할 때만 키를 입력합니다.

**연결 테스트 → 저장 및 적용**을 선택하세요. Azure는 일본어 한 글자(`あ`)를 번역해 키와 리전을 확인합니다. Google은 [지원 언어 목록](https://docs.cloud.google.com/translate/docs/reference/rest/v2/languages)을 조회하므로 번역 글자 수를 사용하지 않습니다. DeepL은 사용량을, 원격 PLaMo-3는 서버 상태를 확인합니다.

OpenRouter는 먼저 [API 키를 확인](https://openrouter.ai/docs/api_reference/limits)하고 `제공사/모델명` 형식의 ID는 [해당 모델만 조회](https://openrouter.ai/docs/api_reference/models)합니다. 다른 OpenAI 호환 서비스는 모델 목록을 확인합니다. **모델 미확인**이 표시되면 서비스의 모델 ID를 확인하세요. 외부로 전환하면 앱에서 시작한 로컬 서버가 종료됩니다. 다시 사용하려면 **로컬 서버 → 저장 및 적용**을 선택하세요.

### 전송 내용과 키 보관

- OCR은 이 PC에서 실행됩니다. 외부 번역 시 선택한 서비스로 번역할 문장이 전송되며 사용료가 발생할 수 있습니다. Azure와 Google에는 현재 문장만, DeepL에는 스토리의 이전 일본어 대사도 보냅니다.
- OpenAI 호환과 원격 PLaMo-3는 스토리 번역에 최근 대사와 번역을 기본 4턴까지 포함합니다. 두 서비스와 앱에서 실행한 Vulkan 서버는 일치하는 용어를 번역 프롬프트에도 넣습니다. PFN PLaMo API에도 스토리 문맥과 일치하는 용어를 보냅니다.
- API 키는 Windows DPAPI로 암호화하고 선택한 서비스와 서버 주소(프로토콜·호스트·포트)에 묶어 저장합니다. 서비스, 서버 주소 또는 Windows 계정이 바뀌면 키를 다시 입력하세요.
- 공개 서버에는 **HTTPS**가 필요합니다. 앱은 TLS 1.2 이상과 Windows 인증서 검증을 사용하며 리디렉션을 따르지 않습니다. HTTP는 루프백과 허용된 사설망·Tailscale IP에서만 사용할 수 있습니다. HTTP에서는 키와 대사가 암호화되지 않으므로 신뢰하는 네트워크에서만 사용하세요.
- 번역 캐시는 로컬과 외부 서비스·서버 주소·요청 경로·모델·Azure 리전별로 구분됩니다. 인증 오류, 잘못된 경로, 일일 할당량 초과, 크레딧 부족이 발생하면 설정을 변경할 때까지 번역을 중지합니다. 분당 요청 한도나 일시적 통신 오류는 2초부터 최대 30초까지 간격을 늘려 재시도합니다. 응답이 비었거나 잘리면 한 번만 재시도합니다.
- Azure의 요청당 50,000 UTF-16 코드 단위, Google의 요청당 JSON 본문 100,000바이트를 초과하면 전송하지 않습니다. 길이 초과나 Azure의 잘못된 입력 오류가 발생하면 원문이 바뀔 때까지 기다립니다.
- 저장된 서비스나 리전이 잘못된 경우 앱은 번역과 설정 저장을 중지하고 기존 설정 파일을 보존합니다. **외부 API / 서버**를 열어 서비스를 다시 선택하거나 리전을 수정한 뒤 **저장 및 적용**을 누르세요.

## 서버와 고급 옵션

- 로컬 번역 서버는 `http://127.0.0.1:18082`만 지원합니다. 8080과 8081을 비롯한 다른 포트는 연결 전에 차단됩니다. 앱은 직접 시작한 서버만 중지하거나 종료 시 정리합니다. 원클릭 설치 전에도 앱 옆의 Fast 실행기와 해당 용어집을 우선하며 실행기가 없는 경우에만 기존 외부 설치를 찾습니다. 모델과 런타임을 받으려면 **설치 및 적용**을 먼저 완료하세요.
- Fast의 기본 실행 인자는 `--port 18082 --slots 4 --max-ctx 4096`입니다. `config.json`의 `server_slots`(1~8), `server_ctx`로 조정하세요. Vulkan은 `--host 127.0.0.1 --port 18082`, `-ngl 99 --ctx-size 4096 --parallel 4`로 실행합니다. 슬롯이나 문맥 길이를 늘리면 GPU 메모리 사용량이 증가할 수 있습니다.
- 이전 버전에서 다른 포트를 지정했다면 앱을 종료한 뒤 `config.json`의 `endpoint`를 `http://127.0.0.1:18082`로, `managed_port`를 `18082`로 변경하고 서버 설정도 맞추세요. `--endpoint`와 `--port`에도 같은 제한이 적용되며, 지정하면 저장된 외부 설정을 유지한 채 이번 실행에만 로컬 서버를 사용합니다.
- 고급 설정은 앱 종료 후 `config.json`에서 수정할 수 있습니다. `speaker`, `dialogue`, `choices`, `episode_title`은 16:9 화면 기준 왼쪽·위·너비·높이의 비율입니다. `alt_keys` 기본 순서는 STRHOGA입니다. `titles`는 세로줄로 구분한 창 제목 부분 일치 목록이고 `class`는 창 클래스입니다.
- OCR은 화면에 보이는 픽셀을 읽으므로 다른 창이 게임을 가리면 결과가 달라집니다. 다른 창에서도 표시 유지를 켜면 해당 위치를 계속 읽습니다. Windows 캡처 제외 기능의 동작은 녹화 도구와 환경에 따라 달라질 수 있습니다.

## 빌드와 검증

### Windows ZIP과 Android APK 배포 준비 (개발자용)

Windows x64 PowerShell 7에서 검증된 빌드와 별도 Fast 폴더를 준비하세요. `scripts/release-inputs.sha256`에는 배포할 로컬 파일과 해시가 고정되어 있습니다. 새 빌드나 모델로 교체할 때는 검증 후 해당 행을 갱신하세요. `-CrtDir`에는 VS 2022의 `VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT`를 지정할 수 있습니다. 첫 실행은 Python 및 휠을 `build/release-cache/`에 내려받습니다.

```powershell
./scripts/package-release.ps1 -Version v8.3.0 -FastDir $env:FAST_DIR -ApkPath android/app/build/outputs/apk/release/app-release.apk
./scripts/verify-release.ps1 -ZipPath dist/MadodraOverlay-v8.3.0-win64.zip -ApkPath dist/MadodraOverlay-v8.3.0-android.apk -ModelPath $env:MODEL_PATH -CudaBin $env:CUDA_BIN
```

예시의 `FAST_DIR`, `MODEL_PATH`, `CUDA_BIN`에는 각각 Fast 폴더, 0.8B GGUF 파일, CUDA 13 DLL 폴더 경로를 설정합니다. 패키징은 `build/MadodraOverlay.exe`와 서명한 APK를 사용합니다. 검증하려면 같은 버전의 ZIP과 APK, `SHA256SUMS.txt`가 같은 폴더에 있어야 합니다. Android Build Tools 35.0.1의 `apksigner`, `aapt2`, `zipalign`으로 서명 인증서와 앱 정보, 정렬을 확인합니다. 체크섬은 ZIP, APK 순서로 BOM 없는 UTF-8과 LF 줄바꿈으로 기록합니다. `dist/`의 세 파일을 함께 배포하세요.

검증에는 VS x64 `dumpbin.exe`, 대화형 Windows 데스크톱, CUDA 13 호환 NVIDIA GPU와 드라이버, 세 모델과 CUDA DLL, 임시 공간 약 9 GB, 비어 있는 18082 포트가 필요합니다. 2B와 8B 경로는 `-Model2Path`, `-Model8Path`로 지정할 수 있습니다. 임시 폴더에서 ZIP 내용과 종속성, 설정 화면, 실제 GPU OCR, 설치 전후 실행기와 용어집 경로, GPU 자동 선택 및 일본어→한국어 번역을 확인합니다. 2B와 0.8B 드래프트 조합(K=5)은 실행기 검증용이며 설정 창에서는 8B에만 드래프트를 적용합니다.

릴리스 검증 시 PowerShell에서 `$env:MADODRA_STRICT_TESTS='1'`을 지정한 후 전체 `--self-test`를 실행하세요. 누락된 참조 파일이나 GPU 모델로 검사를 건너뛰면 실패 코드가 반환됩니다. V8 검사에는 `qa/v8_refs/`의 원본 21개와 5S, v6M 모델이 필요합니다.

### 장면별 인식

게임 화면의 닫기 버튼, 대사 표시, 지도 조작 키, 턴 순서와 HP 바를 먼저 확인합니다. 하얗거나 검은 전환 화면에서는 번역을 지우고 인식을 잠시 멈춥니다. 스토리에서는 대사 영역만 읽고, **Alt+A**가 켜져 있으면 전투 명령 화면에서는 버튼을 유지하고 전투 연출 중에는 위쪽 기술명과 오른쪽 아래 필살기만 확인합니다. **Alt+T**는 전환 화면을 제외하고 전체 UI를 읽습니다. 알림창이 앞에 있으면 그 안의 내용을 우선하고 양쪽 말풍선이 동시에 나타나면 밝은 쪽을 읽습니다.

HUD가 불분명할 때는 `ocr_gpu/scene_cls.onnx`와 `ocr_gpu/scene_labels.txt`를 사용합니다. 기본 모델은 MobileNetV3-Small(448×256)입니다. CPU 한 스레드에서 같은 장면이 신뢰도 80% 이상으로 두 번 연속 확인되어야 적용합니다. 판정이 불확실할 때 이미 표시 중인 대사는 OCR로 다시 확인할 때까지 유지합니다. 그 외에는 메뉴처럼 전체 화면을 인식합니다. 모델이 없거나 형식이 맞지 않아도 HUD 판별은 작동합니다. 모델을 교체하면 앱을 다시 실행하세요.

전투 연출 중에는 위쪽 기술명과 오른쪽 아래 필살기 이름을 따로 감시합니다. 한쪽 번역이 표시된 동안 다른 쪽에 글자가 나타나도 재인식합니다. 재인식 간격은 최소 180ms입니다. 수동 **Alt+T** 결과는 장면 판정만 바뀌어도 사라지던 문제를 수정해, 화면이나 문구가 실제로 바뀌거나 사용자가 닫을 때까지 유지됩니다.

입력 `input`은 RGB 0~1 범위의 float32 텐서 `[1,3,H,W]`입니다. 모델에서 높이와 너비를 읽고 동적 크기에는 기본값 128×224를 사용합니다. 출력 `logits`는 `[1,6]`이고 라벨 파일은 `story, battle_command, battle_action, map_explore, menu_popup, transition` 순서입니다.

### 오프라인 검사

설치 기능만 검증하려면 `build\MadodraTests.exe --self-test --filter downloader`를 실행하세요. 로컬 루프백 전송과 임시 폴더의 테스트 파일을 사용합니다. 전체 검증에는 필터를 빼세요.

4K 장면 회귀 검사를 추가하려면 `MADODRA_VIDEO_V2` 환경 변수에 `v2_a`부터 `v2_d`까지의 폴더가 있는 상위 경로를 지정한 뒤 `--self-test`를 실행하세요. 검사 결과는 `qa/router-frames.txt`에 프레임 이름, HUD 판정(0~5, 6은 미확정), 전경 폭(px), HUD 시간(ms), 모델 판정, 신뢰도, 최종 판정 순으로 기록됩니다.

VS 2022 Community x64 C++ 도구, Windows SDK 10.0.26100.0, CMake, Ninja가 필요합니다. `build.bat`는 C++23 Release로 빌드하고 `build\MadodraOverlay.exe`를 루트에 복사합니다. PowerShell에서는 파이프로 출력을 확인하세요.

```powershell
.\build.bat
.\build\MadodraTests.exe --self-test | Out-String
.\MadodraOverlay.exe --idle-probe | Out-String
.\MadodraOverlay.exe --test-settings-gui qa\settings-preview.png | Out-String
.\MadodraOverlay.exe --test-image refs\jp\live-cutscene-aq.jpg --mode story --out qa\rtx.png --ocr-backend "gpu:NVIDIA GeForce RTX 4070" --benchmark | Out-String
.\MadodraOverlay.exe --test-image qa\story.png --out qa\story-preview.png --mode story | Out-String
.\MadodraOverlay.exe --test-image qa\menu.png --out qa\menu-preview.png --mode ui --translate | Out-String
```

자체 테스트가 `qa`에 일본어 샘플을 만듭니다. 이미지 검증은 `--translate` 지정 시에만 실행 중인 서버를 사용하며 캐시 파일을 변경하지 않습니다. 서버가 꺼져 있으면 예시 문구로 대체합니다. JSON의 `translated`가 false이면 모의 결과입니다. `partial`이 true이면 일부 요청이 실패했으며 성공한 번역만 표시합니다. `ocr_adapter`는 실제 장치, `ocr_init_ms`와 `ocr_ms`는 초기화와 인식 시간, `vram_delta_mib`는 이 프로세스의 장치별 로컬 비디오 메모리 변화입니다. 대기 측정은 GPU 세션을 만들지 않고 게임과 서버에 연결하지 않은 상태로 3초 뒤 종료합니다.

`--test-image`의 `--ocr-backend`는 해당 실행에만 적용됩니다. `ocr_model`에서 실제 모델을 확인하세요. `--benchmark`의 `repeat_median_ms`는 동일 화면을 5회 더 읽은 시간의 중앙값이며 인식 캐시를 포함합니다.

녹화 분석용 표본이 있는 경우 `MADODRA_VIDEO_QA` 환경 변수에 `video_a`, `video_b`, `video_c`의 상위 폴더를 지정하고 `--self-test`를 실행하면 각 `frames_4k` 폴더의 진행 표시 검사가 추가됩니다.

영어판 캡처에 한국어 예시를 배치하려면 `--labels qa\211644.json`처럼 해당 화면의 검수용 좌표 파일을 지정합니다. kind는 화자 0, 대사 1, 선택지 2, UI 3, 에피소드 제목 4입니다. 이때 실제 일본어 OCR 결과는 `ocr` 필드에 별도로 남습니다. 영어 번역 기능은 없습니다.

게임 글꼴에 맞춘 일본어 오인식 보정이 포함되어 있습니다.

기본 위치는 [패미통 선행 리뷰](https://www.famitsu.com/article/202503/35611)와 [플레이 화면](https://www.famitsu.com/article/202503/35699)을 확인한 후 PC판 4K 캡처로 조정했습니다. 작은 글씨, 장식과 겹친 글자, 움직이는 배경은 인식이나 배경 복원이 불완전할 수 있습니다.
