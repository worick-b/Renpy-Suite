cmake_minimum_required(VERSION 3.22.1)
project(RenpySuite LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-O3 -DNDEBUG)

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

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/config.h" "#pragma once\n#define ROCKBOX_LITTLE_ENDIAN 1\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codecs.h" "#pragma once\n#include \"config.h\"\n#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n#include <string.h>\n#include <stdlib.h>\n#include <sys/types.h>\n#define CODEC_API_VERSION 48\nenum { CODEC_OK = 0, CODEC_ERROR = -1, CODEC_GO_AHEAD = 0 };\ntypedef enum { CODEC_ACTION_NULL = 0, CODEC_ACTION_HALT, CODEC_ACTION_SEEK_TIME } codec_action_t;\nstruct mp3entry { unsigned long bitrate; off_t filesize; size_t first_frame_offset; };\nstruct codec_api {\n    off_t filesize; off_t curpos; struct mp3entry *id3;\n    void* (*request_buffer)(size_t *realsize, size_t reqsize);\n    size_t (*read_filebuf)(void *ptr, size_t size);\n    void (*advance_buffer)(size_t amount);\n    bool (*seek_buffer)(size_t newpos);\n    void (*seek_complete)(void);\n    void (*set_elapsed)(unsigned long value);\n    void (*set_offset)(size_t value);\n    void (*configure)(int setting, intptr_t value);\n    codec_action_t (*get_command)(intptr_t *param);\n    void (*yield)(void);\n};\nextern struct codec_api *ci;\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/platform.h" "#pragma once\n#include \"codecs.h\"\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codeclib.h" "#pragma once\n#include \"codecs.h\"\n#define DEBUGF(...) ((void)0)\n#define LOGF(...) ((void)0)\n#define LIKELY(x) __builtin_expect(!!(x), 1)\n#define UNLIKELY(x) __builtin_expect(!!(x), 0)\n#define letoh16(x) (x)\n#define letoh32(x) (x)\n#define htole16(x) (x)\n#define htole32(x) (x)\n#define swap32(x) __builtin_bswap32(x)\n#define swap16(x) __builtin_bswap16(x)\n#define Q15(x) ((int)((x) * 32768.0))\n#define Q31(x) ((int)((x) * 2147483648.0))\nstatic inline int av_log2(unsigned int v) { int n = 0; while (v >>= 1) ++n; return n; }\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codecs/lib/codeclib.h" "#pragma once\n#include \"${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codeclib.h\"\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/rb_wma_bridge.c" "#include \"asf.h\"\n#include \"wmadec.h\"\nint32_t fixmul32b(int32_t x, int32_t y) { return (int32_t)(((int64_t)x * (int64_t)y) >> 31); }\nstatic const uint8_t *g_buf = NULL; static size_t g_sz = 0, g_pos = 0;\nstatic struct mp3entry g_id3; static struct codec_api g_ci; struct codec_api *ci = &g_ci;\nstatic void* rb_req(size_t *r, size_t req) { size_t av = (g_pos < g_sz) ? (g_sz - g_pos) : 0; *r = (req < av) ? req : av; return (void*)(g_buf + g_pos); }\nstatic size_t rb_read(void *p, size_t s) { size_t av = (g_pos < g_sz) ? (g_sz - g_pos) : 0; size_t c = (s < av) ? s : av; if (c) { memcpy(p, g_buf + g_pos, c); g_pos += c; } return c; }\nstatic void rb_adv(size_t a) { g_pos = (g_pos + a <= g_sz) ? (g_pos + a) : g_sz; }\nstatic bool rb_seek(size_t n) { if (n > g_sz) return false; g_pos = n; return true; }\nstatic void rb_noop(void) {} static void rb_el(unsigned long v) { (void)v; } static void rb_off(size_t v) { (void)v; }\nstatic void rb_cfg(int s, intptr_t v) { (void)s; (void)v; } static codec_action_t rb_cmd(intptr_t *p) { (void)p; return CODEC_ACTION_NULL; }\nint wma_decode_mem_to_pcm16(const uint8_t *data, size_t size, int16_t **out_pcm, size_t *out_samples, int *out_rate, int *out_ch) {\n    if (!data || size < 64) return -1;\n    g_buf = data; g_sz = size; g_pos = 0; memset(&g_id3, 0, sizeof(g_id3)); g_id3.filesize = (off_t)size;\n    g_ci.filesize = (off_t)size; g_ci.id3 = &g_id3; g_ci.request_buffer = rb_req; g_ci.read_filebuf = rb_read;\n    g_ci.advance_buffer = rb_adv; g_ci.seek_buffer = rb_seek; g_ci.seek_complete = rb_noop;\n    g_ci.set_elapsed = rb_el; g_ci.set_offset = rb_off; g_ci.configure = rb_cfg; g_ci.get_command = rb_cmd; g_ci.yield = rb_noop;\n    asf_waveformatex_t wfx; memset(&wfx, 0, sizeof(wfx));\n    static const uint8_t aud_guid[16] = {0x40,0x9E,0x69,0xF8,0x4D,0x5B,0xCF,0x11,0xA8,0xFD,0x00,0x80,0x5F,0x5C,0x44,0x2B};\n    static const uint8_t dat_guid[16] = {0x36,0x26,0xB2,0x75,0x8E,0x66,0xCF,0x11,0xA6,0xD9,0x00,0xAA,0x00,0x62,0xCE,0x6C};\n    size_t data_off = 0;\n    for (size_t i = 0; i + 78 < size; ++i) {\n        if (memcmp(data + i, aud_guid, 16) == 0) {\n            const uint8_t *wf = data + i + 54;\n            memcpy(&wfx.codec_id, wf, 2); memcpy(&wfx.channels, wf + 2, 2); memcpy(&wfx.rate, wf + 4, 4);\n            memcpy(&wfx.bitrate, wf + 8, 4); wfx.bitrate *= 8; memcpy(&wfx.blockalign, wf + 12, 2);\n            memcpy(&wfx.bitspersample, wf + 14, 2); memcpy(&wfx.datalen, wf + 16, 2);\n            if (wfx.datalen <= 6) memcpy(wfx.data, wf + 18, wfx.datalen);\n        } else if (memcmp(data + i, dat_guid, 16) == 0) { data_off = i + 50; break; }\n    }\n    if (data_off == 0 || wfx.blockalign <= 0 || wfx.rate == 0) return -1;\n    WMADecodeContext ctx; memset(&ctx, 0, sizeof(ctx));\n    if (wma_decode_init(&ctx, &wfx) < 0) return -1;\n    *out_rate = (int)wfx.rate; *out_ch = (wfx.channels > 1) ? 2 : 1;\n    size_t cap = 65536, cnt = 0; int16_t *pcm = (int16_t*)malloc(cap * sizeof(int16_t));\n    int32_t frame_out[2][4096]; ctx.frame_out = &frame_out;\n    for (size_t p = data_off; p + (size_t)wfx.blockalign <= size; p += (size_t)wfx.blockalign) {\n        const uint8_t *blk = data + p;\n        if (wma_decode_superframe_init(&ctx, blk, wfx.blockalign) > 0) {\n            int got = 0;\n            while ((got = wma_decode_superframe_frame(&ctx, blk, wfx.blockalign)) > 0) {\n                size_t need = (size_t)(got * (*out_ch));\n                if (cnt + need > cap) { cap = (cnt + need) * 2; pcm = (int16_t*)realloc(pcm, cap * sizeof(int16_t)); }\n                for (int s = 0; s < got; ++s) for (int c = 0; c < *out_ch; ++c) {\n                    int32_t v = frame_out[c][s] >> 16;\n                    pcm[cnt++] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));\n                }\n            }\n        }\n    }\n    *out_pcm = pcm; *out_samples = cnt; return (cnt > 0) ? 0 : -1;\n}\n")
add_library(rockbox_wma STATIC
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma/wmadeci.c"
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma/wmafixed.c"
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib/ffmpeg_bitstream.c"
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib/fft-ffmpeg.c"
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib/mdct.c"
    "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib/mdct_lookup.c"
    "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/rb_wma_bridge.c"
)
target_compile_definitions(rockbox_wma PRIVATE ICONST_ATTR= ICODE_ATTR= IBSS_ATTR= MEM_ALIGN_ATTR=)
target_compile_options(rockbox_wma PRIVATE -include "${CMAKE_CURRENT_BINARY_DIR}/rb_shim/codeclib.h")
target_include_directories(rockbox_wma BEFORE PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/rb_shim")
target_include_directories(rockbox_wma PUBLIC "${TP_DIR}/rockbox_wma/lib/rbcodec" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libwma" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/libasf" "${TP_DIR}/rockbox_wma/lib/rbcodec/codecs/lib")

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
    native_app_glue android log mediandk EGL GLESv3 z webp ogg vorbis vorbisfile opus opusfile theoradec rockbox_wma libwebm
    "${TP_DIR}/libvpx/build_${ANDROID_ABI}/libvpx.a"
    "${TP_DIR}/openh264/build_${ANDROID_ABI}/libopenh264.a"
)
