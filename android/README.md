# 마도라 번역 모바일 (베타 · 불안정 / Beta · Unstable)

> **베타 (불안정) 안내**: Android 버전은 현재 **베타 (불안정)** 단계로 활발히 개선 중입니다. 기기·OS 버전·게임 최적화 기능(GOS 등)과 발열 상태에 따라 지연이나 인식·레이아웃 편차가 발생할 수 있습니다.

Android 12(API 31) 이상에서 실행하는 일본어 → 한국어 번역 오버레이입니다. [GitHub Releases](https://github.com/miltkozi/madodra-translator-overlay/releases/latest)에서 `MadodraOverlay-v8.2.1-android.apk`를 설치하세요. 앱 ID는 `dev.miltkozi.madodra`입니다. 소스는 상위 저장소의 CMake 대상을 직접 사용하므로 저장소 전체를 체크아웃해야 합니다.

## 빌드와 테스트

JDK 21과 Android SDK 35, Build Tools 35.0.1, NDK 29.0.14206865, CMake 3.31.6을 사용합니다. 아래 명령은 PowerShell에서 이 폴더를 기준으로 실행합니다. `ANDROID_HOME`과 `JAVA_HOME`을 먼저 설정합니다.

```powershell
.\gradlew.bat :app:testDebugUnitTest :app:lintDebug
.\test-release-assets.ps1
.\gradlew.bat :app:assembleDebug :app:assembleDebugAndroidTest
adb devices
$env:ANDROID_SERIAL = '127.0.0.1:58526'
.\gradlew.bat :app:connectedDebugAndroidTest
adb -s $env:ANDROID_SERIAL install -r app/build/outputs/apk/debug/app-debug.apk
```

실기기에서는 기기 일련번호를 사용합니다. 연결 테스트는 테스트 후 패키지를 제거할 수 있으므로 개인 키나 설정을 저장하기 전에 진행하세요. JVM 통신 테스트는 루프백 MockWebServer만 사용합니다. 기기 테스트는 실제 번역 API를 호출하지 않습니다. 합성 문장의 OCR 결과는 `app/build/outputs/androidTest-results` 아래 `test-results.log`의 `MLKit fixture` 항목에 기록됩니다.

## 소스 구성

| 위치 | 역할 |
| --- | --- |
| `gradle/wrapper/`, `gradlew`, `gradlew.bat` | Gradle 8.14.3 |
| `settings.gradle.kts`, `build.gradle.kts`, `gradle.properties`, `app/build.gradle.kts` | AGP 8.10.1, Kotlin 2.1.21, 두 ABI 빌드 |
| `app/src/main/AndroidManifest.xml`, `res/` | 권한, 서비스, 테마, 아이콘, 백업 제외 |
| `app/src/main/assets/glossaries/madoka_exedra.txt` | Windows 배포본과 공유하는 번들 용어 869개 |
| `app/src/main/assets/ocr_v6_small/` | PP-OCRv6 Small 모델 2개, 일본어 사전, 변경 내역과 라이선스 |
| `app/src/main/cpp/{CMakeLists.txt,jni_bridge.cpp}` | 루트 MadodraPortableCore 링크, MobileEngine JNI 어댑터 |
| `app/src/main/java/dev/miltkozi/madodra/` | 아래 Kotlin 파일 |
| `Activities.kt` | MainActivity, DiagnosticActivity, 화면 공유 동의 |
| `AppUpdater.kt`, `res/xml/updater_paths.xml` | GitHub 릴리스 확인, APK 검증과 설치 파일 공유 범위 |
| `CaptureService.kt`, `CaptureState.kt` | 서비스 수명, 알림, 모드 전환과 세대 관리 |
| `ProjectionSession.kt` | 화면 공유, 회전·크기 변경, 가상 디스플레이와 프레임 버퍼 관리 |
| `ExclusionProbe.kt`, `ExclusionVerifier.kt` | 두 프레임으로 오버레이 제외 확인, 조작 버튼 유입 감시 |
| `FramePipeline.kt` | 프레임 폴링, 마스킹, OCR·번역 작업과 고정 화면 감시 |
| `OverlayController.kt`, `Geometry.kt`, `ScanLayout.kt` | 좌표 변환, 자막과 UI 표시 |
| `MobileCore.kt`, `OcrEngine.kt`, `OcrBuffers.kt` | 동기화된 JNI 수명 관리, ML Kit 일본어 OCR과 버퍼 재사용 |
| `OnnxMobileOcrEngine.kt`, `PaddleOcr.kt` | ONNX Runtime 추론, DBNet 영역 검출, CTC 문자 인식 |
| `Settings.kt`, `TranslationPolicy.kt`, `Translator.kt` | 사용자 설정, Keystore, 제공자별 통신 |
| `app/src/test/java/dev/miltkozi/madodra/*Test.kt` | 번역, 업데이트, 캡처 및 화면 처리 JVM 단위 테스트 |
| `app/src/androidTest/java/dev/miltkozi/madodra/DeviceTest.kt` | 기기 통합 테스트 |

## 문자 인식 엔진

기본값은 **파인튜닝 모바일 OCR v6 (기본 · 게임 폰트 특화)** 입니다. 저사양 기기나 경량 동작이 필요하면 설정에서 **ML Kit 일본어 OCR (저사양 · 가벼움)** 으로 전환할 수 있습니다. 설정을 저장하면 다음 화면 공유부터 적용됩니다. 두 엔진 모두 기기 안에서 실행하며 별도의 모델 다운로드가 필요 없습니다.

v6 초기화에 실패하면 한 번 안내한 뒤 현재 화면 공유가 끝날 때까지 ML Kit을 사용합니다. 저장한 엔진 설정은 유지되므로 다음 공유에서 v6를 다시 시도합니다.

v6는 ONNX Runtime Android 1.24.3의 CPU 실행 공급자를 사용합니다. 첫 인식 때 작업 스레드가 APK의 압축하지 않은 ONNX 파일을 메모리에 매핑합니다. 일본어 중심의 사전에 없는 글자는 인식할 수 없습니다. 모델 출처와 변경 내역은 [Model-Changes.txt](app/src/main/assets/ocr_v6_small/Model-Changes.txt)에 있습니다. JVM 테스트는 번들 모델을 직접 실행합니다. 저장소에 `qa/s23u_story_half_translated_2026-12-30.png`가 있으면 두 번째 대사도 확인합니다.

자동 모드에서 같은 전체 화면을 두 번 이상 연속으로 읽고 글자가 없으면 재인식 간격을 최대 1.8초까지 늘립니다. 화면 변화와 팝업 확인은 평소 주기로 계속합니다. 새 화면, 스토리 대사, 영화 자막과 수동 스캔에는 이 대기를 적용하지 않습니다.

## 처음 사용하기

1. 다른 앱 위에 표시를 허용합니다. Android 13 이상에서는 중지 알림도 허용합니다.
2. 서버를 선택하고 필요한 키를 입력합니다. 원격 PLaMo-3를 쓸 때는 기본 루프백 주소를 PC의 LAN 또는 Tailscale 주소로 바꿉니다. 사설망 HTTP는 평문입니다. 키 또는 민감한 정보가 있으면 HTTPS를 사용하세요.
3. 개인 용어를 한 줄에 하나씩 `원문 => 번역` 형식으로 추가할 수 있습니다. 설정을 저장한 후 진단 화면에서 연결을 확인합니다. Azure 검사는 한 글자를 번역합니다. OpenRouter 검사는 키 메타데이터만 확인합니다.
4. Android 14 QPR2 이상에서 **실시간 원본 치환 (단일 앱 공유)** 을 켜고 시스템 공유 창에서 게임 한 개를 선택합니다. 제외 검사에 통과하면 **자동**이 기본으로 켜집니다. 같은 모드에서 대사·나레이션과 메뉴·전투 UI를 장면에 따라 번역합니다. 대사만 보려면 **스토리**를 누르세요. 모드를 바꿔도 제외 검사를 반복하지 않습니다. Android 12~13, 전체 화면 공유, 확인 실패 시 스토리 자막과 수동 UI 스캔을 사용합니다.
5. **UI 스캔**(실시간 모드에서는 **1회 스캔**)은 누를 때마다 두 오버레이가 빈 화면을 그린 뒤 한 프레임을 읽습니다. Android 12 이상에서 기본으로 원본 위치에 주변 배경색과 맞춘 번역을 표시합니다. 결과가 떠 있어도 **UI 스캔**을 한 번 누르면 바로 다시 읽습니다. **지우기**를 누르면 결과를 지웁니다.
6. 수동 스캔 결과가 보이는 동안 약 0.45초마다 번역과 버튼을 제외한 화면 일부의 밝기를 비교합니다. 목록 이동이나 화면 전환이 감지되면 결과만 지우고 다음 입력을 기다립니다. 이 비교로 OCR이나 번역 요청을 시작하지 않습니다. 애니메이션에 반응하거나 가려진 부분의 변화는 놓칠 수 있습니다. 회전, 크기 또는 가시성 변경 시 진행 중인 스캔과 표시된 결과를 닫고 제외 확인 결과에 따라 자동 또는 스토리 모드로 복귀합니다.
7. 숨김은 분석을 일시 중지합니다. 공유를 끝내려면 알림 또는 앱에서 중지하세요. 설정 변경과 키 삭제는 다음 공유부터 반영됩니다. 번역 캐시와 문맥은 공유 세션의 메모리에만 보관합니다.

왼쪽 위의 반투명 버튼은 지름 22dp의 원 안에 색 점 세 개만 표시합니다. 터치 영역은 32dp입니다. 누르면 현재 모드가 강조된 제어 메뉴가 열리고, 항목을 선택하거나 4초가 지나면 접힙니다. 버튼을 끌어 위치를 옮기거나 길게 누른 뒤 떼어 왼쪽 위로 되돌릴 수 있습니다.

캡처 영상은 짧은 쪽을 최대 720픽셀로 맞춥니다. 2316×1080 화면에서는 1544×720입니다. 각 캡처 표면에 8Hz를 요청하며 실제 합성 주기는 기기에 따라 달라집니다. 정상 온도에서 앱은 스토리와 영상 자막을 160ms, 자동 모드의 UI를 200~300ms 간격으로 확인합니다. 메뉴 전체는 약 0.4초 동안 화면이 안정된 뒤 읽습니다. 메뉴가 그대로이거나 검은 화면이 이어지면 1초마다 두 단계로 확인 간격을 늘립니다. 정상 온도에서 정지 메뉴는 최대 400ms, 스토리의 검은 화면은 최대 240ms입니다. 기기 발열 상태에 따라 최소 간격은 250ms, 400ms, 1초로 늘어납니다.

오프닝 영상에서는 하단 검은 띠의 빈 좌우 여백을 줄이고, 전체 화면 영상에서는 하단 중앙의 어두운 자막 상자 안쪽만 읽습니다. 자막 밖의 움직임은 무시합니다. 글자가 한 번 더 확인되면 두 배로 확대하고 위아래 여백을 넣어 흰 바탕에 어두운 글자로 먼저 읽습니다. 일본어가 없거나 신뢰도·위치·크기가 기준에 미달하면 원래 명암으로 한 번 더 읽고 결과를 비교합니다.

`adb logcat -s MadodraCapture:D`에서 영화 자막은 선택한 명암, 인식 줄 수, 최상위 상자의 좌표와 신뢰도, 일본어 여부와 글자 수를 확인할 수 있습니다. `requests`는 코어가 번역기에 넘긴 건수입니다. `replace`와 `captions`는 번역 응답을 받기 전의 값이므로 요청이 있으면 아직 자막이 없는 것이 정상입니다. 요청이 없어도 캐시에서 자막을 찾으면 `captions`가 양수입니다.

네트워크와 요청 한도 오류는 2초부터 최대 30초까지 대기 시간을 늘립니다. 같은 입력의 형식 오류는 다시 보내지 않으며 서버 응답 형식 오류는 2초 뒤 한 번만 재시도합니다. 인증, 할당량, 서버 경로 오류가 발생하면 공유가 중지됩니다. 설정을 확인하고 공유를 다시 시작하세요. ML Kit OCR이 8초 안에 끝나지 않아도 공유를 중지합니다.

화면 이미지는 로컬에서 처리합니다. 일본어 OCR 텍스트, 일치 용어와 문맥은 설정한 서버로 전송될 수 있습니다. 전체 화면 공유 중에는 다른 앱의 내용도 인식할 수 있습니다. 결제, 계정, 개인 메시지 화면을 열기 전에 공유를 중지하세요.

## PFN PLaMo API

번역 서버에서 **PFN PLaMo API**를 선택하고 API 키를 입력한 뒤 **설정 저장 후 연결 테스트**를 누르세요. 기본 주소는 `https://api.platform.preferredai.jp/v1/chat/completions`입니다. 연결 테스트도 짧은 일본어 문장 한 건을 번역합니다.

기본 모델 `plamo-3.0-translate-trial`은 [PFN의 안내](https://plamo.preferredai.jp/api)에 따라 **2027년 1월 31일까지 무료**입니다. 이후에도 사용하려면 요금을 확인하고 모델 칸에 `plamo-3.0-translate`를 직접 입력한 뒤 설정을 저장하세요. 앱은 유료 모델로 자동 전환하지 않습니다.

API 키는 Android Keystore의 AES-256-GCM 키로 암호화하고 제공자와 서버 주소(프로토콜, 호스트, 포트)에 연결해 저장합니다. 주소를 바꿀 때는 신뢰하는 HTTPS 서버인지 확인하세요.

## GitHub 업데이트

1. 메인 화면 아래에서 **업데이트 확인**을 누릅니다. 공식 저장소의 최신 정식 릴리스와 새 버전의 `SHA256SUMS.txt`를 확인합니다.
2. **업데이트 다운로드 및 설치**를 누릅니다. 설치 권한이 필요하면 **설정 열기**에서 이 앱을 허용하고 돌아와 버튼을 다시 누르세요.
3. 앱이 APK의 크기, SHA-256, 앱 ID와 버전을 확인하면 Android 설치 화면에서 설치를 승인합니다. 설치 후에는 권한을 꺼도 됩니다.

## 릴리스 서명과 패키징

v8.2.1은 `versionName = "8.2.1"`, `versionCode = 80201`입니다. 릴리스 APK와 앱 번들을 만들려면 빌드 프로세스의 환경 변수 `MADODRA_KEYSTORE_PATH`, `MADODRA_KEYSTORE_PASSWORD`, `MADODRA_KEY_ALIAS`, `MADODRA_KEY_PASSWORD`를 모두 설정하세요. 하나라도 비어 있거나 키스토어 파일이 없으면 패키징이 중단됩니다. 서명 없는 릴리스는 생성하지 않습니다. 디버그 빌드와 단위 테스트, lint는 서명 정보 없이 실행할 수 있습니다. 기존 앱과 같은 키를 사용하고 서명 정보는 저장소에 넣지 마세요.

```powershell
.\gradlew.bat --no-daemon testDebugUnitTest testReleaseUnitTest lintDebug lintRelease compileDebugAndroidTestKotlin assembleRelease
```

저장소 루트에서 [배포 준비 절차](../README.md#빌드와-검증)에 따라 `-ApkPath android/app/build/outputs/apk/release/app-release.apk`를 지정합니다. Windows ZIP과 Android APK 각각의 SHA-256과 파일명이 공백 두 칸으로 구분되어 하나의 `SHA256SUMS.txt`에 기록됩니다.

## 단일 앱 오버레이 제외 검사

기기 진단에서 **단일 앱 오버레이 제외 실증 검사**를 누르면 화면 방향이 맞을 때까지 기다린 뒤 자홍색과 청록색 격자를 표시합니다. 화면이 켜져 있고 잠금이 풀렸으며 다른 앱 위에 표시할 권한이 있어야 합니다. 그리기 제출 후 화면 갱신을 두 번 기다립니다. 매번 마커 뷰가 창에 연결되어 있고 전체 영역이 잘리지 않으며 뷰의 불투명도가 99% 이상인지 확인합니다. 창 자체의 합성 불투명도는 79%입니다.

격자의 실제 화면 좌표를 기준으로 64개 칸의 중심을 ±2픽셀 범위에서 검사합니다. 화면 중앙 80%의 16×10개 표본 중 3개 이상에서 RGB 채널 하나라도 8 이상이면 화면 신호로 봅니다. 밝기가 충분한 두 프레임의 생성 시간과 수신 시간이 각각 64ms 이상 차이 나고 일치 점수가 모두 0일 때만 실시간 모드를 허용합니다. 점수 1~35는 판정 보류, 36 이상은 마커 포함으로 처리합니다. 어두운 프레임을 받으면 기존 표본을 버리고 처음부터 두 프레임을 다시 확인합니다. 검사 시작 후 6초 안에 확인하지 못하거나 표시 조건 불충족, 판정 보류 또는 마커 포함으로 판정되면 안전 모드로 전환합니다. 검사 도중 OCR과 번역을 시작하지 않습니다.

진단 결과에 판정 사유가 표시됩니다. `MadodraProbe` 로그 한 줄에는 판정 상태와 사유, 검출률, 캡처 및 화면 크기, 밝은 지점 수와 일치 점수만 기록합니다. 제한 시간 안에 판정하지 못하면 어두운 프레임을 받은 경우에는 `dark`, 그 외에는 `timeout`으로 표시합니다. `marker_hidden`은 격자 표시나 위치를 확인하지 못한 경우입니다.

`VERIFIED_EXCLUDED`는 두 프레임에서 마커가 검출되지 않았다는 실측 결과입니다. Android 공개 API로는 마커가 실제로 표시된 시점이나 시스템 알림 등이 마커를 가렸는지 확인할 수 없습니다. 공유 범위와 이후 모든 프레임의 제외 여부를 보장할 수 없습니다.

실시간 모드에서는 캡처한 매 프레임을 OCR에 넘기기 전에 조작 버튼의 실제 위치에서 세 점의 색과 모양, 주변 배경을 검사합니다. 버튼이 검출되거나 검사 위치를 확인할 수 없으면 해당 프레임을 버리고 실시간 모드를 해제합니다. 자막 창과 조작 창이 모두 빈 화면을 제출한 뒤에 안전 모드 캡처를 시작합니다. 버튼 자체가 가려지면 유입을 놓칠 수 있습니다. 회전, 크기 변경과 가시성 복귀 시 이전 작업을 취소하고 다시 검사합니다. 분할 화면의 위치는 확정할 수 없으므로 전체 화면 게임에서 사용하세요.

## Galaxy Note 10+ 확인 항목

- 기기 진단에서 모델, API, 컷아웃, 열 상태와 RAM을 확인하고 JNI 검사를 실행합니다.
- 터치 통과 시험을 시작하고 보라색 영역을 직접 누릅니다. 같은 앱의 시험 결과와 실제 게임의 터치 처리를 각각 확인합니다.
- 한 프레임 검사로 휘도와 비흑색 비율을 읽습니다. Android 12~13에서는 동의 후 5초 안에 게임으로 전환하세요. 결과는 진단 화면으로 돌아와 확인합니다. 검은 프레임만으로 보호 플래그를 확정할 수 없습니다.
- 가로 회전, 컷아웃 방향, 실제 게임의 스토리·나레이션·PvP, 정지 화면 UI 스캔, 오버레이 재인식과 터치 차단 여부를 확인합니다.
- 30분 이상 사용하며 게임 프레임, 발열, 배터리, 메모리와 알림 중지를 점검합니다. 보호 화면이나 오버레이 차단 설정을 우회하지 않습니다.
