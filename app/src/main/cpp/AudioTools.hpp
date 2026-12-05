#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#include <ogg/ogg.h>
#include <opus/opus.h>
#include <opus/opusfile.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <unordered_set>
#include <vector>

namespace ShawarmaSuite {

struct PcmBuffer {
    std::vector<int16_t> samples;
    int32_t sampleRate = 48000;
    int32_t channels = 2;
};

struct MemCursor {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
};

class AudioTools {
public:
    static bool LoadFileToRam(const fs::path& p, std::vector<uint8_t>& out) {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in.is_open()) return false;
        std::streamsize sz = in.tellg();
        if (sz <= 0) return false;
        out.resize(static_cast<size_t>(sz));
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(out.data()), sz);
        return in.gcount() == sz;
    }

    static bool DecodeMp3FromRam(const std::vector<uint8_t>& ram, PcmBuffer& out) {
        drmp3_config cfg{};
        drmp3_uint64 frames = 0;
        int16_t* raw = drmp3_open_memory_and_read_pcm_frames_s16(ram.data(), ram.size(), &cfg, &frames, nullptr);
        if (!raw || frames == 0 || cfg.channels == 0) {
            if (raw) drmp3_free(raw, nullptr);
            return false;
        }
        out.sampleRate = static_cast<int32_t>(cfg.sampleRate);
        out.channels = static_cast<int32_t>(cfg.channels);
        size_t total = static_cast<size_t>(frames) * static_cast<size_t>(cfg.channels);
        out.samples.assign(raw, raw + total);
        drmp3_free(raw, nullptr);
        return true;
    }

    static bool DecodeWavFromRam(const std::vector<uint8_t>& ram, PcmBuffer& out) {
        unsigned int ch = 0, rate = 0;
        drwav_uint64 frames = 0;
        int16_t* raw = drwav_open_memory_and_read_pcm_frames_s16(ram.data(), ram.size(), &ch, &rate, &frames, nullptr);
        if (!raw || frames == 0 || ch == 0) {
            if (raw) drwav_free(raw, nullptr);
            return false;
        }
        out.sampleRate = static_cast<int32_t>(rate);
        out.channels = static_cast<int32_t>(ch);
        size_t total = static_cast<size_t>(frames) * static_cast<size_t>(ch);
        out.samples.assign(raw, raw + total);
        drwav_free(raw, nullptr);
        return true;
    }

    static bool DecodeOpusFromRam(const std::vector<uint8_t>& ram, PcmBuffer& out) {
        int err = 0;
        auto del = [](OggOpusFile* p) { if (p) op_free(p); };
        std::unique_ptr<OggOpusFile, decltype(del)> of(op_open_memory(ram.data(), ram.size(), &err), del);
        if (!of || err != 0) return false;
        out.sampleRate = 48000;
        out.channels = std::clamp(op_channel_count(of.get(), -1), 1, 2);
        std::vector<int16_t> chunk(5760 * static_cast<size_t>(out.channels), 0);
        while (true) {
            int ret = (out.channels == 2)
                ? op_read_stereo(of.get(), chunk.data(), static_cast<int>(chunk.size()))
                : op_read(of.get(), chunk.data(), static_cast<int>(chunk.size()), nullptr);
            if (ret <= 0) break;
            out.samples.insert(out.samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(ret * out.channels));
        }
        return !out.samples.empty();
    }

    static bool DecodeVorbisFromRam(const std::vector<uint8_t>& ram, PcmBuffer& out) {
        MemCursor cur{ram.data(), ram.size(), 0};
        ov_callbacks cb{};
        cb.read_func = [](void* ptr, size_t sz, size_t nmemb, void* ds) -> size_t {
            auto* c = static_cast<MemCursor*>(ds);
            size_t want = sz * nmemb;
            size_t avail = (c->pos < c->size) ? (c->size - c->pos) : 0;
            size_t cp = std::min(want, avail);
            if (cp > 0) { std::memcpy(ptr, c->data + c->pos, cp); c->pos += cp; }
            return (sz > 0) ? (cp / sz) : 0;
        };
        cb.seek_func = [](void* ds, ogg_int64_t off, int whence) -> int {
            auto* c = static_cast<MemCursor*>(ds);
            int64_t next = (whence == SEEK_SET) ? off : (whence == SEEK_CUR ? static_cast<int64_t>(c->pos) + off : static_cast<int64_t>(c->size) + off);
            if (next < 0 || static_cast<size_t>(next) > c->size) return -1;
            c->pos = static_cast<size_t>(next);
            return 0;
        };
        cb.close_func = [](void*) -> int { return 0; };
        cb.tell_func = [](void* ds) -> long { return static_cast<long>(static_cast<MemCursor*>(ds)->pos); };

        OggVorbis_File vf{};
        if (ov_open_callbacks(&cur, &vf, nullptr, 0, cb) < 0) return false;
        vorbis_info* vi = ov_info(&vf, -1);
        if (!vi || vi->channels <= 0) { ov_clear(&vf); return false; }
        out.sampleRate = static_cast<int32_t>(vi->rate);
        out.channels = vi->channels;

        std::vector<char> buf(8192, 0);
        int bitstream = 0;
        while (true) {
            long ret = ov_read(&vf, buf.data(), static_cast<int>(buf.size()), 0, 2, 1, &bitstream);
            if (ret <= 0) break;
            const auto* sPtr = reinterpret_cast<const int16_t*>(buf.data());
            out.samples.insert(out.samples.end(), sPtr, sPtr + (static_cast<size_t>(ret) / sizeof(int16_t)));
        }
        ov_clear(&vf);
        return !out.samples.empty();
    }

    static bool DecodeWmaFromRam(const std::vector<uint8_t>& ram, PcmBuffer& out) {
        extern "C" {
            #include "asf.h"
            #include "wmadec.h"
        }
        asf_waveformatex_t wfx{};
        MemCursor cur{ram.data(), ram.size(), 0};
        if (asf_read_header_mem(cur.data, cur.size, &wfx, &cur.pos) < 0) return false;
        WMADecodeContext ctx{};
        if (wma_decode_init(&ctx, &wfx) < 0) return false;
        out.sampleRate = static_cast<int32_t>(wfx.rate);
        out.channels = std::clamp<int32_t>(wfx.channels, 1, 2);

        std::vector<int16_t> frameOut(8192, 0);
        while (cur.pos + wfx.blockalign <= cur.size) {
            int got = 0;
            int used = wma_decode_superframe_init(&ctx, cur.data + cur.pos, wfx.blockalign);
            if (used > 0 && wma_decode_superframe_frame(&ctx, frameOut.data(), &got, cur.data + cur.pos, wfx.blockalign) >= 0 && got > 0) {
                out.samples.insert(out.samples.end(), frameOut.begin(), frameOut.begin() + static_cast<std::ptrdiff_t>(got * out.channels));
            }
            cur.pos += wfx.blockalign;
        }
        return !out.samples.empty();
    }

    static void NormalizeTo48kStereoOrMono(const PcmBuffer& in, PcmBuffer& out) {
        int32_t targetCh = std::clamp(in.channels, 1, 2);
        out.sampleRate = 48000;
        out.channels = targetCh;
        size_t inFrames = (in.channels > 0) ? (in.samples.size() / static_cast<size_t>(in.channels)) : 0;
        if (inFrames == 0 || in.sampleRate <= 0) { out.samples.clear(); return; }

        size_t dstFrames = (in.sampleRate == 48000)
            ? inFrames
            : static_cast<size_t>((static_cast<uint64_t>(inFrames) * 48000ULL) / static_cast<uint64_t>(in.sampleRate));
        out.samples.resize(dstFrames * static_cast<size_t>(targetCh));

        for (size_t i = 0; i < dstFrames; ++i) {
            double srcPos = (in.sampleRate == 48000) ? static_cast<double>(i) : (static_cast<double>(i) * in.sampleRate) / 48000.0;
            size_t i0 = std::min(static_cast<size_t>(srcPos), inFrames - 1);
            size_t i1 = std::min(i0 + 1, inFrames - 1);
            double frac = srcPos - static_cast<double>(i0);
            for (int32_t c = 0; c < targetCh; ++c) {
                size_t srcC = std::min<size_t>(static_cast<size_t>(c), static_cast<size_t>(in.channels - 1));
                int16_t s0 = in.samples.at(i0 * static_cast<size_t>(in.channels) + srcC);
                int16_t s1 = in.samples.at(i1 * static_cast<size_t>(in.channels) + srcC);
                out.samples.at(i * static_cast<size_t>(targetCh) + static_cast<size_t>(c)) = static_cast<int16_t>(s0 + (s1 - s0) * frac);
            }
        }
    }

    static void AppendOggPage(ogg_stream_state& os, std::vector<uint8_t>& outRam, bool flush) {
        ogg_page og{};
        while ((flush ? ogg_stream_flush(&os, &og) : ogg_stream_pageout(&os, &og)) != 0) {
            outRam.insert(outRam.end(), og.header, og.header + og.header_len);
            outRam.insert(outRam.end(), og.body, og.body + og.body_len);
        }
    }

    static bool EncodePcmToOpusRam(const PcmBuffer& pcm, std::vector<uint8_t>& outOggOpus) {
        outOggOpus.clear();
        if (pcm.samples.empty() || pcm.sampleRate != 48000 || (pcm.channels != 1 && pcm.channels != 2)) return false;

        int err = 0;
        auto encDel = [](OpusEncoder* p) { if (p) opus_encoder_destroy(p); };
        std::unique_ptr<OpusEncoder, decltype(encDel)> enc(opus_encoder_create(48000, pcm.channels, OPUS_APPLICATION_AUDIO, &err), encDel);
        if (!enc || err != OPUS_OK) return false;
        opus_encoder_ctl(enc.get(), OPUS_SET_BITRATE(32000));

        ogg_stream_state os{};
        if (ogg_stream_init(&os, 0x52454E50) != 0) return false;

        std::array<uint8_t, 19> head = {'O','p','u','s','H','e','a','d', 1, static_cast<uint8_t>(pcm.channels), 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0};
        ogg_packet opHead{head.data(), static_cast<long>(head.size()), 1, 0, 0, 0};
        ogg_stream_packetin(&os, &opHead);
        AppendOggPage(os, outOggOpus, true);

        std::array<uint8_t, 16> tags = {'O','p','u','s','T','a','g','s', 0, 0, 0, 0, 0, 0, 0, 0};
        ogg_packet opTags{tags.data(), static_cast<long>(tags.size()), 0, 0, 0, 1};
        ogg_stream_packetin(&os, &opTags);
        AppendOggPage(os, outOggOpus, true);

        constexpr size_t kFrameSize = 960;
        const size_t totalFrames = pcm.samples.size() / static_cast<size_t>(pcm.channels);
        std::vector<int16_t> frameBuf(kFrameSize * static_cast<size_t>(pcm.channels), 0);
        std::vector<uint8_t> pktBuf(4000, 0);
        int64_t granule = 0, pktNo = 2;

        for (size_t pos = 0; pos < totalFrames; pos += kFrameSize) {
            size_t avail = std::min(kFrameSize, totalFrames - pos);
            std::fill(frameBuf.begin(), frameBuf.end(), 0);
            std::copy_n(pcm.samples.begin() + static_cast<std::ptrdiff_t>(pos * static_cast<size_t>(pcm.channels)),
                        avail * static_cast<size_t>(pcm.channels), frameBuf.begin());

            opus_int32 nb = opus_encode(enc.get(), frameBuf.data(), static_cast<int>(kFrameSize), pktBuf.data(), static_cast<opus_int32>(pktBuf.size()));
            if (nb < 0) { ogg_stream_clear(&os); return false; }

            bool isLast = (pos + kFrameSize >= totalFrames);
            granule += static_cast<int64_t>(avail);
            ogg_packet op{pktBuf.data(), nb, 0, isLast ? 1L : 0L, granule, pktNo++};
            ogg_stream_packetin(&os, &op);
            AppendOggPage(os, outOggOpus, isLast);
        }
        ogg_stream_clear(&os);
        return !outOggOpus.empty();
    }

    static bool TranscodeAudioRamToDisk(const fs::path& srcPath, const fs::path& dstPath) {
        std::vector<uint8_t> inRam;
        if (!LoadFileToRam(srcPath, inRam)) return false;

        std::string ext = FileTools::ToLower(srcPath.extension().string());
        PcmBuffer rawPcm;
        bool decoded = false;
        if (ext == ".mp3") decoded = DecodeMp3FromRam(inRam, rawPcm);
        else if (ext == ".wav") decoded = DecodeWavFromRam(inRam, rawPcm);
        else if (ext == ".ogg") decoded = DecodeVorbisFromRam(inRam, rawPcm);
        else if (ext == ".opus") decoded = DecodeOpusFromRam(inRam, rawPcm);
        else if (ext == ".wma") decoded = DecodeWmaFromRam(inRam, rawPcm);

        if (!decoded) return false;
        inRam.clear();
        inRam.shrink_to_fit();

        PcmBuffer pcm48;
        NormalizeTo48kStereoOrMono(rawPcm, pcm48);
        rawPcm.samples.clear();

        std::vector<uint8_t> outRam;
        if (!EncodePcmToOpusRam(pcm48, outRam)) return false;

        std::ofstream out(dstPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(outRam.data()), static_cast<std::streamsize>(outRam.size()));
        out.close();
        std::error_code ec;
        return fs::exists(dstPath, ec) && fs::file_size(dstPath, ec) > 0;
    }

    static void RunConvertAudios(SuiteState& state) {
        state.activeTaskName = "Convertendo para Opus (32k)";
        const std::unordered_set<std::string> targetExts = {".mp3", ".wav", ".wma", ".ogg", ".opus"};
        std::vector<fs::path> audios;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) audios.push_back(it->path());
        }
        int total = static_cast<int>(audios.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum áudio encontrado."); return; }

        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Codificando em RAM (4 threads)...");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};
        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code locEc;
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= audios.size()) break;
                const fs::path& src = audios.at(idx);
                fs::path finalDst = src;
                finalDst.replace_extension(".opus");
                fs::path tmpDst = (FileTools::ToLower(src.extension().string()) == ".opus") ? fs::path(src.string() + ".tmp_opus") : finalDst;

                if (TranscodeAudioRamToDisk(src, tmpDst)) {
                    fs::remove(src, locEc);
                    if (tmpDst != finalDst) fs::rename(tmpDst, finalDst, locEc);
                    okCount.fetch_add(1);
                } else {
                    fs::remove(tmpDst, locEc);
                    if (!state.cancelRequested.load()) state.AppendLog("[-] Falha: " + src.filename().string());
                }
                state.progressCurrent.fetch_add(1);
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog(state.cancelRequested.load() ? "[!] Áudios cancelados." : ("[✓] Áudios concluídos: " + std::to_string(okCount.load()) + "/" + std::to_string(total)));
    }
};

} // namespace ShawarmaSuite
