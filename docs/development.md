# Madodra 개발 및 배포 가이드

일반 설치는 [Windows 빠른 시작](../README.md)과 [Android 사용 안내](../android/README.md), 자동 설치는 [에이전트 지침](agent-setup.md)을 따르세요. 이 문서의 명령은 개발과 배포 검증용입니다.

| 작업 | 바로 가기 |
| --- | --- |
| 코드 이해 | [저장소 구조](#저장소-구조) · [공용 코어와 JNI](portable-core.md) · [장면별 인식](#장면별-인식) |
| Windows 개발 | [빌드와 검증](#빌드와-검증) · [오프라인 검사](#오프라인-검사) · [보안 검사](#보안-검사) |
| Android 개발 | [빌드와 테스트](#빌드와-테스트) · [소스 구성](#소스-구성) · [문자 인식 엔진](#문자-인식-엔진) · [단일 앱 검사](#단일-앱-오버레이-제외-검사) |
| 배포 | [서명](#릴리스-서명과-패키징) · [모델과 용어집](#배포-입력-관리) · [ZIP과 APK](#packaging) |
| 설정과 장애 분석 | [Windows 사양](#pc-specs) · [설치와 복구](#pc-setup) · [단축키](#단축키) · [OCR과 캐시](#번역과-설정) · [외부 API](#external-api) · [서버](#서버와-고급-옵션) · [Android 동작](#android-runtime) |

## 저장소 구조

| 경로 | 책임 |
| --- | --- |
| [CMakeLists.txt](../CMakeLists.txt), [build.bat](../build.bat) | C++23 대상과 Windows x64 빌드 진입점 |
| [src/app](../src/app/), [src/core](../src/core/) | Windows 설정·설치·업데이트·창 제어와 공통 지원, 로그 |
| [src/scene](../src/scene/), [src/scan](../src/scan/), [src/ocr](../src/ocr/) | 장면 판정, 스캔 시점과 전투 HUD 추적, 문자 인식 및 보정 |
| [src/translate](../src/translate/), [src/render](../src/render/) | 서버 수명, 요청과 용어집·캐시, 배경 복원과 표시 |
| [src/portable](../src/portable/), [android](../android/) | 공용 프레임 처리·번역 프로토콜, 모바일 JNI와 Kotlin 앱 |
| [tests](../tests/), [scripts](../scripts/) | 회귀 검사, 배포 입력과 검증 스크립트 |

Windows와 Android는 같은 정적 라이브러리 `MadodraPortableCore`를 링크합니다. [스캔 정책](portable-core.md#shared-scan-policies)과 [번역 프로토콜](portable-core.md#translation-protocol)은 공용입니다. 화면 취득, OCR 실행, 인증 정보, 네트워크와 그리기는 각 플랫폼이 맡습니다. 전투 명령, 스킬 배너, 아군 5개 슬롯과 적의 버프·디버프는 [BattleHud](../src/scan/battle_hud.h)에서 추적합니다. 모바일은 대사와 UI의 표시 영역을 따로 계산합니다. 코어의 실제 파일 목록은 루트 CMake 대상이 기준입니다.

## 빌드와 검증

### Windows 빌드

저장소 루트에서 실행합니다. MSVC x64의 경고 수준은 `/W4 /WX`입니다. 앱은 게임 파일이나 게임 프로세스 메모리에 접근하지 않고 데스크톱의 픽셀을 읽어 별도 투명 창에 표시합니다. 보호 화면을 우회하지 마세요.

VS 2022 Community x64 C++ 도구, Windows SDK 10.0.26100.0, CMake, Ninja가 필요합니다. `build.bat`는 C++23 Release로 빌드하고 `build\MadodraOverlay.exe`를 루트에 복사합니다. PowerShell에서는 파이프로 출력을 확인하세요.

VS 2022 x64 개발자 PowerShell에서 직접 빌드할 때는 다음 명령을 사용하세요. 이 경로는 루트로 실행 파일을 복사하지 않습니다.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target MadodraOverlay MadodraTests madodra_portable_tests
.\build\madodra_portable_tests.exe
```

### 전체 회귀 검사

```powershell
.\build\MadodraTests.exe --self-test --list
$env:MADODRA_TEST_OCR = 'auto'
$env:MADODRA_STRICT_TESTS = '1'
.\build\MadodraTests.exe --self-test | Out-String
if ($LASTEXITCODE -ne 0) { throw 'Strict self-test failed' }
```

`MADODRA_TEST_OCR`은 [리플레이 테스트](../tests/tests.h)의 OCR 장치입니다. 미지정 시 `auto`이며 `video8`과 `soak8` 등에서 같은 장치·모델 조합을 재사용합니다. 특정 장치가 필요하면 `gpu#0` 같은 DXGI 인덱스나 `gpu:장치 전체 이름`을 사용하세요. 모델 선택과 장치 선택은 독립적입니다.

릴리스 검증 시 PowerShell에서 `$env:MADODRA_STRICT_TESTS='1'`을 지정한 후 전체 `--self-test`를 실행하세요. 누락된 참조 파일이나 GPU 모델로 검사를 건너뛰면 실패 코드가 반환됩니다. V8 검사에는 `qa/v8_refs/`의 원본 21개와 5S, v6M 모델이 필요합니다.

Strict는 환경 변수에 값이 있으면 활성화되므로 일반 모드로 돌아갈 때는 새 셸을 사용하거나 `Remove-Item Env:MADODRA_STRICT_TESTS`로 해제하세요. 참조 이미지와 `ocr_gpu/` 런타임은 개별 체크아웃에 없을 수 있습니다. `SKIP` 사유와 종료 코드를 확인하고 필터 실행이나 누락된 표본을 포함한 결과를 배포 통과로 기록하지 마세요.

### 보안 검사

```powershell
dumpbin /imports build\MadodraOverlay.exe
dumpbin /headers build\MadodraOverlay.exe | Select-String 'size of stack reserve'
.\build\MadodraOverlay.exe --idle-probe | Out-String
```

- **PE** — [테스트](../tests/tests_model.cpp)와 [릴리스 검증](../scripts/verify-release.ps1)에서 일반·지연 임포트와 ordinal을 확인합니다. 오버레이의 다른 프로세스 메모리 접근, 코드 주입, 후킹, 입력 합성 관련 금지 API는 0건이어야 합니다. 배포 파일의 예상 밖 DLL 의존성도 확인합니다.
- **스택** — x64 기본 예약 크기 1 MiB(`100000` hex)를 유지합니다. 큰 작업 버퍼를 스택에 쌓거나 링커의 예약 크기를 키워 문제를 숨기지 마세요.
- **WDA** — 오버레이와 설정 창에서 `WDA_EXCLUDEFROMCAPTURE`(`0x11`) 설정과 읽기 결과를 확인합니다. 대기 검사 JSON의 `capture_exclusion`은 `true`여야 합니다. 이 검사는 모든 녹화 도구에서의 제외나 게임 운영 정책 준수를 보증하지 않습니다.

### 오프라인 검사

설치 기능만 검증하려면 `build\MadodraTests.exe --self-test --filter downloader`를 실행하세요. 로컬 루프백 전송과 임시 폴더의 테스트 파일을 사용합니다. 전체 검증에는 필터를 빼세요.

4K 장면 회귀 검사를 추가하려면 `MADODRA_VIDEO_V2` 환경 변수에 `v2_a`부터 `v2_d`까지의 폴더가 있는 상위 경로를 지정한 뒤 `--self-test`를 실행하세요. 검사 결과는 `qa/router-frames.txt`에 프레임 이름, HUD 판정(0~5, 6은 미확정), 전경 폭(px), HUD 시간(ms), 모델 판정, 신뢰도, 최종 판정 순으로 기록됩니다.

아래는 루트에서 빌드부터 테스트 이미지를 만드는 예입니다. GPU 이름과 이미지 경로는 테스트 환경에 맞추세요. `--translate` 예시는 로컬 서버가 준비된 경우에만 사용하세요.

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

### 장면별 인식

게임 화면의 닫기 버튼, 대사 표시, 지도 조작 키, 턴 순서와 HP 바를 먼저 확인합니다. 하얗거나 검은 전환 화면에서는 번역을 지우고 인식을 잠시 멈춥니다. 스토리에서는 대사 영역만 읽고, **Alt+A**가 켜져 있으면 전투 명령 화면에서는 버튼을 유지하고 전투 연출 중에는 위쪽 기술명과 오른쪽 아래 필살기만 확인합니다. **Alt+T**는 전환 화면을 제외하고 전체 UI를 읽습니다. 알림창이 앞에 있으면 그 안의 내용을 우선하고 양쪽 말풍선이 동시에 나타나면 밝은 쪽을 읽습니다.

HUD가 불분명할 때는 `ocr_gpu/scene_cls.onnx`와 `ocr_gpu/scene_labels.txt`를 사용합니다. 기본 모델은 MobileNetV3-Small(448×256)입니다. CPU 한 스레드에서 같은 장면이 신뢰도 80% 이상으로 두 번 연속 확인되어야 적용합니다. 판정이 불확실할 때 이미 표시 중인 대사는 OCR로 다시 확인할 때까지 유지합니다. 그 외에는 메뉴처럼 전체 화면을 인식합니다. 모델이 없거나 형식이 맞지 않아도 HUD 판별은 작동합니다. 모델을 교체하면 앱을 다시 실행하세요.

전투 연출 중에는 위쪽 기술명과 오른쪽 아래 필살기 이름을 따로 감시합니다. 한쪽 번역이 표시된 동안 다른 쪽에 글자가 나타나도 재인식합니다. 재인식 간격은 최소 180ms입니다. 수동 **Alt+T** 결과는 장면 판정만 바뀌어도 사라지던 문제를 수정해, 화면이나 문구가 실제로 바뀌거나 사용자가 닫을 때까지 유지됩니다.

입력 `input`은 RGB 0~1 범위의 float32 텐서 `[1,3,H,W]`입니다. 모델에서 높이와 너비를 읽고 동적 크기에는 기본값 128×224를 사용합니다. 출력 `logits`는 `[1,6]`이고 라벨 파일은 `story, battle_command, battle_action, map_explore, menu_popup, transition` 순서입니다.

## Android 개발

앱 ID는 `dev.miltkozi.madodra`입니다. Android 12(API 31) 이상, compile/target SDK 35, arm64-v8a와 x86_64를 지원합니다. [앱 빌드 설정](../android/app/build.gradle.kts)이 상위 저장소의 CMake 대상을 사용하므로 전체 저장소를 체크아웃합니다.

### 빌드와 테스트

JDK 21과 Android SDK 35, Build Tools 35.0.1, NDK 29.0.14206865, CMake 3.31.6을 사용합니다. 아래 명령은 PowerShell에서 `android/` 폴더를 기준으로 실행합니다. `ANDROID_HOME`과 `JAVA_HOME`을 먼저 설정합니다.

```powershell
.\gradlew.bat :app:testDebugUnitTest :app:testReleaseUnitTest :app:lintDebug --no-daemon
.\test-release-assets.ps1
.\gradlew.bat :app:assembleDebug :app:assembleDebugAndroidTest --no-daemon
adb devices
$env:ANDROID_SERIAL = '127.0.0.1:58526'
.\gradlew.bat :app:connectedDebugAndroidTest --no-daemon
adb -s $env:ANDROID_SERIAL install -r app/build/outputs/apk/debug/app-debug.apk
```

실기기에서는 기기 일련번호를 사용합니다. 연결 테스트는 테스트 후 패키지를 제거할 수 있으므로 개인 키나 설정을 저장하기 전에 진행하세요. JVM 통신 테스트는 루프백 MockWebServer만 사용합니다. 기기 테스트는 실제 번역 API를 호출하지 않습니다. 합성 문장의 OCR 결과는 `app/build/outputs/androidTest-results` 아래 `test-results.log`의 `MLKit fixture` 항목에 기록됩니다.

#### 호스트 JNI와 lint

`android/`에서 실행합니다. PATH에 호스트 CMake와 C++23 컴파일러가 있어야 합니다. JDK 21에서 Java와 Kotlin의 JVM 대상은 17입니다. JVM 단위 테스트 두 변형은 `configureHostJni` → `buildHostJni`를 통해 같은 JNI 소스를 호스트용으로 빌드하고 `app/build/hostJni/lib`에서 로드합니다. APK에는 NDK가 빌드한 Android 라이브러리를 넣습니다.

```powershell
.\gradlew.bat :app:buildHostJni :app:testDebugUnitTest :app:testReleaseUnitTest :app:lintDebug :app:lintRelease --no-daemon
```

[JNI 스키마](../android/app/src/main/cpp/jni_schema.def)에서 `JniSchema.kt`를 생성합니다. 프레임 결과의 v4 스키마는 취소한 티켓(`CANCELLED_TICKET`)을 포함합니다. 독립 네이티브 테스트의 ABI별 빌드·실행과 녹화 재생은 [Native checks](portable-core.md#native-checks)를 참고하세요.

### 소스 구성

| 위치 | 역할 |
| --- | --- |
| `gradle/wrapper/`, `gradlew`, `gradlew.bat` | Gradle 8.14.3 |
| `settings.gradle.kts`, `build.gradle.kts`, `gradle.properties`, `app/build.gradle.kts` | AGP 8.10.1, Kotlin 2.1.21, 두 ABI 빌드 |
| `app/src/main/AndroidManifest.xml`, `res/` | 권한, 서비스, 테마, 아이콘, 백업 제외 |
| `app/src/main/assets/glossaries/madoka_exedra.txt` | Windows 배포본과 공유하는 번들 용어 1,052개 |
| `app/src/main/assets/ocr_v6_small/` | PP-OCRv6 Small 모델 2개, 일본어 사전, 변경 내역과 라이선스 |
| `app/src/main/assets/ocr_5s/` | Hybrid 5S 전용 RapidOCR 공식 PP-OCRv5 모바일 FP32 검출기 |
| `app/src/main/cpp/{CMakeLists.txt,jni_bridge.cpp}` | 루트 MadodraPortableCore 링크, MobileEngine JNI 어댑터 |
| `app/src/main/java/dev/miltkozi/madodra/` | 아래 Kotlin 파일 |
| `Activities.kt`, `SetupUi.kt` | 3단계 메인 화면, 권한·서버 준비 상태, 기기 진단과 화면 공유 동의 |
| `AppUpdater.kt`, `res/xml/updater_paths.xml` | GitHub 릴리스 확인, APK 검증과 설치 파일 공유 범위 |
| `CaptureService.kt`, `CaptureState.kt` | 서비스 수명, 알림, 모드 전환과 세대 관리 |
| `ProjectionSession.kt` | 화면 공유, 회전·크기 변경, 가상 디스플레이와 프레임 버퍼 관리 |
| `ExclusionProbe.kt`, `ExclusionVerifier.kt` | 두 프레임으로 오버레이 제외 확인, 조작 버튼 유입 감시 |
| `FramePipeline.kt` | 프레임 폴링, 마스킹, OCR·번역 작업과 고정 화면 감시 |
| `OverlayController.kt`, `Geometry.kt`, `ScanLayout.kt` | 좌표 변환, 자막과 UI 표시 |
| `MobileCore.kt`, `OcrEngine.kt`, `OcrBuffers.kt` | 동기화된 JNI 수명 관리, ML Kit 일본어 OCR과 버퍼 재사용 |
| `OnnxMobileOcrEngine.kt`, `PaddleOcr.kt` | ONNX Runtime 추론, DBNet 영역 검출, CTC 문자 인식 |
| `QnnDetector.kt`, `OcrStats.kt` | QNN 검출 가속, 초기 검증과 처리 시간 측정 |
| `Settings.kt`, `TranslationPolicy.kt`, `Translator.kt` | 사용자 설정, Keystore, 제공자별 통신 |
| `app/src/test/java/dev/miltkozi/madodra/*Test.kt` | 번역, 업데이트, 캡처 및 화면 처리 JVM 단위 테스트 |
| `app/src/androidTest/java/dev/miltkozi/madodra/DeviceTest.kt` | 기기 통합 테스트 |
| `FrameReader.kt`, `FrameJobRunner.kt`, `FramePublisher.kt`, `LiveCadence.kt`, `PillState.kt` | 프레임 읽기, 작업 실행과 게시, 폴링 주기와 자막 상태 |

### 문자 인식 엔진

신규 설치의 기본값은 **자동 추천**입니다. `eligibleForQnn`이 스냅드래곤으로 판정하고 네이티브 라이브러리 폴더에 `libQnnHtp.so`가 있으면 **v6 Small + NPU**를 사용합니다. QNN HTP 초기화·검증 또는 고정 크기 검출이 실패하면 **Hybrid 5S + CPU**로 자동 전환합니다. 그 외 기기는 처음부터 **Hybrid 5S + CPU**를 사용합니다. Hybrid 5S는 v6 Small의 인식기와 사전을 공유합니다.

`ocr_engine` 또는 `ocr_accelerator`가 저장돼 있으면 기존 수동 선택을 유지합니다. 수동으로 선택한 ONNX 모델은 NPU나 GPU 가속이 실패해도 해당 모델의 CPU 경로를 사용합니다. **고급 설정 → 자동 추천으로 복원 → 고급 설정 저장**으로 두 항목을 지우고 기기별 추천을 다시 적용할 수 있습니다.

**ML Kit 일본어 OCR**을 직접 선택할 수도 있습니다. ML Kit에는 검출 가속기 설정이 적용되지 않습니다. 모든 OCR 엔진은 기기에서 실행하며 모델을 따로 내려받을 필요가 없습니다. 저장한 설정은 다음 공유부터 적용됩니다.

**고급 설정 → 기기 진단 및 연결 테스트 → OCR 속도 검사 · 일본어 예문**에서 저장 전에도 현재 선택한 조합을 시험할 수 있습니다. 첫 실행은 모델 초기화와 그래프 컴파일 때문에 오래 걸릴 수 있습니다. 디버그 빌드에서 `adb logcat -s MadodraCapture:D`로 모델, 요청한 가속기, 실제 사용한 검출 경로와 초기화 시간(`initMs`)을 봅니다. 티켓마다 검출(`detMs`)과 인식(`recMs`) 시간을 밀리초로 합산하며 OCR 원문은 기록하지 않습니다. ML Kit은 전체 처리 시간을 `recMs`에 표시합니다.

두 ONNX 모델은 검출과 인식에 독립된 세션을 사용합니다. ORT의 CPU 스레드는 최대 4개입니다. XNNPACK과 함께 사용할 때는 대기 중인 ORT 스레드가 CPU를 계속 점유하지 않도록 설정합니다. Qualcomm arm64 기기에서 NPU는 QNN HTP(`npu_qnn`), GPU는 QNN GPU(`gpu_qnn`)를 사용합니다. GPU는 게임 프레임과 발열에 영향을 줄 수 있습니다. 960×448 검출 입력만 가속하고 세로 화면이나 자막처럼 크기가 다른 입력은 별도 CPU 검출기로 처리합니다. 이 검출기를 만들거나 실행하지 못하면 새 CPU 세션에서 같은 크기로 다시 시도합니다. 가변 폭 인식기는 항상 CPU에서 실행합니다.

검출기와 인식기는 기본적으로 `ALL_OPT`에서 시작합니다. QNN 검출기의 세션 생성이 ORT 오류로 실패하면 새 옵션과 프로파일 경로로 QNN `BASIC_OPT`를 시도합니다. 두 모델의 CPU 세션은 동적 입력과 QNN 대체 경로를 포함해 같은 순서를 따릅니다. XNNPACK이 제공되면 XNNPACK에서 `ALL_OPT`, `BASIC_OPT` 순으로 시도한 뒤 기본 CPU `BASIC_OPT`를 사용합니다. XNNPACK이 없으면 기본 CPU에서 두 최적화 단계를 순서대로 시도합니다. 인식기 재시도 중에는 이미 만든 검출기를 유지합니다. ORT 1.24.3의 [결정적 연산 설정](https://github.com/microsoft/onnxruntime/blob/v1.24.3/onnxruntime/core/session/abi_session_options.cc#L379-L384)은 실행 공급자와 독립적인 세션 플래그이므로 모든 단계에서 유지합니다.

QNN 초기화 때 더미 검출 1회를 실행해 결과가 유한하고 QNN이 실제 연산을 맡았는지 확인합니다. 가속 경로를 사용할 수 없으면 세션을 정리한 뒤 CPU로 전환하고 한 번 안내합니다. ONNX 초기화 자체가 실패하면 현재 공유에 ML Kit을 사용합니다. 저장한 설정은 유지합니다. 릴리스에서도 `adb logcat -s MadodraCapture:D`로 실패한 검출기(`init_det`) 또는 인식기(`init_rec`)의 설정 단계(`tier`)와 허용된 오류 코드·연산자 이름을 확인할 수 있습니다.

CPU와 동적 검출기도 매번 출력에 `NaN`이나 무한대가 있는지 확인합니다. 문제가 생기면 해당 프레임을 버리고 `ocr detector failed` 로그에 모델과 `stage=runtime`, `nonfinite_output`을 남깁니다. 동적 CPU 검출기의 비정상 출력만으로 정상인 고정 크기 QNN 세션을 닫지는 않습니다.

#### 모델 및 네이티브 라이브러리 검증

첫 인식 때 선택한 ONNX 파일을 APK에서 압축 해제 없이 메모리에 매핑합니다. 일본어 중심 사전에 없는 글자는 인식할 수 없습니다. [모델 변경 내역](../android/app/src/main/assets/ocr_v6_small/Model-Changes.txt)에 출처가 있습니다. JVM 테스트는 두 모델을 실행하며 `qa/s23u_story_half_translated_2026-12-30.png`가 있으면 두 번째 대사도 확인합니다.

Android Hybrid 5S는 RapidOCR 공식 FP32 모델 `ch_PP-OCRv5_det_mobile.onnx`를 그대로 사용합니다. Galaxy S23 Ultra에서 FP16 변환본의 `BatchNormalization`이 ARM64 CPU와 XNNPACK에서 `NaN`을 출력해 FP32로 교체했습니다. FP32 그래프는 QNN HTP의 FP16 가속과도 호환됩니다.

`android/test-release-assets.ps1`은 두 검출기의 크기와 [릴리스 해시](../scripts/release-inputs.sha256)를 플랫폼별로 확인합니다. Android의 인식기와 사전은 `ocr_v6_small/`에만 넣습니다.

| 검출기 경로 | 정밀도 | 바이트 | SHA-256 |
| --- | --- | ---: | --- |
| `android/app/src/main/assets/ocr_5s/det.onnx` | FP32 | 4,819,576 | `4D97C44A20D30A81AAD087D6A396B08F786C4635742AFC391F6621F5C6AE78AE` |
| `ocr_gpu/models_5s/det.onnx` | FP16 (Windows DirectML) | 2,394,845 | `8D410A2437A08E0EFF2435DF99A66E3409F6B62A7A3C0CF35CC22D2B35775390` |

[ONNX Runtime Android QNN 1.24.3 POM](https://repo.maven.apache.org/maven2/com/microsoft/onnxruntime/onnxruntime-android-qnn/1.24.3/onnxruntime-android-qnn-1.24.3.pom)에 맞춰 QNN 런타임 2.42.0을 사용합니다. arm64 전용 QNN AAR을 보완하기 위해 같은 버전의 일반 Android AAR에서 x86_64용 ORT 라이브러리 두 개만 가져옵니다. QNN 백엔드가 실제 파일을 열 수 있도록 설치 시 JNI 라이브러리를 추출합니다.

릴리스 검사는 ZIP 정렬과 모든 Android `.so`의 ELF `PT_LOAD` 16 KiB 정렬을 확인합니다. Hexagon V69·V73·V75·V79·V81용 DSP 프로그램은 4 KiB 정렬된 ELF32이므로 `assets/hexagon/*.bin`에 원본 그대로 보관합니다. 기기에서 그래프를 컴파일하는 `libQnnHtpPrepare.so`는 유지하고 구형 DSP와 V68은 제외합니다.

QNN 초기화 전에 SoC 제조사를 확인합니다. 제조사가 비어 있거나 불명이면 하드웨어와 보드 이름을 검사합니다. Qualcomm 기기로 확인되지 않으면 DSP 파일을 풀지 않고 CPU를 사용합니다. NPU 선택 시 앱 전용 코드 캐시의 파일 길이와 SHA-256을 빌드 시 생성한 `assets/qnn/hexagon.sha256`과 대조합니다. 파일이 없거나 손상되면 임시 파일을 검증한 뒤 원자적으로 교체합니다. FastRPC의 `DSP_LIBRARY_PATH`와 `ADSP_LIBRARY_PATH` 모두 검증한 캐시 디렉터리를 먼저 검색합니다.

자동 모드에서 같은 전체 화면을 두 번 이상 연속으로 읽고 글자가 없으면 재인식 간격을 최대 1.8초까지 늘립니다. 화면 변화와 팝업 확인은 평소 주기로 계속합니다. 새 화면, 스토리 대사, 영화 자막과 수동 스캔에는 이 대기를 적용하지 않습니다.

QNN 도입 전 측정한 로컬 디버그 APK는 118,920,001바이트, 변경 후 두 ABI를 포함한 디버그 APK는 131,084,393바이트였습니다. 증가량은 **12,164,392바이트**입니다. JNI 압축 방식 변경도 포함한 비교입니다. 설치 후에는 해당 ABI의 라이브러리와 NPU 사용 시 복원하는 DSP 파일을 저장할 공간이 추가로 필요합니다.

NDK 29의 `llvm-readelf -lW`로 아래 17개 라이브러리의 모든 `LOAD` 정렬 값이 `0x4000`임을 확인했습니다.

| ABI | 라이브러리 |
| --- | --- |
| arm64-v8a, x86_64 공통 (각 4개) | `libmadodra_android.so`, `libmlkit_google_ocr_pipeline.so`, `libonnxruntime.so`, `libonnxruntime4j_jni.so` |
| arm64-v8a 전용 (9개) | `libQnnGpu.so`, `libQnnSystem.so`, `libQnnHtp.so`, `libQnnHtpPrepare.so`, `libQnnHtpV69Stub.so`, `libQnnHtpV73Stub.so`, `libQnnHtpV75Stub.so`, `libQnnHtpV79Stub.so`, `libQnnHtpV81Stub.so` |

[에셋 검사](../android/test-release-assets.ps1)는 정상 APK 자산, Windows용 검출기를 잘못 넣은 경우, 네 파일을 각각 1바이트씩 변형한 경우를 검사합니다. DSP 매니페스트도 정상·누락·중복·크기·해시 오류 등 9가지 경우를 확인합니다.

### 단일 앱 오버레이 제외 검사

기기 진단에서 **단일 앱 오버레이 제외 실증 검사**를 누르면 화면 방향이 맞을 때까지 기다린 뒤 자홍색과 청록색 격자를 표시합니다. 화면이 켜져 있고 잠금이 풀렸으며 다른 앱 위에 표시할 권한이 있어야 합니다. 그리기 제출 후 화면 갱신을 두 번 기다립니다. 매번 마커 뷰가 창에 연결되어 있고 전체 영역이 잘리지 않으며 뷰의 불투명도가 99% 이상인지 확인합니다. 창 자체의 합성 불투명도는 79%입니다.

격자의 실제 화면 좌표를 기준으로 64개 칸의 중심을 ±2픽셀 범위에서 검사합니다. 화면 중앙 80%의 16×10개 표본 중 3개 이상에서 RGB 채널 하나라도 8 이상이면 화면 신호로 봅니다. 밝기가 충분한 두 프레임의 생성 시간과 수신 시간이 각각 64ms 이상 차이 나고 일치 점수가 모두 0일 때만 실시간 모드를 허용합니다. 점수 1~35는 판정 보류, 36 이상은 마커 포함으로 처리합니다. 어두운 프레임을 받으면 기존 표본을 버리고 처음부터 두 프레임을 다시 확인합니다. 검사 시작 후 6초 안에 확인하지 못하거나 표시 조건 불충족, 판정 보류 또는 마커 포함으로 판정되면 안전 모드로 전환합니다. 검사 도중 OCR과 번역을 시작하지 않습니다.

진단 결과에 판정 사유가 표시됩니다. `MadodraProbe` 로그 한 줄에는 판정 상태와 사유, 검출률, 캡처 및 화면 크기, 밝은 지점 수와 일치 점수만 기록합니다. 제한 시간 안에 판정하지 못하면 어두운 프레임을 받은 경우에는 `dark`, 그 외에는 `timeout`으로 표시합니다. `marker_hidden`은 격자 표시나 위치를 확인하지 못한 경우입니다.

`VERIFIED_EXCLUDED`는 두 프레임에서 마커가 검출되지 않았다는 실측 결과입니다. Android 공개 API로는 마커가 실제로 표시된 시점이나 시스템 알림 등이 마커를 가렸는지 확인할 수 없습니다. 공유 범위와 이후 모든 프레임의 제외 여부를 보장할 수 없습니다.

실시간 모드에서는 캡처한 매 프레임을 OCR에 넘기기 전에 조작 버튼의 실제 위치에서 세 점의 색과 모양, 주변 배경을 검사합니다. 버튼이 검출되거나 검사 위치를 확인할 수 없으면 해당 프레임을 버리고 실시간 모드를 해제합니다. 자막 창과 조작 창이 모두 빈 화면을 제출한 뒤에 안전 모드 캡처를 시작합니다. 버튼 자체가 가려지면 유입을 놓칠 수 있습니다. 회전, 크기 변경과 가시성 복귀 시 이전 작업을 취소하고 다시 검사합니다. 분할 화면의 위치는 확정할 수 없으므로 전체 화면 게임에서 사용하세요.

### Galaxy Note 10+ 확인 항목

- 기기 진단에서 모델, API, 컷아웃, 열 상태와 RAM을 확인하고 JNI 검사를 실행합니다.
- 터치 통과 시험을 시작하고 보라색 영역을 직접 누릅니다. 같은 앱의 시험 결과와 실제 게임의 터치 처리를 각각 확인합니다.
- 한 프레임 검사로 휘도와 비흑색 비율을 읽습니다. Android 12~13에서는 동의 후 5초 안에 게임으로 전환하세요. 결과는 진단 화면으로 돌아와 확인합니다. 검은 프레임만으로 보호 플래그를 확정할 수 없습니다.
- 가로 회전, 컷아웃 방향, 실제 게임의 스토리·나레이션·PvP, 정지 화면 UI 스캔, 오버레이 재인식과 터치 차단 여부를 확인합니다.
- 30분 이상 사용하며 게임 프레임, 발열, 배터리, 메모리와 알림 중지를 점검합니다. 보호 화면이나 오버레이 차단 설정을 우회하지 않습니다.

## 릴리스 준비

### 릴리스 서명과 패키징

아래 명령은 `android/`에서 실행합니다. v8.3.0은 `versionName = "8.3.0"`, `versionCode = 80300`입니다. 릴리스 APK와 앱 번들을 만들려면 빌드 프로세스의 환경 변수 `MADODRA_KEYSTORE_PATH`, `MADODRA_KEYSTORE_PASSWORD`, `MADODRA_KEY_ALIAS`, `MADODRA_KEY_PASSWORD`를 모두 설정하세요. 하나라도 비어 있거나 키스토어 파일이 없으면 패키징이 중단됩니다. 서명 없는 릴리스는 생성하지 않습니다. 디버그 빌드와 단위 테스트, lint는 서명 정보 없이 실행할 수 있습니다. 기존 앱과 같은 키를 사용하고 서명 정보는 저장소에 넣지 마세요.

```powershell
.\gradlew.bat --no-daemon testDebugUnitTest testReleaseUnitTest lintDebug lintRelease compileDebugAndroidTestKotlin assembleRelease
```

저장소 루트로 돌아와 [배포 준비 절차](#packaging)에 따라 `-ApkPath android/app/build/outputs/apk/release/app-release.apk`를 지정합니다. Windows ZIP과 Android APK 각각의 SHA-256과 파일명이 공백 두 칸으로 구분되어 하나의 `SHA256SUMS.txt`에 기록됩니다.

### 배포 입력 관리

1. [Windows 버전](../src/app/updater.h), [Android 버전과 코드](../android/app/build.gradle.kts), 태그, 파일명을 맞춥니다. 아래 `v8.3.0`은 이 소스의 예시입니다. 실제 공개 최신 버전은 Releases에서 확인합니다.
2. [입력 해시](../scripts/release-inputs.sha256)에서 실행 파일, OCR DLL, 모델, 사전, 장면 분류기, Fast 입력을 확인합니다. 모델을 교체하면 출처와 라이선스, 변경 내역을 검토하고 `Get-FileHash -Algorithm SHA256 -LiteralPath <파일>`로 검증한 행만 갱신합니다. 모바일 `ocr_v6_small`의 검출기·인식기·사전은 Windows `models_v6_small`과 동일합니다. Android 전용 5S 검출기는 별도 해시로 검증하고 Windows ZIP에서 제외합니다.
3. [공용 용어집](../android/app/src/main/assets/glossaries/madoka_exedra.txt)은 LF를 유지합니다. 패키징은 이 파일을 Windows 앱 루트와 Fast의 `glossaries/madoka_exedra.txt`에 넣습니다. `fast/glossaries/madoka_exedra.txt`의 고정 해시와 APK 안의 사본을 대조하세요. 항목 수 변경 시 진단과 테스트의 기대값도 확인합니다. [공유 사례](../tests/glossary_cases.txt)로 C++과 [Python 매처](../scripts/portable_glossary.py)의 긴 용어 우선순위와 가나 경계를 확인합니다.
4. [공용 검증 스크립트](../scripts/release-common.ps1)가 ZIP 파일 목록, README 이미지, APK의 서명·ABI·자산을 검사합니다. ZIP에는 루트 안내서와 스크린샷이 포함됩니다. 추가 문서는 GitHub 저장소에서 읽습니다.

<a id="packaging"></a>

### Windows ZIP과 Android APK 배포 준비 (개발자용)

저장소 루트에서 [패키징](../scripts/package-release.ps1) 후 [배포 검증](../scripts/verify-release.ps1)을 실행하세요.

Windows x64 PowerShell 7에서 검증된 빌드와 별도 Fast 폴더를 준비하세요. `scripts/release-inputs.sha256`에는 배포할 로컬 파일과 해시가 고정되어 있습니다. 새 빌드나 모델로 교체할 때는 검증 후 해당 행을 갱신하세요. `-CrtDir`에는 VS 2022의 `VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT`를 지정할 수 있습니다. 첫 실행은 Python 및 휠을 `build/release-cache/`에 내려받습니다.

```powershell
./scripts/package-release.ps1 -Version v8.3.0 -FastDir $env:FAST_DIR -ApkPath android/app/build/outputs/apk/release/app-release.apk
./scripts/verify-release.ps1 -ZipPath dist/MadodraOverlay-v8.3.0-win64.zip -ApkPath dist/MadodraOverlay-v8.3.0-android.apk -ModelPath $env:MODEL_PATH -CudaBin $env:CUDA_BIN
```

예시의 `FAST_DIR`, `MODEL_PATH`, `CUDA_BIN`에는 각각 Fast 폴더, 0.8B GGUF 파일, CUDA 13 DLL 폴더 경로를 설정합니다. 패키징은 `build/MadodraOverlay.exe`와 서명한 APK를 사용합니다. 검증하려면 같은 버전의 ZIP과 APK, `SHA256SUMS.txt`가 같은 폴더에 있어야 합니다. Android Build Tools 35.0.1의 `apksigner`, `aapt2`, `zipalign`으로 서명 인증서와 앱 정보, 정렬을 확인합니다. 체크섬은 ZIP, APK 순서로 BOM 없는 UTF-8과 LF 줄바꿈으로 기록합니다. `dist/`의 세 파일을 함께 배포하세요.

검증에는 VS x64 `dumpbin.exe`, 대화형 Windows 데스크톱, CUDA 13 호환 NVIDIA GPU와 드라이버, 세 모델과 CUDA DLL, 임시 공간 약 9 GB, 비어 있는 18082 포트가 필요합니다. 2B와 8B 경로는 `-Model2Path`, `-Model8Path`로 지정할 수 있습니다. 임시 폴더에서 ZIP 내용과 종속성, 설정 화면, 실제 GPU OCR, 설치 전후 실행기와 용어집 경로, GPU 자동 선택 및 일본어→한국어 번역을 확인합니다. 2B와 0.8B 드래프트 조합(K=5)은 실행기 검증용이며 설정 창에서는 8B에만 드래프트를 적용합니다.

## Windows 설정과 동작

<a id="pc-specs"></a>

### Windows 시스템 요구 사양 (추정)

#### 외부 번역 API / 원격 서버

게임과 OCR은 이 PC에서 실행하고 번역은 [외부 API / 서버](#external-api)에 맡깁니다. 게임을 원활하게 실행할 수 있다면 전용 VRAM 4 GB급 외장 GPU나 Radeon 780M급 고성능 내장 GPU에서도 사용할 수 있습니다.

| 항목 | 예상 사양 |
| --- | --- |
| 로컬 번역 모델 VRAM | **0 GB** |
| 네트워크와 계정 | PFN PLaMo API, Azure 번역(F0), Google Cloud Translation(v2 Basic), DeepL API, OpenAI 호환(OpenRouter 등)은 인터넷 연결과 해당 서비스의 API 키가 필요합니다. 원격 PLaMo-3는 다른 PC의 `llama.cpp` 등 호환 서버에 연결합니다. |
| 게임 외 추가 OCR 메모리 | DirectML OCR 약 0.2~0.3 GB(경량 모델 기준), Windows OCR은 전용 VRAM 0 GB |
| 시스템 RAM | 8~16 GB |
| 앱 저장 공간 | 약 0.3~0.4 GB. 수 GB의 번역 모델을 내려받을 필요가 없습니다. |

#### 로컬 번역 서버

아래 표는 **로컬 번역 서버**와 OCR, 게임을 함께 실행할 때의 권장 사양입니다. 수치는 자체 측정 VRAM과 속도를 바탕으로 한 **추정치**이며, 게임 해상도(1080p/4K)와 그래픽 옵션·드라이버에 따라 달라질 수 있습니다.

| 항목 | 최소 사양 (추정 · `0.8B`) | 권장 사양 (추정 · `2B`) | 최고 품질 권장 (추정 · `8B + 0.8B`) |
| --- | --- | --- | --- |
| **OS** | Windows 10 (2004 이상) / Windows 11 64-bit | Windows 10 / 11 64-bit | Windows 10 / 11 64-bit |
| **GPU** | NVIDIA GTX 16 시리즈 / RTX 2060 이상 (`sm_75`+) 또는 Vulkan 지원 AMD/Intel GPU | NVIDIA RTX 3060 / 4060 / 3060 Ti 이상 (`sm_86`+) 또는 동급 AMD RX 6600 / 7600 이상 | NVIDIA RTX 3060 12GB / 4070 / 5070 이상 (`sm_86`+) |
| **전용 VRAM** | **4~6 GB** 이상 *(4 GB급은 1080p + 게임 옵션 하향 권장)* | **8~10 GB** 이상 | **12~16 GB** 이상 |
| **시스템 RAM** | 16 GB 이상 | 16~32 GB | 32 GB 권장 |
| **저장 공간** | 약 1.5 GB *(앱 + `0.8B` 모델 + 런타임)* | 약 3 GB *(앱 + `2B` 모델 + 런타임)* | 약 7 GB *(앱 + `8B`·`0.8B` 모델 + 런타임)* |
| **예상 엔진 VRAM (4K 4슬롯)** | 약 0.9 GB (`0.8B`) + OCR | 약 2.4~3.0 GB (`2B` / `2B K=5`) + OCR | 약 6.3~6.9 GB (`8B` / `8B K=7`) + OCR (~0.8 GB) |

- **GPU 드라이버** — NVIDIA Fast 엔진은 CUDA 13.0 이상을 지원하는 최신 드라이버가 필요합니다. 미지원 GPU(AMD·Intel·GTX 10 시리즈 이하)는 원클릭 설치에서 `llama.cpp` Vulkan 백엔드를 자동으로 안내합니다.
- **권장 조합** — 일반적인 게이밍 PC(VRAM 8 GB급)에서는 속도와 번역 품질 균형이 좋은 **`2B` 모델 + GPU OCR (`v6 Medium` 또는 `Hybrid 5S`)** 조합을, VRAM 12 GB 이상에서는 **`8B` (+ `0.8B` 추측 디코딩) + GPU OCR (`v6M`)** 조합을 추천합니다.

<a id="pc-setup"></a>

### 모델·런타임 원클릭 설치

GitHub Releases에서 `MadodraOverlay-v8.3.0-win64.zip`을 받아 쓰기 가능한 폴더에 **전체 압축을 풀고** `MadodraOverlay.exe`를 실행하세요. Fast는 경로에 `%`가 있으면 시작하지 않습니다. 배포본에는 OCR 모델, 용어집, Fast 엔진과 전용 Python이 포함됩니다. 시스템 Python이나 pip는 필요 없습니다.

| 제어 및 설정 화면 | 모델·런타임 원클릭 설치 화면 |
| --- | --- |
| ![제어 및 설정 예시(v8.1.0)](screenshots/06_settings.png) | ![모델·런타임 원클릭 설치](screenshots/07_setup.png) |

위 설정 화면은 v8.1.0 예시라 자동 UI 스캔이 꺼져 있습니다. 최신 버전에서는 **스토리 자동 번역**, **좌상단 에피소드 제목 포함**, **자동 UI 스캔**이 기본으로 모두 켜져 있습니다.

> **CUDA Toolkit을 따로 설치할 필요는 없습니다.** NVIDIA 그래픽 드라이버만 CUDA 13.0 이상을 지원하는 최신 버전으로 유지해 두시면, 원클릭 설치 창의 **`CUDA 13 런타임 DLL 설치 (미설치 시)`** 체크박스 한 번으로 필요한 DLL 3종(`cudart64_13.dll`, `cublas64_13.dll`, `cublasLt64_13.dll`)만 공식 배포처에서 자동 설치됩니다. 이미 PC에 설치되어 있으면 자동으로 체크 해제(0 MB)됩니다.

앱은 VC++ 런타임을 정적으로 링크합니다(/MT). GPU OCR에 필요한 x64 `msvcp140.dll`, `msvcp140_1.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`은 `ocr_gpu/`에, Python용 VCRUNTIME 두 파일은 전용 Python 폴더에 들어 있습니다. 별도 VC++ 설치는 필요 없습니다. OCR DLL이 누락되면 압축을 다시 풀거나 [Microsoft VC++ 재배포 가능 패키지(x64)](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist)를 확인하세요.

외부 API를 사용하거나 번역 서버가 이미 있다면 로컬 모델 설치를 건너뛰세요. 설치 창은 설정에서 직접 열 때만 표시됩니다.

1. **제어 및 설정**에서 **`로컬 원클릭 설치...`**를 누르세요. 감지된 GPU, 전용 VRAM, CUDA 지원 여부와 권장 서버(`PLaMo-3 Fast (CUDA)` 또는 `llama.cpp (Vulkan)`)가 자동 표시됩니다.
2. 번역 모델을 고르세요. 전용 VRAM이 10 GiB 이상이면 **8B**, 6 GiB 이상 10 GiB 미만이면 **2B**, 6 GiB 미만이면 **0.8B**를 권장합니다. 모델 파일은 각각 약 5.28 GB, 1.81 GB, 0.57 GB입니다. Fast에서 8B를 쓰고 VRAM이 12 GiB 이상이면 추측 디코딩용 **`0.8B 드래프트 함께 설치`**를 선택해 번역 속도를 크게 높일 수 있습니다.
3. NVIDIA GPU인데 CUDA DLL이 미설치 상태라면 **`CUDA 13 런타임 DLL 설치 (미설치 시)`**가 자동으로 체크됩니다. (AMD/Intel·구형 GPU는 `llama.cpp (Vulkan)` 서버 설치가 자동 체크됩니다.)
4. **공식 Hugging Face**와 **PLaMo Community License**를 확인하고([런타임의 별도 약관](../THIRD_PARTY_LICENSES.md) 포함) **`공식 배포처 다운로드 및 라이선스 확인 동의`**를 체크한 뒤 **`설치 및 적용`**을 누르세요. 모델이나 설치 옵션을 바꾸면 동의가 초기화됩니다.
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

### 처음 실행하기

1. 게임에서 일본어를 선택하고 창 모드 또는 테두리 없는 전체 화면으로 실행하세요.
2. **MadodraOverlay.exe**를 실행하세요. 로컬 서버에서 **앱 실행 시 서버 자동 시작**을 켠 경우에만 설정 창을 열지 않고 트레이에서 시작합니다. 외부 번역 모드에서는 로컬 서버 자동 시작 설정과 관계없이 **제어 및 설정**이 열립니다. 실행 중에는 바로가기를 다시 실행하거나 화면 왼쪽 위 별이나 트레이 아이콘을 클릭해 설정 창을 열 수 있습니다.
3. 로컬 서버 상태가 ‘중지됨’이면 **서버 시작**을 누르세요. 다음에도 자동으로 시작하려면 **앱 실행 시 서버 자동 시작**을 켜세요.
4. 새로 설치하면 **빠른 제어**의 **스토리 자동 번역**, **좌상단 에피소드 제목 포함**, **자동 UI 스캔**이 모두 기본으로 켜집니다. 설정 창을 닫고 게임으로 돌아가 단축키 없이 대사와 에피소드 제목, 메뉴·전투 UI가 번역되는지 확인하세요. 현재 화면만 다시 읽으려면 **Alt+T**를 누르세요.

창 오른쪽 위 **×**를 눌러도 트레이에서 계속 작동합니다. 왼쪽 위 별(`✦`)을 펼쳐 **캡처**를 누르면(또는 트레이 메뉴의 **오버레이 포함 캡처**) 캡처 제외(`WDA`)를 끄지 않고도 현재 번역 오버레이가 합성된 PNG 스크린샷이 `screenshots/` 폴더에 저장됩니다. 앱을 끝내려면 설정 또는 트레이 메뉴의 **완전 종료**를 사용하세요.

### 자동 업데이트 알림 및 원클릭 업데이트

앱을 실행하면 백그라운드에서 [GitHub Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)의 최신 정식 버전을 한 번 확인합니다. 오프라인에서는 알림 없이 넘어갑니다. 새 버전이 있으면 설정 창 하단과 트레이 메뉴에 버전 번호가 표시됩니다.

**업데이트 확인 → 지금 업데이트**를 선택하세요. 새 버전 알림이 보이면 버전 번호를 눌러도 같은 창이 열립니다. 아래 버전과 변경 사항은 예시입니다.

![업데이트 창에서 현재 버전과 최신 버전, 변경 사항을 확인하고 지금 업데이트를 선택하는 예시](screenshots/08_update.png)

앱이 공식 GitHub 릴리스 ZIP을 내려받고 `SHA256SUMS.txt`에 기록된 SHA-256 값과 일치하는지 확인합니다. 검증을 통과하면 앱이 관리하는 서버를 종료하고 파일을 교체한 뒤 자동으로 다시 시작합니다. 새 버전이 시작되지 않으면 이전 버전으로 자동 복구합니다.

**업데이트 후에도 다음 항목은 유지됩니다.**

- 설정과 번역 캐시(`config.json`, `cache.json`), 스크린샷(`screenshots/`), 로그(`logs/`)
- 번역 모델(`models/`), CUDA 런타임(`runtime/cuda13/`), Vulkan 서버(`runtime/llama-vulkan/`)
- 두 기본 용어집에 직접 추가한 원문과 번역, 해당 항목의 분류. 같은 원문의 번역이 다르면 새 공식 번역을 적용하고 이전 번역은 각 용어집 옆의 `madoka_exedra.conflicts.txt`에 백업합니다.

### 문제 신고용 로그

문제를 재현한 뒤 설정 창 아래쪽이나 트레이 메뉴에서 **로그 폴더 열기**를 누르세요. 문제가 발생한 시각과 함께 실행 파일 옆 `logs` 폴더의 `overlay.log`를 첨부하세요. 이전 기록은 `overlay.prev.log`에 남습니다. 각 파일은 최대 1 MiB이며 원문과 번역문은 기록하지 않습니다.

앱에서 시작한 번역 서버에 문제가 있으면 `server.log`도 확인하세요. 서버를 다시 시작하면 직전 기록은 `server.prev.log`로 이동합니다. 서버 출력에는 파일 경로나 입력 내용이 포함될 수 있으니 공유 전에 민감한 부분을 지우세요.

### 단축키

| 단축키 | 기능 |
|---|---|
| Alt+S | 스토리 자동 번역 전환 (기본 켜짐) |
| Alt+T | 전체 화면을 한 번 번역하거나 스캔 취소 |
| Alt+A | 자동 UI 스캔 전환 (기본 켜짐) |
| Alt+R | 화자·대사·선택지 영역 조정. Tab 또는 겹친 곳을 클릭해 대상을 선택하고 모서리로 크기를 바꾸고 Enter 또는 Alt+R로 저장 |
| Esc | 영역 조정 취소 또는 표시 중인 UI 번역 닫기 |
| Alt+H | 오버레이 숨기기·표시 |
| Alt+O | 스토리 일본어 원문 함께 표시 |
| Alt+G | 용어집 빠른 추가 |

### 번역과 설정

- **외관과 동작 → OCR 엔진**에서 − / +로 GPU 자동, 장치별 GPU, Windows OCR (CPU)를 선택합니다. 자동은 보조 외장 GPU를 우선하며 장치가 하나면 해당 GPU를 씁니다. 첫 준비에는 수 초가 걸립니다. 설정은 즉시 저장되고 엔진은 백그라운드에서 교체됩니다. `ocr_gpu`의 DLL이나 모델이 없거나 초기화가 실패하면 Windows OCR로 전환합니다.
- **외관과 동작 → OCR 모델**에서 − / +로 자동, v6 Medium, Hybrid 5S, v6 Small, v5 Mobile을 선택합니다. `config.json`의 `ocr_model` 값은 각각 `auto`, `v6m`, `5s`, `v6s`, `v5`입니다. 기존 설정에 이 항목이 없으면 자동입니다.
- 자동은 전용 메모리가 8,192 MiB 이상인 GPU에서 v6M, 그보다 작은 GPU에서 5S, ONNX CPU에서 v5를 사용합니다. 모델 파일이 없거나 초기화에 실패하면 같은 장치에서 v5를 시도하고, 이마저 실패하면 Windows OCR로 전환합니다. Windows OCR에는 별도 모델 선택이 적용되지 않습니다. 모델 이름 옆의 표시는 현재 실행 중인 모델입니다.
- `config.json`의 `ocr_backend`에는 `auto`, `winrt`, `gpu:NVIDIA GeForce RTX 3060`, `gpu#1`처럼 실제 이름이나 DXGI 인덱스를 지정할 수 있습니다. ONNX CPU 실행은 `cpu`로 지정합니다. 다른 PC로 옮길 때 실행 파일과 함께 `ocr_gpu` 폴더 전체를 복사하세요.
- **대사 갱신** 시 첫 글자나 화자 이름이 교체되면 다음 화면 확인 시점에 이전 자막을 지웁니다. 같은 대사가 이어지면 번역을 유지합니다. 비어 있는지 불확실하면 70ms 후 다시 확인합니다. 게임에 포커스가 있으면 기본 확인 간격은 25ms입니다. 기존 100ms 기본값도 같은 방식으로 처리하며 설정 파일을 덮어쓰지 않습니다.
- **스토리 표시**는 중앙 내레이션과 하단 키 안내를 지원합니다. 키 안내는 정해진 한국어 문구와 UI 캐시를 사용합니다. 화자 이름은 장식 안에 맞추며 대사 기본 글자 크기는 이전보다 13% 작습니다.
- **대사 입력 대기 시간**은 기본 210ms입니다. 줄바꿈 중 잠깐 멈춘 문장을 먼저 번역하지 않도록 마지막 글자 영역 변화부터 시간을 잽니다. 오른쪽 아래 진행 표시(✦)가 보이면 35ms 이상 안정된 시점에 바로 인식합니다. 기존 `config.json`의 값은 유지합니다. 이전 기본값 150ms를 사용 중이라면 앱을 종료하고 `"debounce_ms": 210`으로 변경한 뒤 다시 실행하세요.
- **흰색 화면 전환** 중에는 기존 번역을 숨기고 인식과 번역을 일시 중지합니다. 상하단을 제외한 표본 중 92% 이상이 밝기 242 이상일 때 적용합니다. 전투 상단 스킬명이 잠시 잘려도 같은 위치에서 이전 이름의 접두어나 짧은 일부만 인식되면 기존 전체 번역을 유지합니다.
- **이름 보정**은 용어집의 일본어 원문을 사용합니다. 화자와 짧은 UI 이름은 한 글자 차이의 후보가 하나일 때 보정합니다. 문장 안에서는 용어집에 있는 가나 이형 표기와 확인된 이름 오인식만 바꿉니다. 앱에서 용어를 추가하면 다음 인식부터 보정에 반영됩니다.
- **하단 키 안내**는 키와 마우스 그림을 남기고 일본어 문구만 번역합니다. 다른 창에서도 표시를 유지하더라도 게임이나 오버레이에 포커스가 있을 때만 Esc를 등록합니다.
- **OCR 장치 상태**는 설정 창과 트레이 메뉴에서 확인할 수 있습니다. 엔진을 빠르게 전환하면 마지막 선택 후 약 300ms 뒤 준비를 시작합니다. 일시적인 오류는 재시도하고, 장치 연결이 끊어지거나 같은 모드에서 오류가 세 번 연속 발생하면 Windows OCR로 전환합니다.

- **스토리**에서 대사나 화자 이름이 인식되면 왼쪽 위 에피소드 제목을 확인합니다. 제목은 영역 변화가 없으면 OCR을 생략합니다. 위아래에 깊은 검은 띠가 있는 동영상은 하단 자막만 인식합니다. 하단만 검은 시네마틱은 화자와 대사 위치를 화면 높이의 6.1%만큼 올립니다. 선택지 번역을 켜면 두 버튼이 있는 PC 확인창을 인식합니다. 위치가 다르면 Alt+R로 맞춰 주세요.
- **자동 UI 스캔**은 일반 메뉴가 115ms, 지도 말풍선이 165ms 동안 안정되면 시작합니다. 배너와 빈 결과 재시도는 170ms를 기다립니다. 일반적인 재스캔 간격은 900ms입니다. 가챠 배경 영상과 배너 전환을 구분하고, 파티 번호처럼 일부만 달라지면 새 번역이 준비될 때 바꿉니다. 메뉴나 명령 화면에서 표시 중인 항목의 절반 이상이 동시에 바뀌면 이전 번역을 먼저 지웁니다. 흰 전환 화면에서도 왼쪽 위 보상 알림은 읽습니다. **Alt+T**로 표시한 번역은 Esc 또는 Alt+T로 닫습니다.
- **전체 UI**는 GPU 모드에서 원본 프레임을 전달하고 동일한 인식 입력을 재사용합니다. Windows OCR은 4K 화면을 1080p로 줄인 뒤 작거나 흐린 글자를 원본에서 다시 확인합니다. 두 모드 모두 캐시에서 찾은 번역부터 표시합니다. 같은 문구는 한 번만 요청하고 서버 슬롯 수에 맞춰 최대 4개까지 동시에 처리합니다. 번역 요청은 건당 로컬 12초, 외부 18초로 제한합니다. 외부 서버 오류로 남은 요청을 중단해도 화면이 그대로라면 완료된 UI 번역을 캐시에 저장하고 수동 스캔에서도 계속 표시합니다. 화면이 바뀌거나 스캔을 취소하면 검증되지 않은 결과는 버립니다.
- **외관과 동작**에서 글꼴, 크기 80~150%, 배경 불투명도를 조절해 미리 볼 수 있습니다. 설정은 실행 파일 옆 `config.json`에 바로 저장됩니다. 기본값 복원은 표시 영역과 번역 동작을 초기화하며 용어집과 캐시는 보존합니다.
- **용어집과 캐시**에서 원문과 번역을 각각 511자 이내로 입력하고 추가하세요. 같은 원문은 중복 등록하지 않습니다. **Fast**는 앱 폴더 안에서 실행할 때 해당 `plamo3-madoka.cmd` 폴더의 `glossaries\madoka_exedra.txt`를 우선합니다. 기존 외부 Fast 실행기와 **Vulkan**은 앱 폴더의 `glossaries\madoka_exedra.txt`를 우선합니다. 한쪽에만 파일이 있으면 그 파일을 사용합니다. Fast를 시작할 때는 앱에서 선택한 파일을 마지막 `--glossary` 인자로 전달합니다. 두 위치에 모두 파일이 없으면 Fast 시작 시 앱 폴더에 빈 용어집을 만듭니다.
- 관리 서버가 실행 중일 때는 **용어집 파일 열기**와 용어 추가가 현재 서버의 파일을 사용합니다. 다음 실행에 사용할 서버를 바꾼 경우 현재 서버를 중지하면 새 설정에 맞는 용어집으로 전환합니다.
- 앱이 실행한 **Vulkan** 서버에는 현재 요청에 등장한 용어만 [PLaMo의 공식 용어집 옵션](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF#specifying-terms-with-a-glossary)인 `chat_template_kwargs.glossary`로 보냅니다. 긴 용어 안에서만 발견된 짧은 용어는 제외합니다. 앱에서 추가한 용어는 다음 새 번역부터 사용합니다. **Fast**는 실행기가 지정한 용어집을 서버 시작 시 읽습니다. 직접 실행한 로컬 서버에는 앱이 용어집을 보내지 않습니다.
- 기존 결과까지 다시 번역하려면 **번역 캐시 비우기**를 누르고 0.25~4초 안에 다시 눌러 확인하세요. 창을 벗어나면 취소됩니다. 읽기 오류가 발생하면 저장을 중단하며 손상된 파일은 `.corrupt` 사본을 남긴 뒤 초기화합니다. `cache.json`에는 원문과 번역이 최대 2만 건 저장됩니다.

<a id="external-api"></a>

### 외부 API / 서버

**제어 및 설정 → 외부 API / 서버...**를 열고 번역 서비스를 선택하세요. 아래 예시는 **OpenAI 호환**을 선택하고 API 키를 입력하기 전의 화면입니다.

![OpenAI 호환을 선택한 외부 번역 설정 창. OpenRouter 주소와 Qwen 모델이 표시되고 API 키는 비어 있습니다.](screenshots/09_external.png)

#### 서비스별 입력 방법

> 아래 요금과 체험 기간은 v8.3.0 안내에 실린 예시입니다. 실제 사용 전에는 해당 서비스의 공식 페이지에서 현재 조건을 확인하세요.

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

#### 전송 내용과 키 보관

- OCR은 이 PC에서 실행됩니다. 외부 번역 시 선택한 서비스로 번역할 문장이 전송되며 사용료가 발생할 수 있습니다. Azure와 Google에는 현재 문장만, DeepL에는 스토리의 이전 일본어 대사도 보냅니다.
- OpenAI 호환과 원격 PLaMo-3는 스토리 번역에 최근 대사와 번역을 기본 4턴까지 포함합니다. 두 서비스와 앱에서 실행한 Vulkan 서버는 일치하는 용어를 번역 프롬프트에도 넣습니다. PFN PLaMo API에도 스토리 문맥과 일치하는 용어를 보냅니다.
- API 키는 Windows DPAPI로 암호화하고 선택한 서비스와 서버 주소(프로토콜·호스트·포트)에 묶어 저장합니다. 서비스, 서버 주소 또는 Windows 계정이 바뀌면 키를 다시 입력하세요.
- 공개 서버에는 **HTTPS**가 필요합니다. 앱은 TLS 1.2 이상과 Windows 인증서 검증을 사용하며 리디렉션을 따르지 않습니다. HTTP는 루프백과 허용된 사설망·Tailscale IP에서만 사용할 수 있습니다. HTTP에서는 키와 대사가 암호화되지 않으므로 신뢰하는 네트워크에서만 사용하세요.
- 번역 캐시는 로컬과 외부 서비스·서버 주소·요청 경로·모델·Azure 리전별로 구분됩니다. 인증 오류, 잘못된 경로, 일일 할당량 초과, 크레딧 부족이 발생하면 설정을 변경할 때까지 번역을 중지합니다. 분당 요청 한도나 일시적 통신 오류는 2초부터 최대 30초까지 간격을 늘려 재시도합니다. 응답이 비었거나 잘리면 한 번만 재시도합니다.
- Azure의 요청당 50,000 UTF-16 코드 단위, Google의 요청당 JSON 본문 100,000바이트를 초과하면 전송하지 않습니다. 길이 초과나 Azure의 잘못된 입력 오류가 발생하면 원문이 바뀔 때까지 기다립니다.
- 저장된 서비스나 리전이 잘못된 경우 앱은 번역과 설정 저장을 중지하고 기존 설정 파일을 보존합니다. **외부 API / 서버**를 열어 서비스를 다시 선택하거나 리전을 수정한 뒤 **저장 및 적용**을 누르세요.

### 서버와 고급 옵션

- 로컬 번역 서버는 `http://127.0.0.1:18082`만 지원합니다. 8080과 8081을 비롯한 다른 포트는 연결 전에 차단됩니다. 앱은 직접 시작한 서버만 중지하거나 종료 시 정리합니다. 원클릭 설치 전에도 앱 옆의 Fast 실행기와 해당 용어집을 우선하며 실행기가 없는 경우에만 기존 외부 설치를 찾습니다. 모델과 런타임을 받으려면 **설치 및 적용**을 먼저 완료하세요.
- Fast의 기본 실행 인자는 `--port 18082 --slots 4 --max-ctx 4096`입니다. `config.json`의 `server_slots`(1~8), `server_ctx`로 조정하세요. Vulkan은 `--host 127.0.0.1 --port 18082`, `-ngl 99 --ctx-size 4096 --parallel 4`로 실행합니다. 슬롯이나 문맥 길이를 늘리면 GPU 메모리 사용량이 증가할 수 있습니다.
- 이전 버전에서 다른 포트를 지정했다면 앱을 종료한 뒤 `config.json`의 `endpoint`를 `http://127.0.0.1:18082`로, `managed_port`를 `18082`로 변경하고 서버 설정도 맞추세요. `--endpoint`와 `--port`에도 같은 제한이 적용되며, 지정하면 저장된 외부 설정을 유지한 채 이번 실행에만 로컬 서버를 사용합니다.
- 고급 설정은 앱 종료 후 `config.json`에서 수정할 수 있습니다. `speaker`, `dialogue`, `choices`, `episode_title`은 16:9 화면 기준 왼쪽·위·너비·높이의 비율입니다. `alt_keys` 기본 순서는 STRHOGA입니다. `titles`는 세로줄로 구분한 창 제목 부분 일치 목록이고 `class`는 창 클래스입니다.
- OCR은 화면에 보이는 픽셀을 읽으므로 다른 창이 게임을 가리면 결과가 달라집니다. 다른 창에서도 표시 유지를 켜면 해당 위치를 계속 읽습니다. Windows 캡처 제외 기능의 동작은 녹화 도구와 환경에 따라 달라질 수 있습니다.

<a id="android-runtime"></a>

## Android 실행과 진단

### 처음 사용하기

1. **권한 허용**에서 **다른 앱 위에 표시 허용**을 누릅니다. Android 13 이상에서는 알림을 권장합니다. 알림만 거부하면 카드가 열린 채로 남지만 번역은 시작할 수 있습니다.
2. **번역 서버**를 선택하고 주소와 필요한 키를 입력한 뒤 **저장 및 연결 테스트**를 누릅니다. 원격 PLaMo-3는 루프백 주소를 PC의 LAN 또는 Tailscale 주소로 바꿉니다. 사설망 HTTP는 평문이므로 키나 민감한 정보가 있으면 HTTPS를 쓰세요. 저장 키는 작업 스레드에서 복호화를 확인하며 읽지 못하면 카드를 열고 교체·삭제를 안내합니다.
3. **게임 번역 시작**에서 **▶ 번역 시작하기**를 누르고 화면 공유를 허용합니다. Android 14 QPR2 이상 등 단일 앱 공유를 지원하면 게임 하나만 선택합니다.

**고급 설정**에서 개인 용어를 한 줄에 하나씩 `원문 => 번역` 형식으로 추가한 뒤 **고급 설정 저장**을 누릅니다. **기기 진단 및 연결 테스트**에서 서버를 확인할 수 있습니다. Azure 검사는 한 글자를 번역합니다. OpenRouter 검사는 키 메타데이터만 확인합니다.

### 게임 내 조작

1. Android 14 이상에서 **실시간 원본 치환 (단일 앱 공유)**은 기본으로 켜져 있습니다. 제외 검사에 통과하면 **자동** 모드에서 대사·나레이션과 메뉴·전투 UI를 장면에 따라 번역합니다. 대사만 보려면 **스토리**를 누르세요. 모드를 바꿔도 제외 검사를 반복하지 않습니다. Android 12~13, 전체 화면 공유, 확인 실패 시 스토리 자막과 수동 UI 스캔을 사용합니다.
2. **UI 스캔**(실시간 모드에서는 **1회 스캔**)은 누를 때마다 두 오버레이가 빈 화면을 그린 뒤 한 프레임을 읽습니다. Android 12 이상에서 기본으로 원본 위치에 주변 배경색과 맞춘 번역을 표시합니다. 결과가 떠 있어도 **UI 스캔**을 한 번 누르면 바로 다시 읽습니다. **지우기**로 결과를 지웁니다.
3. 수동 스캔 결과가 보이는 동안 약 0.45초마다 번역과 버튼을 제외한 화면 일부의 밝기를 비교합니다. 목록 이동이나 화면 전환이 감지되면 결과만 지우고 다음 입력을 기다립니다. 이 비교로 OCR이나 번역 요청을 시작하지 않습니다. 애니메이션에 반응하거나 가려진 부분의 변화는 놓칠 수 있습니다. 회전, 크기 또는 가시성 변경 시 진행 중인 스캔과 표시된 결과를 닫고 제외 확인 결과에 따라 자동 또는 스토리 모드로 복귀합니다.
4. 숨김은 분석을 일시 중지합니다. 공유를 끝내려면 앱에서 **■ 번역 중지**를 누르거나 알림에서 중지하세요. 설정 변경과 키 삭제는 다음 공유부터 반영됩니다. 번역 캐시와 문맥은 공유 세션의 메모리에만 보관합니다.

왼쪽 위의 반투명 버튼은 지름 22dp의 원 안에 색 점 세 개만 표시합니다. 터치 영역은 32dp입니다. 누르면 현재 모드가 강조된 제어 메뉴가 열리고, 항목을 선택하거나 4초가 지나면 접힙니다. 버튼을 끌어 위치를 옮기거나 길게 누른 뒤 떼어 왼쪽 위로 되돌릴 수 있습니다.

캡처 영상은 짧은 쪽을 최대 720픽셀로 맞춥니다. 2316×1080 화면에서는 1544×720입니다. 각 캡처 표면에 8Hz를 요청하며 실제 합성 주기는 기기에 따라 달라집니다. 정상 온도에서 앱은 스토리와 영상 자막을 160ms, 자동 모드의 UI를 200~300ms 간격으로 확인합니다. 메뉴 전체는 약 0.4초 동안 화면이 안정된 뒤 읽습니다. 메뉴가 그대로이거나 검은 화면이 이어지면 1초마다 두 단계로 확인 간격을 늘립니다. 정상 온도에서 정지 메뉴는 최대 400ms, 스토리의 검은 화면은 최대 240ms입니다. 기기 발열 상태에 따라 최소 간격은 250ms, 400ms, 1초로 늘어납니다.

오프닝 영상에서는 하단 검은 띠의 빈 좌우 여백을 줄이고, 전체 화면 영상에서는 하단 중앙의 어두운 자막 상자 안쪽만 읽습니다. 자막 밖의 움직임은 무시합니다. 글자가 한 번 더 확인되면 두 배로 확대하고 위아래 여백을 넣어 흰 바탕에 어두운 글자로 먼저 읽습니다. 일본어가 없거나 신뢰도·위치·크기가 기준에 미달하면 원래 명암으로 한 번 더 읽고 결과를 비교합니다.

`adb logcat -s MadodraCapture:D`에서 영화 자막은 선택한 명암, 인식 줄 수, 최상위 상자의 좌표와 신뢰도, 일본어 여부와 글자 수를 확인할 수 있습니다. `requests`는 코어가 번역기에 넘긴 건수입니다. `replace`와 `captions`는 번역 응답을 받기 전의 값이므로 요청이 있으면 아직 자막이 없는 것이 정상입니다. 요청이 없어도 캐시에서 자막을 찾으면 `captions`가 양수입니다.

네트워크와 요청 한도 오류는 2초부터 최대 30초까지 대기 시간을 늘립니다. 같은 입력의 형식 오류는 다시 보내지 않으며 서버 응답 형식 오류는 2초 뒤 한 번만 재시도합니다. 인증, 할당량, 서버 경로 오류가 발생하면 공유가 중지됩니다. 설정을 확인하고 공유를 다시 시작하세요. ML Kit OCR이 8초 안에 끝나지 않아도 공유를 중지합니다.

화면 이미지는 로컬에서 처리합니다. 일본어 OCR 텍스트, 일치 용어와 문맥은 설정한 서버로 전송될 수 있습니다. 전체 화면 공유 중에는 다른 앱의 내용도 인식할 수 있습니다. 결제, 계정, 개인 메시지 화면을 열기 전에 공유를 중지하세요.

### PFN PLaMo API

2단계에서 **PFN PLaMo API**를 선택하고 API 키를 입력한 뒤 **저장 및 연결 테스트**를 누르세요. 기본 주소는 `https://api.platform.preferredai.jp/v1/chat/completions`입니다. 연결 테스트도 짧은 일본어 문장 한 건을 번역합니다.

v8.3.0 안내 기준으로 기본 모델 `plamo-3.0-translate-trial`은 [PFN의 안내](https://plamo.preferredai.jp/api)에 따라 **2027년 1월 31일까지 무료**입니다. 이후에도 사용하려면 요금을 확인하고 모델 칸에 `plamo-3.0-translate`를 직접 입력한 뒤 설정을 저장하세요. 앱은 유료 모델로 자동 전환하지 않습니다.

API 키는 Android Keystore의 AES-256-GCM 키로 암호화하고 제공자와 서버 주소(프로토콜, 호스트, 포트)에 연결해 저장합니다. 주소를 바꿀 때는 신뢰하는 HTTPS 서버인지 확인하세요.

### GitHub 업데이트

1. 메인 화면 아래에서 **고급 설정 → 업데이트 확인**을 누릅니다. 공식 저장소의 최신 정식 릴리스와 새 버전의 `SHA256SUMS.txt`를 확인합니다.
2. **업데이트 다운로드 및 설치**를 누릅니다. 설치 권한이 필요하면 **설정 열기**에서 이 앱을 허용하고 돌아와 버튼을 다시 누르세요.
3. 앱이 APK의 크기, SHA-256, 앱 ID와 버전을 확인하면 Android 설치 화면에서 설치를 승인합니다. 설치 후에는 권한을 꺼도 됩니다.
