#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <unistd.h>
#include <cstring>
#include <memory>
#include <unordered_set>

namespace ShawarmaSuite {

class AudioTools {
public:
    static bool TranscodeFileToOpus(const fs::path& srcPath, const fs::path& dstPath) {
        int inFd = open(srcPath.c_str(), O_RDONLY);
        if (inFd < 0) return false;
        struct FdGuard { int fd; ~FdGuard() { if (fd >= 0) close(fd); } } inGuard{inFd};

        off_t fileSize = lseek(inFd, 0, SEEK_END);
        lseek(inFd, 0, SEEK_SET);
        if (fileSize <= 0) return false;

        auto extDel = [](AMediaExtractor* p) { if (p) AMediaExtractor_delete(p); };
        std::unique_ptr<AMediaExtractor, decltype(extDel)> extractor(AMediaExtractor_new(), extDel);
        if (!extractor || AMediaExtractor_setDataSourceFd(extractor.get(), inFd, 0, fileSize) != AMEDIA_OK) {
            return false;
        }

        size_t trackCount = AMediaExtractor_getTrackCount(extractor.get());
        int audioTrack = -1;
        const char* inMime = nullptr;
        int32_t sampleRate = 48000;
        int32_t channelCount = 2;

        auto fmtDel = [](AMediaFormat* p) { if (p) AMediaFormat_delete(p); };
        std::unique_ptr<AMediaFormat, decltype(fmtDel)> inFmt(nullptr, fmtDel);

        for (size_t i = 0; i < trackCount; ++i) {
            inFmt.reset(AMediaExtractor_getTrackFormat(extractor.get(), i));
            if (inFmt && AMediaFormat_getString(inFmt.get(), AMEDIAFORMAT_KEY_MIME, &inMime) && inMime) {
                if (std::string_view(inMime).rfind("audio/", 0) == 0) {
                    audioTrack = static_cast<int>(i);
                    AMediaFormat_getInt32(inFmt.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, &sampleRate);
                    AMediaFormat_getInt32(inFmt.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channelCount);
                    break;
                }
            }
        }
        if (audioTrack < 0 || !inMime) return false;
        AMediaExtractor_selectTrack(extractor.get(), static_cast<size_t>(audioTrack));

        auto codecDel = [](AMediaCodec* p) { if (p) { AMediaCodec_stop(p); AMediaCodec_delete(p); } };
        std::unique_ptr<AMediaCodec, decltype(codecDel)> decoder(AMediaCodec_createDecoderByType(inMime), codecDel);
        if (!decoder || AMediaCodec_configure(decoder.get(), inFmt.get(), nullptr, nullptr, 0) != AMEDIA_OK) {
            return false;
        }

        std::unique_ptr<AMediaFormat, decltype(fmtDel)> encFmt(AMediaFormat_new(), fmtDel);
        AMediaFormat_setString(encFmt.get(), AMEDIAFORMAT_KEY_MIME, "audio/opus");
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, sampleRate);
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, channelCount);
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_BIT_RATE, 32000);

        std::unique_ptr<AMediaCodec, decltype(codecDel)> encoder(AMediaCodec_createEncoderByType("audio/opus"), codecDel);
        if (!encoder || AMediaCodec_configure(encoder.get(), encFmt.get(), nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK) {
            return false;
        }

        int outFd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (outFd < 0) return false;
        FdGuard outGuard{outFd};

        auto muxDel = [](AMediaMuxer* p) { if (p) { AMediaMuxer_stop(p); AMediaMuxer_delete(p); } };
        std::unique_ptr<AMediaMuxer, decltype(muxDel)> muxer(AMediaMuxer_new(outFd, AMEDIAMUXER_OUTPUT_FORMAT_OGG), muxDel);
        if (!muxer) return false;

        if (AMediaCodec_start(decoder.get()) != AMEDIA_OK || AMediaCodec_start(encoder.get()) != AMEDIA_OK) {
            return false;
        }
        return PumpAudioLoop(extractor.get(), decoder.get(), encoder.get(), muxer.get());
    }

    static bool PumpAudioLoop(AMediaExtractor* ext, AMediaCodec* dec, AMediaCodec* enc, AMediaMuxer* mux) {
        bool extDone = false, decDone = false, encDone = false, muxStarted = false;
        ssize_t muxTrack = -1;
        AMediaCodecBufferInfo info{};

        while (!encDone) {
            if (!extDone) {
                ssize_t inIdx = AMediaCodec_dequeueInputBuffer(dec, 5000);
                if (inIdx >= 0) {
                    size_t cap = 0;
                    uint8_t* dst = AMediaCodec_getInputBuffer(dec, static_cast<size_t>(inIdx), &cap);
                    ssize_t sampleSz = dst ? AMediaExtractor_readSampleData(ext, dst, cap) : -1;
                    if (sampleSz < 0) {
                        AMediaCodec_queueInputBuffer(dec, static_cast<size_t>(inIdx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        extDone = true;
                    } else {
                        int64_t pts = AMediaExtractor_getSampleTime(ext);
                        AMediaCodec_queueInputBuffer(dec, static_cast<size_t>(inIdx), 0, static_cast<size_t>(sampleSz), static_cast<uint64_t>(pts), 0);
                        AMediaExtractor_advance(ext);
                    }
                }
            }
            if (!decDone) {
                ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(dec, &info, 5000);
                if (outIdx >= 0) {
                    size_t pcmSz = 0;
                    uint8_t* pcmPtr = AMediaCodec_getOutputBuffer(dec, static_cast<size_t>(outIdx), &pcmSz);
                    bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                    size_t offset = 0;
                    while (offset < static_cast<size_t>(info.size) || (eos && info.size == 0)) {
                        ssize_t encIn = AMediaCodec_dequeueInputBuffer(enc, 10000);
                        if (encIn < 0) continue;
                        size_t encCap = 0;
                        uint8_t* encDst = AMediaCodec_getInputBuffer(enc, static_cast<size_t>(encIn), &encCap);
                        size_t chunk = std::min(encCap, static_cast<size_t>(info.size) - offset);
                        if (chunk > 0 && pcmPtr && encDst) {
                            std::memcpy(encDst, pcmPtr + info.offset + offset, chunk);
                        }
                        offset += chunk;
                        uint32_t flg = (eos && offset >= static_cast<size_t>(info.size)) ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0;
                        AMediaCodec_queueInputBuffer(enc, static_cast<size_t>(encIn), 0, chunk, static_cast<uint64_t>(info.presentationTimeUs), flg);
                        if (eos && info.size == 0) break;
                    }
                    AMediaCodec_releaseOutputBuffer(dec, static_cast<size_t>(outIdx), false);
                    if (eos) decDone = true;
                }
            }
            ssize_t encOut = AMediaCodec_dequeueOutputBuffer(enc, &info, 5000);
            if (encOut == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* outFmt = AMediaCodec_getOutputFormat(enc);
                muxTrack = AMediaMuxer_addTrack(mux, outFmt);
                AMediaFormat_delete(outFmt);
                if (muxTrack >= 0 && AMediaMuxer_start(mux) == AMEDIA_OK) muxStarted = true;
            } else if (encOut >= 0) {
                size_t bitSz = 0;
                uint8_t* bitPtr = AMediaCodec_getOutputBuffer(enc, static_cast<size_t>(encOut), &bitSz);
                if (muxStarted && info.size > 0 && bitPtr && (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) == 0) {
                    AMediaMuxer_writeSampleData(mux, static_cast<size_t>(muxTrack), bitPtr, &info);
                }
                if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) encDone = true;
                AMediaCodec_releaseOutputBuffer(enc, static_cast<size_t>(encOut), false);
            }
        }
        return muxStarted;
    }

    static void RunConvertAudios(SuiteState& state) {
        state.activeTaskName = "Convertendo para Opus (32k)";
        const std::unordered_set<std::string> targetExts = {".mp3", ".wav", ".wma", ".ogg", ".opus"};
        std::vector<fs::path> audios;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) {
                audios.push_back(it->path());
            }
        }

        int total = static_cast<int>(audios.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum áudio encontrado."); return; }

        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Codificando via NDK MediaCodec...");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code localEc;
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= audios.size()) break;
                const fs::path& src = audios.at(idx);
                fs::path finalDst = src;
                finalDst.replace_extension(".opus");
                fs::path tmpDst = (FileTools::ToLower(src.extension().string()) == ".opus")
                    ? fs::path(src.string() + ".tmp_opus")
                    : finalDst;

                if (TranscodeFileToOpus(src, tmpDst) && fs::exists(tmpDst, localEc) && fs::file_size(tmpDst, localEc) > 0) {
                    fs::remove(src, localEc);
                    if (tmpDst != finalDst) fs::rename(tmpDst, finalDst, localEc);
                    okCount.fetch_add(1);
                } else {
                    fs::remove(tmpDst, localEc);
                    state.AppendLog("[-] Falha: " + src.filename().string());
                }
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 2; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog("[✓] Áudios concluídos: " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }
};

} // namespace ShawarmaSuite
