cmake_minimum_required(VERSION 3.24)
project(MadodraAndroid LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT ANDROID)
    # Host JVM unit tests exercise the same JNI exports as the APK.
    find_package(JNI REQUIRED)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." portable EXCLUDE_FROM_ALL)
add_library(madodra_android SHARED jni_bridge.cpp local_plamo.cpp)
target_link_libraries(madodra_android PRIVATE MadodraPortableCore)
if(ANDROID)
    target_link_libraries(madodra_android PRIVATE dl)
endif()
if(NOT ANDROID)
    target_include_directories(madodra_android PRIVATE ${JNI_INCLUDE_DIRS})
    set_target_properties(madodra_android PROPERTIES
        MSVC_RUNTIME_LIBRARY MultiThreaded
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<0:>"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<0:>")
    if(WIN32)
        # System.loadLibrary expects madodra_android.dll even with MinGW.
        set_target_properties(madodra_android PROPERTIES PREFIX "")
    endif()
    if(MSVC)
        target_compile_options(MadodraPortableCore PRIVATE /MP)
    endif()
endif()
# MadodraPortableCore propagates /W4 /WX on MSVC and -Wall -Wextra -Werror elsewhere.
