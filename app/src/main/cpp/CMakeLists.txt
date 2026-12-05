cmake_minimum_required(VERSION 3.22.1)
project(RenpySuite LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
set(TP_DIR "${ROOT_DIR}/third_party")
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

set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${TP_DIR}/libogg" "${CMAKE_CURRENT_BINARY_DIR}/libogg")
set(OGG_INCLUDE_DIR "${TP_DIR}/libogg/include" "${CMAKE_CURRENT_BINARY_DIR}/libogg/include" CACHE PATH "" FORCE)
set(OGG_LIBRARY ogg CACHE STRING "" FORCE)
add_subdirectory("${TP_DIR}/libvorbis" "${CMAKE_CURRENT_BINARY_DIR}/libvorbis")
add_subdirectory("${TP_DIR}/libopus" "${CMAKE_CURRENT_BINARY_DIR}/libopus")

file(GLOB OPUSFILE_SRCS "${TP_DIR}/opusfile/src/*.c")
list(FILTER OPUSFILE_SRCS EXCLUDE REGEX ".*wincert.*|.*http.*")
add_library(opusfile STATIC ${OPUSFILE_SRCS})
target_include_directories(opusfile PUBLIC "${TP_DIR}/opusfile/include" "${TP_DIR}/libogg/include" "${CMAKE_CURRENT_BINARY_DIR}/libogg/include" "${TP_DIR}/libopus/include")

file(GLOB THEORA_SRCS "${TP_DIR}/libtheora/lib/*.c")
list(FILTER THEORA_SRCS EXCLUDE REGEX ".*enc.*|.*x86.*|.*arm.*|.*c64x.*")
add_library(theoradec STATIC ${THEORA_SRCS})
target_include_directories(theoradec PUBLIC "${TP_DIR}/libtheora/include" "${TP_DIR}/libtheora/lib" "${TP_DIR}/libogg/include" "${CMAKE_CURRENT_BINARY_DIR}/libogg/include")

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/config.h" "#pragma once\n#define ROCKBOX_LITTLE_ENDIAN 1\n#define ICODE_ATTR\n#define ICONST_ATTR\n#define IBSS_ATTR\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/rbcodecconfig.h" "#pragma once\n#include \"config.h\"\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/rbcodecplatform.h" "#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n#include <string.h>\n#include <stdlib.h>\n#include <endian.h>\n#ifndef LIKELY\n#define LIKELY(x) __builtin_expect(!!(x), 1)\n#define UNLIKELY(x) __builtin_expect(!!(x), 0)\n#endif\n#ifndef letoh16\n#define letoh16(x) (x)\n#define letoh32(x) (x)\n#define htole16(x) (x)\n#define htole32(x) (x)\n#endif\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/metadata.h" "#pragma once\n#include <stdint.h>\nstruct mp3entry { char id3v2buf[4]; };\n")
file(GLOB WMA_SRCS "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma/*.c" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf/*.c")
list(FILTER WMA_SRCS EXCLUDE REGEX ".*wma\\.c$")
add_library(rockbox_wma STATIC ${WMA_SRCS})
target_include_directories(rockbox_wma PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/rb_shim" "${TP_DIR}/rockbox_wma/lib/rbcodec" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf")

add_library(libwebm STATIC "${TP_DIR}/libwebm/mkvmuxer/mkvmuxer.cc" "${TP_DIR}/libwebm/mkvmuxer/mkvmuxerutil.cc" "${TP_DIR}/libwebm/mkvmuxer/mkvwriter.cc" "${TP_DIR}/libwebm/mkvparser/mkvparser.cc" "${TP_DIR}/libwebm/mkvparser/mkvreader.cc")
target_include_directories(libwebm PUBLIC "${TP_DIR}/libwebm")

add_library(native_app_glue STATIC "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${NATIVE_APP_GLUE_DIR}")

add_library(renpy_suite SHARED main.cpp "${TP_DIR}/nanovg/nanovg.c")
target_include_directories(renpy_suite PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${ROOT_DIR}/include" "${TP_DIR}/nanovg" "${TP_DIR}/libwebp/src"
    "${TP_DIR}/dr_libs" "${TP_DIR}/minimp4" "${TP_DIR}/libvpx" "${TP_DIR}/openh264/codec/api"
    "${TP_DIR}/libogg/include" "${CMAKE_CURRENT_BINARY_DIR}/libogg/include" "${TP_DIR}/libvorbis/include" "${TP_DIR}/libopus/include"
)
target_compile_definitions(renpy_suite PRIVATE NANOVG_GLES3_IMPLEMENTATION)
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")

target_link_libraries(renpy_suite
    native_app_glue android log EGL GLESv3 z webp ogg vorbis vorbisfile opus opusfile theoradec rockbox_wma libwebm
    "${TP_DIR}/libvpx/build_${ANDROID_ABI}/libvpx.a"
    "${TP_DIR}/openh264/build_${ANDROID_ABI}/libopenh264.a"
)
