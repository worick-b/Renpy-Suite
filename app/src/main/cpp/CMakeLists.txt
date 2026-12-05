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

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/config.h" "#pragma once\n#define ROCKBOX_LITTLE_ENDIAN 1\n#define ICODE_ATTR\n#define ICONST_ATTR\n#define IBSS_ATTR\n#define MEM_ALIGN_ATTR\n#define IBSS_ATTR_WMA_LARGE_IRAM\n#define IBSS_ATTR_WMA_XL_IRAM\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codecs.h" "#pragma once\n#include \"config.h\"\n#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n#include <string.h>\n#include <stdlib.h>\n#include <sys/types.h>\n#define CODEC_API_VERSION 48\nenum { CODEC_OK = 0, CODEC_ERROR = -1, CODEC_GO_AHEAD = 0 };\nstruct mp3entry { unsigned long bitrate; off_t filesize; size_t first_frame_offset; };\nstruct codec_api {\n    off_t filesize; off_t curpos; struct mp3entry *id3;\n    void* (*request_buffer)(size_t *realsize, size_t reqsize);\n    size_t (*read_filebuf)(void *ptr, size_t size);\n    void (*advance_buffer)(size_t amount);\n    bool (*seek_buffer)(size_t newpos);\n    void (*seek_complete)(void);\n    void (*set_elapsed)(unsigned long value);\n    void (*set_offset)(size_t value);\n    void (*configure)(int setting, intptr_t value);\n    enum { CODEC_ACTION_NULL = 0, CODEC_ACTION_HALT, CODEC_ACTION_SEEK_TIME } (*get_command)(intptr_t *param);\n    void (*yield)(void);\n};\nextern struct codec_api *ci;\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/platform.h" "#pragma once\n#include \"codecs.h\"\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codeclib.h" "#pragma once\n#include \"codecs.h\"\n#define DEBUGF(...) ((void)0)\n#define LOGF(...) ((void)0)\n#define LIKELY(x) __builtin_expect(!!(x), 1)\n#define UNLIKELY(x) __builtin_expect(!!(x), 0)\n#define letoh16(x) (x)\n#define letoh32(x) (x)\n#define htole16(x) (x)\n#define htole32(x) (x)\n#define Q15(x) ((int)((x) * 32768.0))\n#define Q31(x) ((int)((x) * 2147483648.0))\nstatic inline int32_t fixmul32b(int32_t x, int32_t y) { return (int32_t)(((int64_t)x * (int64_t)y) >> 31); }\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codecs/libasf/asf.h" "#pragma once\n#include \"${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf/asf.h\"\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codecs/lib/codeclib.h" "#pragma once\n#include \"${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codeclib.h\"\n")
file(GLOB WMA_SRCS "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma/*.c" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf/*.c")
list(FILTER WMA_SRCS EXCLUDE REGEX ".*wma\\.c$")
add_library(rockbox_wma STATIC ${WMA_SRCS})
target_include_directories(rockbox_wma BEFORE PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/rb_shim")
target_include_directories(rockbox_wma PUBLIC "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib")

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
