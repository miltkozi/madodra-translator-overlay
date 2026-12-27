cmake_minimum_required(VERSION 3.24)
project(MadodraOverlay LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 23)
get_filename_component(MSVC_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
if(EXISTS "${MSVC_BIN}/1042" AND NOT EXISTS "${MSVC_BIN}/1033")
    # Korean-only MSVC emits UTF-8 /showIncludes with /utf-8.
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "참고: 포함 파일: ")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "참고: 포함 파일: ")
endif()
add_executable(MadodraOverlay WIN32
    src/scene_router.cpp src/scene_model.cpp src/ui_ocr.cpp src/ui_recovery.cpp src/hud_captions.cpp
    src/frame_analysis.cpp src/ocr_text.cpp src/glossary.cpp src/scan_state.cpp src/scan_guards.cpp src/scan_worker.cpp
    src/cli_tools.cpp src/tests_controller.cpp src/tests_model.cpp src/tests_scene.cpp src/tests_ocr.cpp src/tests_battle.cpp
    src/tests_clips.cpp src/tests_video4.cpp src/tests_video5.cpp src/tests_video6.cpp src/tests_replay5.cpp src/tests_replay6.cpp src/tests_soak.cpp src/tests_v4_final.cpp
    src/main.cpp src/model.cpp src/graphics.cpp src/ocr.cpp src/plamo.cpp
    src/ui_translation.cpp src/app_controller.cpp src/overlay_window.cpp src/ocr_gpu_bridge.cpp
    src/settings_window.cpp src/tray_pill.cpp src/desktop.cpp src/tests.cpp src/dialog.rc)
set_target_properties(MadodraOverlay PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
set_property(TARGET MadodraOverlay PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_compile_definitions(MadodraOverlay PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(MadodraOverlay PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/WX;/permissive-;/EHsc;/Zc:__cplusplus>")
target_precompile_headers(MadodraOverlay PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/core.h>")
target_link_libraries(MadodraOverlay PRIVATE d2d1 dwrite windowscodecs windowsapp winhttp shell32 dwmapi psapi comctl32 imm32 dxgi)
