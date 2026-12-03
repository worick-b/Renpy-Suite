cmake_minimum_required(VERSION 3.22.1)
project(ShawarmaSuite LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
set(NATIVE_APP_GLUE_DIR "${ANDROID_NDK}/sources/android/native_app_glue")

set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)

add_subdirectory("${ROOT_DIR}/third_party/libwebp" "${CMAKE_CURRENT_BINARY_DIR}/libwebp")

add_library(native_app_glue STATIC "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${NATIVE_APP_GLUE_DIR}")

add_library(shawarma_suite SHARED
    main.cpp
    "${ROOT_DIR}/third_party/nanovg/nanovg.c"
)

target_include_directories(shawarma_suite PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ROOT_DIR}/include"
    "${ROOT_DIR}/third_party/nanovg"
    "${ROOT_DIR}/third_party/libwebp/src"
)

target_compile_definitions(shawarma_suite PRIVATE NANOVG_GLES3_IMPLEMENTATION)

set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")

target_link_libraries(shawarma_suite
    native_app_glue
    android
    log
    EGL
    GLESv3
    z
    mediandk
    webp
)
