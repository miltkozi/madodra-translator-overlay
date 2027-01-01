cmake_minimum_required(VERSION 3.24)
project(MadodraOverlay LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
get_filename_component(MSVC_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
if(EXISTS "${MSVC_BIN}/1042" AND NOT EXISTS "${MSVC_BIN}/1033")
    # Korean-only MSVC emits UTF-8 /showIncludes with /utf-8.
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "참고: 포함 파일: ")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "참고: 포함 파일: ")
endif()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_library(MadodraPortableCore STATIC
    src/portable/frame.cpp
    src/portable/mobile_engine.cpp
    src/portable/mobile_story.cpp
    src/portable/mobile_ui.cpp
    src/portable/mobile_battle.cpp
    src/portable/unicode.cpp
    src/portable/protocol_json.cpp
    src/portable/translation_protocol.cpp
    src/ocr/half_row.cpp
    src/ocr/postprocess.cpp
    src/translate/cache.cpp
    src/translate/translation_plan.cpp
    src/render/erase.cpp
    src/translate/endpoint_policy.cpp
    src/translate/glossary.cpp
    src/scene/foreground.cpp
    src/scene/frame_analysis.cpp
    src/scene/hud_layout.cpp
    src/scene/scene_router.cpp
    src/ocr/guide_split.cpp
    src/ocr/hud_captions.cpp
    src/ocr/narration.cpp
    src/ocr/ocr_text.cpp
    src/ocr/ui_captions.cpp
    src/ocr/ui_grouping.cpp
    src/ocr/ui_quest.cpp
    src/ocr/ui_shop.cpp
    src/ocr/ui_event.cpp
    src/ocr/ui_status.cpp
    src/ocr/ui_cells.cpp
    src/ocr/ui_ocr.cpp
    src/ocr/ui_recovery.cpp
    src/scan/popup_evidence.cpp
    src/scan/battle_hud.cpp
    src/scan/scan_guards.cpp
    src/scan/scan_state.cpp
    src/scan/skill_banner.cpp
    src/scan/story_tracker.cpp
    src/scan/ui_anchor_observer.cpp
    src/scan/ui_snapshot.cpp
)
target_include_directories(MadodraPortableCore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scene
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ocr
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scan
    ${CMAKE_CURRENT_SOURCE_DIR}/src/translate
    ${CMAKE_CURRENT_SOURCE_DIR}/src/render
)
add_executable(madodra_portable_tests tests/portable_tests.cpp)
target_link_libraries(madodra_portable_tests PRIVATE MadodraPortableCore)
if(WIN32)
    # Keep the existing test runner name for scripts and device parity.
    add_custom_target(MadodraPortableTests
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:madodra_portable_tests>"
                "$<TARGET_FILE_DIR:madodra_portable_tests>/MadodraPortableTests.exe"
        DEPENDS madodra_portable_tests VERBATIM)
endif()
# Device tests run from a single pushed executable. Track the reviewed input
# files so editing either automatically regenerates the test-only byte arrays.
function(embed_test_bytes name path)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${path}")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${path}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1,\n" bytes "${hex}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixtures/${name}.h"
        CONTENT "inline constexpr unsigned char ${name}[]{\n${bytes}};\n")
endfunction()
embed_test_bytes(reviewedGlossary android/app/src/main/assets/glossaries/madoka_exedra.txt)
embed_test_bytes(glossaryCases tests/glossary_cases.txt)
target_include_directories(madodra_portable_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
if(WIN32)
    target_compile_definitions(MadodraPortableCore PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    target_link_libraries(MadodraPortableCore PUBLIC ws2_32)
endif()
if(MSVC)
    set_property(TARGET MadodraPortableCore madodra_portable_tests PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
    target_compile_options(MadodraPortableCore PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/WX;/permissive-;/EHsc;/Zc:__cplusplus>")
else()
    target_compile_options(MadodraPortableCore PUBLIC -Wall -Wextra -Werror)
endif()
if(NOT WIN32)
    return()
endif()
enable_language(RC)
add_library(MadodraCore STATIC
    src/scan/desktop_scan.cpp
    src/core/log.cpp
    src/app/app_controller.cpp
    src/app/cli_tools.cpp
    src/app/desktop.cpp
    src/app/external_window.cpp
    src/app/obs_bridge.cpp
    src/app/overlay_window.cpp
    src/app/settings_window.cpp
    src/app/setup_downloader.cpp
    src/app/setup_archive.cpp
    src/app/setup_window.cpp
    src/app/tray_pill.cpp
    src/app/updater.cpp
    src/app/update_window.cpp
    src/scene/scene_model.cpp
    src/ocr/ocr.cpp
    src/ocr/ocr_gpu_bridge.cpp
    src/scan/scan_worker.cpp
    src/scan/story_worker.cpp
    src/scan/ui_worker.cpp
    src/scan/battle_worker.cpp
    src/scan/worker_services.cpp
    src/translate/secret_store.cpp
    src/translate/protocol.cpp
    src/translate/http_request.cpp
    src/translate/model.cpp
    src/translate/plamo.cpp
    src/translate/connection_probe.cpp
    src/translate/translation_gate.cpp
    src/translate/server_process.cpp
    src/translate/translation_executor.cpp
    src/translate/story_translation.cpp
    src/translate/ui_translation.cpp
    src/render/caption_layout.cpp
    src/render/gdi_surface.cpp
    src/render/graphics.cpp
    src/render/refresh_layer.cpp
)
set_target_properties(MadodraCore PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
set_property(TARGET MadodraCore PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_include_directories(MadodraCore PUBLIC src/app)
target_compile_definitions(MadodraCore PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(MadodraCore PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/WX;/permissive-;/EHsc;/Zc:__cplusplus>")
target_precompile_headers(MadodraCore PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/pch.h>")
target_link_libraries(MadodraCore PUBLIC MadodraPortableCore d2d1 dwrite windowscodecs windowsapp winhttp shell32 dwmapi psapi comctl32 imm32 dxgi bcrypt crypt32 ws2_32)

set_source_files_properties(src/app/dialog.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/app/madodra.ico")

add_executable(MadodraOverlay WIN32
    src/app/main.cpp
    src/app/no_tests.cpp
    src/app/dialog.rc
)
set_target_properties(MadodraOverlay PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
set_property(TARGET MadodraOverlay PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_precompile_headers(MadodraOverlay REUSE_FROM MadodraCore)
target_link_libraries(MadodraOverlay PRIVATE MadodraCore MadodraPortableCore)

add_executable(MadodraTests WIN32
    src/app/main.cpp
    # Link the instrumented object here instead of pulling the production
    # obs_bridge object from the MadodraCore static archive.
    src/app/obs_bridge.cpp
    src/app/dialog.rc
    # Start the longest replay compilations first after the shared PCH.
    tests/tests_video8_frames.cpp
    tests/tests_video6.cpp
    tests/tests_video5.cpp
    tests/tests_video8_popups.cpp
    tests/tests.cpp
    tests/tests_log.cpp
    tests/tests_external.cpp
    tests/tests_updater.cpp
    tests/tests_refactor.cpp
    tests/test_frames.cpp
    tests/test_scaling.cpp
    tests/tests_battle.cpp
    tests/tests_clips.cpp
    tests/tests_controller.cpp
    tests/tests_downloader.cpp
    tests/tests_model.cpp
    tests/tests_obs.cpp
    tests/tests_ocr.cpp
    tests/tests_replay5.cpp
    tests/tests_replay6.cpp
    tests/tests_scene.cpp
    tests/tests_soak.cpp
    tests/tests_soak8.cpp
    tests/tests_soak8_audit.cpp
    tests/tests_soak8_round2.cpp
    tests/tests_v4_final.cpp
    tests/tests_video4.cpp
    tests/tests_video6_menu.cpp
    tests/tests_video6_scales.cpp
    tests/tests_video7.cpp
    tests/tests_video8.cpp
    tests/tests_video8_bench.cpp
    tests/tests_video8_sweeps.cpp
    tests/tests_pvp9.cpp
)
set_target_properties(MadodraTests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
set_property(TARGET MadodraTests PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_include_directories(MadodraTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_compile_definitions(MadodraTests PRIVATE MADODRA_TEST_BUILD)
target_precompile_headers(MadodraTests REUSE_FROM MadodraCore)
target_link_libraries(MadodraTests PRIVATE MadodraCore MadodraPortableCore ws2_32)
# The updater suite audits the production image and stages it in an isolated fixture.
add_dependencies(MadodraTests MadodraOverlay)
