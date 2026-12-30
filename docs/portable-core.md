# Madodra portable core

`MadodraPortableCore` is a C++23 static library. The Windows app, its regression executable and the native portable tests link the same target. Only desktop targets use the WinRT precompiled header. The Android branch of [CMakeLists.txt](../CMakeLists.txt) returns before enabling the resource compiler or creating desktop targets.

## Shared scan policies

Both the Windows worker (through `ScanState`) and `MobileEngine` keep a [RoutePolicy](../src/scan/route_policy.h) per capture. It applies `routeFor`, retains an active dialogue on a provisional menu classification, and holds measured movie subtitles across a blank interval for up to 1,350 ms. The gap clears the line and suppresses OCR. Confirmed HUD changes and manual scans take priority.

[StoryTracker](../src/scan/story_tracker.cpp) observes lower and center signatures, suppresses empty movie gutters and confirms incomplete or empty reads. `StoryDisplay::publish` commits the accepted identity and layer. [UiMotion and AutoScan](../src/scan/scan_scheduler.h) share hash, interior and scroll checks. Desktop confirms an interior cut against the original frame and keeps its existing timers. Mobile auto requires 400 ms of quiet before full-screen OCR. Windows still owns recapture, ink tracking, GPU jobs and presentation. Android owns ticket cancellation, retained images, OCR and remote requests.

Edit [madodra_layout.h](../src/scene/madodra_layout.h) for HUD geometry, key positions and fixed bilingual caption slots. Edit [madodra_text_rules.h](../src/ocr/madodra_text_rules.h) for recognition exceptions and ordered text substitutions. Both tables compile into the portable core.

## Translation protocol

[translation_protocol.h](../src/portable/translation_protocol.h) defines the shared UTF-8 request and reply contract. Capture glossary matches and dialogue pairs with `protocol::snapshot` while the job owns its glossary. Pass this snapshot to `protocol::translation` or build a separate `protocol::probe`. The returned route, method, content type, body and health fallback policy are identical for WinHTTP and OkHttp. The platform supplies credentials, enforces deadlines and cancels calls. Desktop can additionally display an OpenRouter model confirmation after the key check.

Bound success bodies to 512 KiB. For statuses accepted by `protocol::usesErrorDetail`, pass only a complete error body of at most 16 KiB to `protocol::classify`. Interrupted or oversized detail falls back to the status. PFN probes request 32 tokens. Unrecognized HTTP 400 responses are input failures, with Google's existing API configuration exception. A structured model or template error can suspend the configuration.

Android's stateless JNI v1 methods run independently of frame tickets. Gradle builds the same JNI source for host JVM tests in `app/build/hostJni` using CMake on PATH, a native C++23 compiler and the test JDK. Both unit-test variants load that library. APK native builds use the Android NDK.

## Calling the bridge from a JNI adapter

Use [mobile_engine.h](../src/portable/mobile_engine.h) as a C++ interface inside a single NDK build. The caller owns the engine and must finish outstanding calls before destroying it. Each instance serializes calls and has its own glossary, translation cache and context. Keep one engine per translation configuration. Changing providers, models or languages should start a fresh instance.

1. Choose `StorySubtitle` for dialogue and narration, `InPlace` for a full UI scan, or `AutoRoute` to follow the shared scene router. Auto uses the story pipeline for dialogue, pauses on transitions, and runs the UI pipeline for other scenes. Pass safe insets in captured pixels, in left, top, right, bottom order. Aspect zero fills the safe area. A positive value such as `19./9` fits and centers that aspect within it. Desktop `viewport(w,h)` retains the 16:9 default. Minimum usable game area is 320×180.
2. Pass standard UTF-8 byte arrays with explicit lengths. JNI modified UTF-8 is incompatible with the scalar validation rules. The bridge rejects embedded NULs, invalid encodings and lone surrogates. Native `Str` uses UTF-16 on Windows and UTF-32 on Android. Glossary lookup includes supplementary names, while single-glyph fuzzy corrections are limited to BMP text. `loadGlossary` accepts the desktop glossary syntax and invalidates cached translations and outstanding work.
3. Submit a `FrameView` with a bounded byte span starting at the first pixel, width, height and byte strides. The core copies the frame into owned premultiplied BGRA pixels. The final row can omit padding. Straight RGBA and BGRA are premultiplied once, and PBGRA preserves its bytes. For independent crops, use `FrameView::copy(Rect)`. Release the image after the call, retaining any separate input required by the OCR provider.
4. Use monotonic capture times. Honor `FrameDecision::clear` even when OCR is idle. A nonzero ticket requests OCR of this capture. Retain its `FrameDecision::ui` flag for rendering that ticket. Auto waits for 400 ms of stable UI before full-screen OCR. Dialogue uses its own timing. A nonempty `FrameDecision::ocrRegion` limits recognition to the subtitle band. Add the crop origin to each returned box. Switching routes cancels outstanding work and resets tracking while preserving the cache and dialogue history. Return raw text, confidence in [0,1] and full-image `[x,y,width,height]` rectangles to `ingestOcr`. Set `normalized` per detection for fractions of the entire captured image. Transform cropped or rotated provider coordinates back before submission.
5. Send the returned requests to the selected provider. Dialogue includes prior source/target pairs and a speaker prefix when recognized. Glossary terms follow original file order. Validate the URL and Azure region with `MobileEngine::validateEndpoint` before using endpoint fields. The mobile caller owns transport, credentials and retries.
6. When requests exist, call `complete` once with the same ticket and one UTF-8 reply per request in order. When `replace` is true, publish the whole caption list, including an empty list. A glossary or cache hit can return captions directly from `ingestOcr`. Both paths support `MobileBatch::json()`. Its rectangles are pixel arrays in capture coordinates. Protected UI labels and ordinary story captions leave `erase` empty to preserve the original. For other UI labels, `erase` bounds the `lines` and `ruby` masks. Movie subtitles replace the original in place, with `erase` equal to `placement` clipped to the subtitle band. The app owns painting and screen-coordinate transforms.
7. Cancel failed jobs by ticket. Superseded, duplicate and malformed submissions throw exceptions. Catch exceptions at the JNI boundary and discard stale work. Reconfigure on display changes. Capture transitions and resizes reset tracking and preserve dialogue history. Call `resetHistory()` to explicitly forget previous turns. Reloading the glossary also resets history.

For hybrid `StorySubtitle` capture, set `MobileOptions::hybridSubtitleMask` to the exact rectangle already masked in the input image, in full capture pixels. Reconfigure when that rectangle changes. Leave it empty for all unmasked inputs. If this rectangle covers the upper movie seam, the detector samples visible picture below it. Pixel alpha carries no mask information.

## Input and memory limits

For full-height mobile movies, `FrameDecision::subtitlePill` identifies an OCR crop that already excludes the moving video flanks. Apply the dark-background OCR pass to the entire crop and restore the line to full-frame coordinates. Only changes in the measured subtitle ink drive new tickets. A blank gap clears the caption immediately and keeps the story route for up to 1.35 seconds after the last subtitle observation. A recognized menu, map, or battle takes precedence.

The bridge checks complete batches before decoding. A rejected reply can be retried with the same ticket. Detected labels are compared to subsequent frames during translation and after display. A center change supersedes older narration while allowing a still-current lower dialogue to finish.

| Input | Per item | Total |
| --- | --- | --- |
| OCR | 4 KiB per detection | 256 KiB, up to 4,096 detections |
| Translation | 16 KiB per reply | 512 KiB per batch |
| Glossary | 16 KiB per line | 2 MiB per load |

The LRU defaults to 20,000 entries and 32 MiB of native string data, counting both copies of the key and string terminators. Eviction uses both limits. The byte budget excludes container and allocator overhead.

Windows provides the file-backed cache, glossary reload, capture, DirectWrite rendering, OCR providers, HTTP transport and ONNX loader. Android can inject a `SceneModel` or use HUD observations alone. Capture permissions, OCR SDKs, network access and a Kotlin renderer are outside this library. Synthetic frame tests do not establish actual game HUD positions on every phone.

## Native checks

From a Visual Studio x64 developer shell, run the following from the checkout root. These commands leave the executable in the build directory.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target MadodraOverlay MadodraTests madodra_portable_tests
.\build\madodra_portable_tests.exe
```

For the S23 gameplay replay, pass the gameplay RGBA file as the only argument. For the optional opening replay, run `madodra_portable_tests --opening open540.rgba open720.rgba`. Each file contains frames 010 through 017 in order, tightly packed RGBA at 1158×540 and 1544×720 respectively. The tests use recorded pixels and fixed OCR boxes. The Android instrumentation test `pinkJapaneseMovieStrip` exercises the bundled recognizer separately.

For the full-height movie replay, run `madodra_portable_tests --play2 play2-540.rgba play2-720.rgba`. Each file contains all 90 extracted frames in order in the same two RGBA sizes. The checks cover the subtitle crops in 016–019 and 064–070, including the already translated Korean text in 064, and reject movie crops in the other 79 frames. The default test run uses synthetic frames.

For the Android tests, use the SDK CMake and Ninja. The standalone executable links libc++ statically. CMake embeds the reviewed `android/app/src/main/assets/glossaries/madoka_exedra.txt` and the shared Fast matcher cases from `tests/glossary_cases.txt` in the test target. Changes to either input regenerate the embedded bytes. The default run needs only the executable on the device. API 26 is the compilation baseline for this test, independent of the Android 15 runtime.

```powershell
$sdk = $env:ANDROID_HOME
if (!$sdk) { $sdk = "$env:LOCALAPPDATA\Android\Sdk" }
$bin = "$sdk\cmake\3.31.6\bin"
foreach ($abi in 'arm64-v8a', 'x86_64') {
    $dir = if ($abi -eq 'arm64-v8a') { 'build-android-arm64' } else { 'build-android-x86_64' }
    & "$bin\cmake.exe" -S . -B $dir -G Ninja `
        "-DCMAKE_TOOLCHAIN_FILE=$sdk/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" `
        "-DCMAKE_MAKE_PROGRAM=$bin/ninja.exe" "-DANDROID_ABI=$abi" `
        -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE) { throw "Configure failed for $abi" }
    & "$bin\cmake.exe" --build $dir --target MadodraPortableCore madodra_portable_tests
    if ($LASTEXITCODE) { throw "Build failed for $abi" }
}
adb -s 127.0.0.1:58526 push build-android-x86_64/madodra_portable_tests /data/local/tmp/madodra_portable_tests
adb -s 127.0.0.1:58526 shell chmod 755 /data/local/tmp/madodra_portable_tests
adb -s 127.0.0.1:58526 shell /data/local/tmp/madodra_portable_tests
```

## Milestone 1 source inventory

The target definition in CMake is authoritative. This snapshot covers the 32 compilation units and their local headers under `src/`.

- `src/` — `block.h`, `config.h`, `frame.h`, `geometry.h`, `result.h`
- `src/portable/` — `frame.cpp`, `mobile_engine.cpp`, `mobile_engine.h`, `protocol_json.cpp`, `protocol_json.h`, `simd.h`, `translation_protocol.cpp`, `translation_protocol.h`, `unicode.cpp`, `unicode.h`
- `src/scene/` — `banner_page.h`, `foreground.cpp`, `frame_analysis.cpp`, `frame_observations.h`, `hud_geometry.h`, `madodra_layout.h`, `hud_layout.cpp`, `hud_sampler.h`, `plate_projection.h`, `scene_router.cpp`, `scene_router.h`
- `src/ocr/` — `guide_split.cpp`, `half_row.cpp`, `hud_captions.cpp`, `japanese_char.h`, `madodra_text_rules.h`, `narration.cpp`, `ocr_text.cpp`, `ocr_text.h`, `postprocess.cpp`, `ui_captions.cpp`, `ui_cells.cpp`, `ui_grouping.cpp`, `ui_ocr.cpp`, `ui_ocr.h`, `ui_recovery.cpp`, `ui_text_detail.h`
- `src/scan/` — `content_watch.h`, `label_ink.h`, `popup_evidence.cpp`, `route_policy.h`, `scan_guards.cpp`, `scan_samples.h`, `scan_scheduler.h`, `scan_state.cpp`, `scan_state.h`, `skill_banner.cpp`, `story_tracker.cpp`, `story_tracker.h`, `ui_anchor_observer.cpp`, `ui_anchor_observer.h`, `ui_snapshot.cpp`, `ui_snapshot.h`
- `src/translate/` — `cache.cpp`, `cache.h`, `endpoint_policy.cpp`, `endpoint_policy.h`, `glossary.cpp`, `glossary.h`, `translation_plan.cpp`, `translation_plan.h`
- `src/render/` — `erase.cpp`, `erase.h`
