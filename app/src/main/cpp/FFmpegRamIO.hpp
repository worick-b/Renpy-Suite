#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

namespace WorickBSuite {

namespace fs = std::filesystem;

struct RamBufferStream {
    std::vector<uint8_t> data;
    size_t pos = 0;

    bool LoadFromFile(const fs::path& p) {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in.is_open()) return false;
        std::streamsize sz = in.tellg();
        if (sz <= 0) return false;
        data.resize(static_cast<size_t>(sz));
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(data.data()), sz);
        pos = 0;
        return in.gcount() == sz;
    }

    static int ReadPacket(void* opaque, uint8_t* buf, int bufSize) {
        auto* st = static_cast<RamBufferStream*>(opaque);
        if (!st || st->pos >= st->data.size()) return AVERROR_EOF;
        size_t avail = st->data.size() - st->pos;
        size_t n = std::min(avail, static_cast<size_t>(bufSize));
        std::memcpy(buf, st->data.data() + st->pos, n);
        st->pos += n;
        return static_cast<int>(n);
    }

    static int WritePacket(void* opaque, const uint8_t* buf, int bufSize) {
        auto* st = static_cast<RamBufferStream*>(opaque);
        if (!st || !buf || bufSize <= 0) return 0;
        size_t endPos = st->pos + static_cast<size_t>(bufSize);
        if (endPos > st->data.size()) st->data.resize(endPos);
        std::memcpy(st->data.data() + st->pos, buf, static_cast<size_t>(bufSize));
        st->pos = endPos;
        return bufSize;
    }

    static int64_t SeekPacket(void* opaque, int64_t offset, int whence) {
        auto* st = static_cast<RamBufferStream*>(opaque);
        if (!st) return AVERROR(EINVAL);
        if (whence == AVSEEK_SIZE) return static_cast<int64_t>(st->data.size());
        int64_t target = 0;
        if (whence == SEEK_SET) target = offset;
        else if (whence == SEEK_CUR) target = static_cast<int64_t>(st->pos) + offset;
        else if (whence == SEEK_END) target = static_cast<int64_t>(st->data.size()) + offset;
        else return AVERROR(EINVAL);
        if (target < 0) return AVERROR(EINVAL);
        st->pos = static_cast<size_t>(target);
        return target;
    }

    AVIOContext* CreateAvio(int writeFlag) {
        constexpr int kBufSize = 32768;
        auto* avioBuf = static_cast<uint8_t*>(av_malloc(kBufSize));
        if (!avioBuf) return nullptr;
        return avio_alloc_context(
            avioBuf, kBufSize, writeFlag, this,
            writeFlag ? nullptr : &RamBufferStream::ReadPacket,
            writeFlag ? &RamBufferStream::WritePacket : nullptr,
            &RamBufferStream::SeekPacket
        );
    }

    static void DestroyAvio(AVIOContext*& ctx) {
        if (!ctx) return;
        av_freep(&ctx->buffer);
        avio_context_free(&ctx);
    }
};

} // namespace WorickBSuite

