# Madodra Translator Overlay

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg)](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)
[![Android](https://img.shields.io/badge/Android-12%2B%20Beta%20(Unstable)-f59e0b.svg)](https://github.com/miltkozi/madodra-translator-overlay/blob/main/android/README.md)
[![Release](https://img.shields.io/badge/Release-v9.0.1-2ea44f.svg)](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-Support-FFDD00?logo=buy-me-a-coffee&logoColor=black)](https://buymeacoffee.com/miltkozir)

**마기아 엑세드라의 일본어 스토리·선택지·메뉴·전투를 한국어로 실시간 번역**해 게임 화면 위에 보여 주는 무료 비공식 팬 앱입니다. 화면만 캡처해 글자를 읽으며 게임 파일과 프로세스 메모리에 접근하지 않습니다.

<a id="미리보기"></a>

| 스토리 번역 | 전투 커맨드 |
| --- | --- |
| ![스토리 번역](docs/screenshots/01_story.jpg) | ![전투 커맨드](docs/screenshots/02_battle_command.jpg) |
| ![전투 스킬](docs/screenshots/03_battle_skill.jpg) | ![파티 편성](docs/screenshots/04_party_formation.jpg) |

> **AI에게 설치 맡기기** · Claude, Codex, Antigravity에 [저장소 주소](https://github.com/miltkozi/madodra-translator-overlay)를 보내고 “이거 내 PC에 설치해 줘” 또는 “내 안드로이드 폰에 설치해 줘”라고 요청하세요. [AI 에이전트 설치 지침](docs/agent-setup.md)

<a id="처음-실행하기"></a>

## Windows 3단계 빠른 시작

Windows 10 버전 2004 이상 또는 Windows 11 **64비트**에서 사용할 수 있습니다.

1. **다운로드** — [최신 Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)의 **Assets**에서 `MadodraOverlay-v...-win64.zip`을 받으세요. 게임 폴더 밖에 쓰기 가능한 새 폴더를 만들고 **압축을 전부 풀어** 주세요. 경로에 `%`가 있으면 Fast가 시작되지 않습니다.
2. **번역 방식 선택** — `MadodraOverlay.exe`를 실행하고 첫 화면 **제어 및 설정**에서 아래 두 방법 중 하나를 고르세요.
   - **로컬 번역 우선 추천** — GPU와 VRAM에 여유가 있다면 인터넷 왕복 지연이 없어 보통 반응이 가장 빠르고 번역료도 없습니다. **로컬 원클릭 설치...**에서 추천 PLaMo-3 모델을 고르고 약관 확인 후 **설치 및 적용 → 서버 시작**을 누르세요. 사설망 연결을 허용한 별도 PC 서버라면 같은 Wi-Fi의 Android 폰에서도 바로 연결할 수 있습니다.
   - **외부 API 사용** — **외부 API / 서버...**에서 PFN PLaMo, OpenAI 호환, DeepL, Azure, Google 중 하나를 선택하세요. 키를 앱에 입력하고 **연결 테스트 → 저장 및 적용**을 누르세요. 모델 다운로드는 건너뜁니다.
3. **게임 실행** — 일본어로 설정하고 창 모드나 테두리 없는 전체 화면으로 여세요. 처음 설치하면 **빠른 제어**의 **스토리 자동 번역**, **좌상단 에피소드 제목 포함**, **자동 UI 스캔**이 모두 켜져 있습니다. 단축키를 누르지 않아도 대사와 메뉴·전투가 자동으로 번역됩니다. 선택지도 보려면 **선택지 번역**을 켜세요.

### 단축키

| 단축키 | 기능 |
| --- | --- |
| **Alt+S** | 스토리 자동 번역 끄기·다시 켜기 |
| **Alt+T** | 현재 화면 한 번 번역하기·스캔 닫기 |
| **Alt+A** | 메뉴·전투 자동 UI 스캔 끄기·다시 켜기 |
| **Alt+H** | 번역 화면 숨기기·다시 보기 |
| **Alt+R** | 화자·대사·선택지 영역 조정 후 Enter로 저장 |
| **Esc** | 영역 조정 취소·메뉴 번역 닫기 |

설정 창을 닫아도 번역은 계속됩니다. 왼쪽 위 **✦** 또는 작업 표시줄의 트레이 아이콘으로 다시 열고, 끝낼 때는 **완전 종료**를 누르세요.

<a id="windows-시스템-요구-사양-추정"></a>

## 내 PC에는 어떤 설정이 좋을까요?

VRAM은 그래픽 카드 전용 메모리입니다. 번역 모델은 문장을 번역하고, OCR은 화면의 글자를 읽습니다. 잘 모르겠다면 마법사 추천과 **OCR 모델 → 자동**으로 시작하세요.

| 내 PC | 번역 모델과 실행 방식 | 글자 인식(OCR) |
| --- | --- | --- |
| NVIDIA RTX · VRAM 12 GB 이상 | PLaMo-3 8B + Fast, 여유가 있으면 0.8B 드래프트 추가 | GPU · v6 Medium |
| NVIDIA · VRAM 8 GB급 | PLaMo-3 2B | GPU · v6 Medium 또는 Hybrid 5S |
| VRAM 4~6 GB 또는 AMD·Intel 외장 GPU | Vulkan 지원 시 2B 또는 0.8B, 버거우면 PFN 공식 PLaMo API 등 | 자동 또는 Hybrid 5S |
| 내장 GPU만 사용 (전용 VRAM 3 GB 미만) | 로컬 PLaMo-3 0.8B는 자동으로 **CPU 모드**로 실행 | 자동으로 **ONNX (CPU) + Hybrid 5S** 사용 |

<details>
<summary>추가 화면 및 설정 예시 보기 (캐릭터 프로필 · 설정 · 설치 · 외부 API · 업데이트)</summary>

![캐릭터 프로필](docs/screenshots/05_character_profile.jpg)

| 제어 및 설정 예시 (v8.1.0) | 로컬 원클릭 설치 |
| --- | --- |
| ![제어 및 설정 예시(v8.1.0)](docs/screenshots/06_settings.png) | ![로컬 원클릭 설치](docs/screenshots/07_setup.png) |

위 설정 화면은 v8.1.0 예시라 자동 UI 스캔이 꺼져 있습니다. 최신 버전에서는 **스토리 자동 번역**, **좌상단 에피소드 제목 포함**, **자동 UI 스캔**이 기본으로 모두 켜져 있습니다.

| 외부 API 설정 | 업데이트 |
| --- | --- |
| ![외부 API](docs/screenshots/09_external.png) | ![업데이트](docs/screenshots/08_update.png) |

</details>

<a id="android-베타-불안정--beta-unstable"></a>

## Android 베타 (불안정)

기기에 따라 지연이나 위치 오차가 생길 수 있습니다. [최신 Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)에서 `MadodraOverlay-v...-android.apk`를 설치하세요.

> **v9.0.1 APK**를 설치했다면 2단계 **번역 서버**에서 PC 서버나 외부 API를 선택하세요. 폰에서 바로 번역하는 온디바이스 기능은 v9.0.1 이후 개발 버전에 추가됐습니다.

1. **권한 허용**에서 **다른 앱 위에 표시 허용**을 누르세요. Android 13 이상은 알림을 권장하지만 거부해도 번역을 시작할 수 있습니다.
2. **번역 방식**을 고르세요.
   - **온디바이스 PLaMo-3 0.8B (오프라인)** — PC 서버나 API 키 없이 ARM64 폰만으로 번역할 때 추천합니다.
     1. 여유 공간을 약 650 MB 확보하세요. **모델 다운로드 (522 MB)**를 한 번 누르면 공식 `Q4_0` 모델이 설치됩니다.
     2. **자동 (NPU 우선) → 저장**을 누르세요. 지원하는 Snapdragon 기기에서는 Hexagon NPU로 번역합니다. 가속을 지원하지 않거나 오류가 나면 ARM64 CPU로 자동 전환합니다. **CPU**를 직접 고를 수도 있습니다.
   - **PC 서버 또는 외부 API** — 같은 Wi-Fi에서 연결할 수 있는 PC 번역 서버나 외부 API를 고르고 필요한 정보를 입력한 뒤 **저장 및 연결 테스트**를 누르세요.
3. **게임 번역 시작**에서 **▶ 번역 시작하기**를 누르고 화면 공유를 허용하세요.

- **Android 14 이상**에서 단일 앱 공유가 가능하면 게임 하나만 고르세요. **고급 설정 → 실시간 원본 치환**이 기본으로 켜져 있어 제외 검사를 통과하면 스토리·메뉴·전투가 자동으로 번역됩니다.
- **Android 12~13**이나 단일 앱 공유가 안 되는 환경은 **하이브리드 모드**입니다. 스토리는 자동으로, 메뉴와 전투는 **UI 스캔**으로 번역하세요.
- **글자 인식**은 처음 설치하면 **자동 추천**입니다. QNN을 지원하는 스냅드래곤은 **v6 Small + NPU**로 시작하고 가속에 실패하면 **Hybrid 5S + CPU**로 자동 전환합니다. 그 외 기기는 **Hybrid 5S + CPU**를 사용합니다. 기존 수동 설정은 유지되며 **고급 설정**에서 자동 추천으로 복원할 수 있습니다.

[폰에서 권한 설정부터 번역 시작까지 따라 하기 →](android/README.md)

## 자주 묻는 질문

**안티치트에 안전한가요?**

화면의 픽셀만 읽어 별도 창에 표시합니다. 게임 파일 수정, 메모리 접근, 코드 주입은 하지 않습니다. 제재 여부는 게임사가 결정하므로 최신 이용 약관과 운영 정책을 확인하세요.

**검은 화면이 나오거나 번역이 안 돼요.**

게임이 다른 창에 가려지지 않게 하고 창 모드로 바꿔 보세요. 서버 상태나 API 연결을 확인한 뒤 **Alt+T**로 다시 읽어 보세요. Windows OCR을 쓰면 일본어 OCR 언어 팩이 필요합니다. 보호 화면은 우회하지 마세요. 문제가 계속되면 **로그 폴더 열기**에서 [오류 기록](docs/development.md#문제-신고용-로그)을 확인하세요.

<a id="외부-api--서버"></a>

**로컬 서버와 외부 API는 뭐가 다른가요?**

GPU와 VRAM에 여유가 있으면 **무료 로컬 서버**를 먼저 추천합니다. 내 PC에서 바로 번역해 인터넷 왕복 지연이 없고 보통 반응이 가장 빠릅니다. Windows 앱의 **서버 시작**은 PC 전용입니다. 사설망 연결을 허용한 별도 서버에는 같은 Wi-Fi의 Android 폰에서 PC 주소로 바로 연결할 수 있습니다.

외부 API는 PC 부담이 적지만 인식한 문장과 필요한 문맥·용어가 서비스로 전송되고 요금이 나올 수 있습니다. [서비스별 설정 안내](docs/development.md#external-api)

**설정과 번역 기록은 어떻게 백업하나요?**

앱을 완전 종료한 뒤 실행 파일 옆의 `config.json`과 `cache.json`을 개인 보관 폴더에 복사하세요. 직접 추가한 표현은 **용어집 파일 열기**로 찾은 파일도 함께 보관하세요. 설정과 캐시는 공개하지 마세요.

<a id="자동-업데이트-알림-및-원클릭-업데이트"></a>

**업데이트는 어떻게 하나요?**

Windows는 **업데이트 확인 → 지금 업데이트**, Android는 **업데이트 확인 → 업데이트 다운로드 및 설치**를 누르세요. Windows 업데이트는 설정과 번역 기록을 유지합니다. Android도 기존 앱을 지우지 마세요.

<a id="빌드와-검증"></a>

## 더 알아보기

[개발·빌드·고급 설정](docs/development.md) · [공용 코어 구조](docs/portable-core.md) · [AI 에이전트 설치 지침](docs/agent-setup.md) · [Android 안내](android/README.md)

ZIP에서 문서 링크가 열리지 않으면 [GitHub에서 안내서 보기](https://github.com/miltkozi/madodra-translator-overlay#readme)를 이용하세요.

**Built with PLaMo** · 별도로 내려받는 PLaMo-3 번역 모델에는 [PLaMo Community License](THIRD_PARTY_LICENSES.md#plamo-3-translate)가 적용됩니다.

게임 제작사·배급사와 제휴 관계가 없습니다. 자체 소스는 [MIT](LICENSE), 모델·런타임 등은 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)의 조건을 따릅니다. [개발 후원은 선택 사항입니다.](https://buymeacoffee.com/miltkozir)
