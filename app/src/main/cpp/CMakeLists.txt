cmake_minimum_required(VERSION 3.22.1)
project(RenpySuite LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Os -pipe -DNDEBUG -fno-math-errno -fno-trapping-math -ffunction-sections -fdata-sections)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
set(TP_DIR "${ROOT_DIR}/third_party")
set(FF_DIR "${TP_DIR}/ffmpeg_sdk/${ANDROID_ABI}")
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
add_subdirectory("${TP_DIR}/libwebp" "${CMAKE_CURRENT_BINARY_DIR}/libwebp")

file(GLOB LIQ_SRCS "${TP_DIR}/libimagequant/*.c")
list(FILTER LIQ_SRCS EXCLUDE REGEX ".*example.*")
add_library(imagequant STATIC ${LIQ_SRCS})
target_include_directories(imagequant PUBLIC "${TP_DIR}/libimagequant")

add_library(native_app_glue STATIC "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${NATIVE_APP_GLUE_DIR}")

add_library(renpy_suite SHARED main.cpp "${TP_DIR}/nanovg/nanovg.c")
target_compile_options(renpy_suite PRIVATE
    -Wall -Wextra -Wno-unused-function -Wno-attributes -Wno-cast-function-type -Wno-ignored-qualifiers
)
target_include_directories(renpy_suite PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ROOT_DIR}/include"
    "${FF_DIR}/include"
    "${TP_DIR}/nanovg"
    "${TP_DIR}/libwebp/src"
    "${TP_DIR}/libimagequant"
    "${TP_DIR}/libjpeg-turbo"
    "${TP_DIR}/libjpeg-turbo/build_${ANDROID_ABI}"
)
target_compile_definitions(renpy_suite PRIVATE NANOVG_GLES3_IMPLEMENTATION)
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate -Wl,-Bsymbolic -Wl,--gc-sections -Wl,--strip-all -Wl,-z,max-page-size=16384")

target_link_libraries(renpy_suite
    native_app_glue android log EGL GLESv3 z m webp imagequant
    "${TP_DIR}/libjpeg-turbo/build_${ANDROID_ABI}/libjpeg.a"
    "${FF_DIR}/lib/libavfilter.a"
    "${FF_DIR}/lib/libavformat.a"
    "${FF_DIR}/lib/libavcodec.a"
    "${FF_DIR}/lib/libswscale.a"
    "${FF_DIR}/lib/libswresample.a"
    "${FF_DIR}/lib/libavutil.a"
    "${FF_DIR}/lib/libvpx.a"
    "${FF_DIR}/lib/libopus.a"
    "${FF_DIR}/lib/libx264.a"
    "${FF_DIR}/lib/libmp3lame.a"
)
