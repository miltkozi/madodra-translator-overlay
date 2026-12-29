# 마도라 번역 모바일

Android 12 이상에서 실행하는 일본어 → 한국어 번역 오버레이입니다. 앱 ID는 `dev.miltkozi.madodra`입니다. 소스는 상위 저장소의 CMake 대상을 직접 사용하므로 저장소 전체를 체크아웃해야 합니다.

## 빌드와 테스트

JDK 21과 Android SDK 35, Build Tools 35.0.1, NDK 29.0.14206865, CMake 3.31.6을 사용합니다. 아래 명령은 PowerShell에서 이 폴더를 기준으로 실행합니다. `ANDROID_HOME`과 `JAVA_HOME`을 먼저 설정합니다.

```powershell
.\gradlew.bat :app:testDebugUnitTest :app:lintDebug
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
| `app/src/main/assets/glossaries/madoka_exedra.txt` | 번들 용어 868개 |
| `app/src/main/cpp/{CMakeLists.txt,jni_bridge.cpp}` | 루트 MadodraPortableCore 링크, MobileEngine JNI 어댑터 |
| `app/src/main/java/dev/miltkozi/madodra/` | 아래 Kotlin 파일 |
| `Activities.kt` | MainActivity, DiagnosticActivity, 화면 공유 동의 |
| `CaptureState.kt`, `CaptureService.kt`, `OverlayController.kt`, `Geometry.kt` | 프레임 수집, 열 상태, 좌표 변환, 자막과 UI 표시 |
| `MobileCore.kt`, `OcrEngine.kt` | 동기화된 JNI 수명 관리, ML Kit 일본어 OCR |
| `Settings.kt`, `TranslationPolicy.kt`, `Translator.kt` | 사용자 설정, Keystore, 제공자별 통신 |
| `app/src/test/java/dev/miltkozi/madodra/{CaptureStateTest,FailureGateTest,GeometryTest,TranslatorTest}.kt` | JVM 단위 테스트 |
| `app/src/androidTest/java/dev/miltkozi/madodra/DeviceTest.kt` | 기기 통합 테스트 |

## 처음 사용하기

1. 다른 앱 위에 표시를 허용합니다. Android 13 이상에서는 중지 알림도 허용합니다.
2. 서버를 선택하고 필요한 키를 입력합니다. 원격 PLaMo-3를 쓸 때는 기본 루프백 주소를 PC의 LAN 또는 Tailscale 주소로 바꿉니다. 사설망 HTTP는 평문입니다. 키 또는 민감한 정보가 있으면 HTTPS를 사용하세요.
3. 개인 용어를 한 줄에 하나씩 `원문 => 번역` 형식으로 추가할 수 있습니다. 설정을 저장한 후 진단 화면에서 연결을 확인합니다. Azure 검사는 한 글자를 번역합니다. OpenRouter 검사는 키 메타데이터만 확인합니다.
4. 번역을 시작하고 시스템 화면 공유에 동의합니다. 자동 번역은 모든 버전에서 스토리 자막을 사용합니다. 세 점을 끌면 버튼 위치가 바뀝니다. 자막은 안전 영역 높이의 10~24%에 표시하며 해당 영역은 인식에서 제외합니다.
5. UI 스캔은 두 오버레이가 빈 화면을 그린 것을 확인한 뒤 새 캡처 표면으로 한 프레임만 읽습니다. 인식 결과를 표시하기 전에 캡처 표면을 분리합니다. Android 14 이상에서 원본 위치 표시를 선택하면 이 스캔 결과에만 배경색을 맞춘 덮개와 번역을 그립니다. 시스템의 공유 선택 결과로는 오버레이 제외를 보장할 수 없습니다. 닫기, 회전, 크기 또는 가시성 변경 시 스캔을 취소하고 스토리 모드로 복귀합니다. 새 스캔은 다시 눌러야 합니다. 분할 화면에서는 위치가 어긋날 수 있습니다.
6. 숨김은 분석을 일시 중지합니다. 공유를 끝내려면 알림 또는 앱에서 중지하세요. 설정 변경과 키 삭제는 다음 공유부터 반영됩니다. 번역 캐시와 문맥은 공유 세션의 메모리에만 보관합니다.

네트워크와 요청 한도 오류는 2초부터 최대 30초까지 대기 시간을 늘립니다. 같은 입력의 형식 오류는 다시 보내지 않으며 서버 응답 형식 오류는 2초 뒤 한 번만 재시도합니다. 인증, 할당량, 서버 경로 오류가 발생하면 공유가 중지됩니다. 설정을 확인하고 공유를 다시 시작하세요. OCR이 8초 안에 끝나지 않아도 공유를 중지합니다.

화면 이미지는 로컬에서 처리합니다. 일본어 OCR 텍스트, 일치 용어와 문맥은 설정한 서버로 전송될 수 있습니다. 전체 화면 공유 중에는 다른 앱의 내용도 인식할 수 있습니다. 결제, 계정, 개인 메시지 화면을 열기 전에 공유를 중지하세요.

## Galaxy Note 10+ 확인 항목

- 기기 진단에서 모델, API, 컷아웃, 열 상태와 RAM을 확인하고 JNI 검사를 실행합니다.
- 터치 통과 시험을 시작하고 보라색 영역을 직접 누릅니다. 같은 앱의 시험 결과와 실제 게임의 터치 처리를 각각 확인합니다.
- 한 프레임 검사로 휘도와 비흑색 비율을 읽습니다. Android 12~13에서는 동의 후 5초 안에 게임으로 전환하세요. 결과는 진단 화면으로 돌아와 확인합니다. 검은 프레임만으로 보호 플래그를 확정할 수 없습니다.
- 가로 회전, 컷아웃 방향, 실제 게임의 스토리·나레이션·PvP, 정지 화면 UI 스캔, 오버레이 재인식과 터치 차단 여부를 확인합니다.
- 30분 이상 사용하며 게임 프레임, 발열, 배터리, 메모리와 알림 중지를 점검합니다. 보호 화면이나 오버레이 차단 설정을 우회하지 않습니다.
