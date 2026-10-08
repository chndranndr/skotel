cmake_minimum_required(VERSION 3.22)

project(skotel_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# QuickJS is a pinned checkout owned by the repository. EXCLUDE_FROM_ALL keeps
# its CLI/tests out of Android and host builds; the qjs static library remains
# an explicit dependency of the proof targets below.
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_CLI_STATIC OFF CACHE BOOL "" FORCE)
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_WERROR OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)

set(SKOTEL_QUICKJS_DIR "${CMAKE_CURRENT_LIST_DIR}/../vendor/quickjs")
if(NOT EXISTS "${SKOTEL_QUICKJS_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Pinned vendor/quickjs checkout is required")
endif()
add_subdirectory("${SKOTEL_QUICKJS_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/quickjs" EXCLUDE_FROM_ALL)

set(SKOTEL_CORE_SOURCES
    src/audio_renderer.cpp
    src/native_engine.cpp
    src/sample_assets.cpp
    src/quickjs_session.cpp
)

if(ANDROID)
    list(APPEND SKOTEL_CORE_SOURCES src/android_audio.cpp)
endif()

add_library(skotel_core STATIC ${SKOTEL_CORE_SOURCES})
target_include_directories(skotel_core
    PUBLIC include
    PRIVATE src third_party/miniaudio
)
target_link_libraries(skotel_core PUBLIC qjs)

if(MSVC)
    target_compile_options(skotel_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(skotel_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(ANDROID)
    add_library(skotel SHARED src/jni_bridge.cpp)
    target_include_directories(skotel PRIVATE src)
    target_link_libraries(skotel PRIVATE skotel_core qjs aaudio log android)
    set_target_properties(skotel PROPERTIES OUTPUT_NAME skotel)
else()
    add_executable(skotel_check src/host_check.cpp)
    target_link_libraries(skotel_check PRIVATE skotel_core)
    if(MSVC)
        target_compile_options(skotel_check PRIVATE /W4 /permissive-)
    else()
        target_compile_options(skotel_check PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
