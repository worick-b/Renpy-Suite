#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_set>

namespace ShawarmaSuite {

class AudioTools {
public:
    static void ResamplePcm16To48k(const int16_t* src, size_t srcFrames, int32_t srcRate, int32_t channels,
                                   std::vector<int16_t>& outPcm) {
        outPcm.clear();
        if (!src || srcFrames == 0 || srcRate <= 0 || channels <= 0) return;
        if (srcRate == 48000) {
            outPcm.assign(src, src + srcFrames * static_cast<size_t>(channels));
            return;
        }
        size_t dstFrames = static_cast<size_t>((static_cast<uint64_t>(srcFrames) * 48000ULL) / static_cast<uint64_t>(srcRate));
        if (dstFrames == 0) return;
        outPcm.resize(dstFrames * static_cast<size_t>(channels));

        for (size_t i = 0; i < dstFrames; ++i) {
            double srcPos = (static_cast<double>(i) * static_cast<double>(srcRate)) / 48000.0;
            size_t idx0 = static_cast<size_t>(srcPos);
            size_t idx1 = std::min(idx0 + 1, srcFrames - 1);
            double frac = srcPos - static_cast<double>(idx0);

            for (int32_t c = 0; c < channels; ++c) {
                int16_t s0 = *(src + idx0 * static_cast<size_t>(channels) + static_cast<size_t>(c));
                int16_t s1 = *(src + idx1 * static_cast<size_t>(channels) + static_cast<size_t>(c));
                double val = static_cast<double>(s0) + (static_cast<double>(s1) - static_cast<double>(s0)) * frac;
                *(outPcm.data() + i * static_cast<size_t>(channels) + static_cast<size_t>(c)) = static_cast<int16_t>(val);
            }
        }
    }

    static bool TranscodeFileToOpus(const fs::path& srcPath, const fs::path& dstPath, SuiteState& state) {
        int inFd = open(srcPath.c_str(), O_RDONLY);
        if (inFd < 0) return false;
        struct FdGuard { int fd; ~FdGuard() { if (fd >= 0) close(fd); } } inGuard{inFd};

        off_t fileSize = lseek(inFd, 0, SEEK_END);
        lseek(inFd, 0, SEEK_SET);
        if (fileSize <= 0) return false;

        auto extDel = [](AMediaExtractor* p) { if (p) AMediaExtractor_delete(p); };
        std::unique_ptr<AMediaExtractor, decltype(extDel)> extractor(AMediaExtractor_new(), extDel);
        if (!extractor || AMediaExtractor_setDataSourceFd(extractor.get(), inFd, 0, fileSize) != AMEDIA_OK) return false;

        size_t trackCount = AMediaExtractor_getTrackCount(extractor.get());
        int audioTrack = -1;
        const char* inMime = nullptr;
        int32_t srcRate = 48000;
        int32_t channels = 2;

        auto fmtDel = [](AMediaFormat* p) { if (p) AMediaFormat_delete(p); };
        std::unique_ptr<AMediaFormat, decltype(fmtDel)> inFmt(nullptr, fmtDel);

        for (size_t i = 0; i < trackCount; ++i) {
            inFmt.reset(AMediaExtractor_getTrackFormat(extractor.get(), i));
            if (inFmt && AMediaFormat_getString(inFmt.get(), AMEDIAFORMAT_KEY_MIME, &inMime) && inMime) {
                if (std::string_view(inMime).rfind("audio/", 0) == 0) {
                    audioTrack = static_cast<int>(i);
                    AMediaFormat_getInt32(inFmt.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, &srcRate);
                    AMediaFormat_getInt32(inFmt.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels);
                    break;
                }
            }
        }
        if (audioTrack < 0 || !inMime) return false;
        AMediaExtractor_selectTrack(extractor.get(), static_cast<size_t>(audioTrack));

        auto codecDel = [](AMediaCodec* p) { if (p) { AMediaCodec_stop(p); AMediaCodec_delete(p); } };
        std::unique_ptr<AMediaCodec, decltype(codecDel)> decoder(AMediaCodec_createDecoderByType(inMime), codecDel);
        if (!decoder || AMediaCodec_configure(decoder.get(), inFmt.get(), nullptr, nullptr, 0) != AMEDIA_OK) return false;

        int32_t targetCh = std::clamp(channels, 1, 2);
        std::unique_ptr<AMediaFormat, decltype(fmtDel)> encFmt(AMediaFormat_new(), fmtDel);
        AMediaFormat_setString(encFmt.get(), AMEDIAFORMAT_KEY_MIME, "audio/opus");
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, targetCh);
        AMediaFormat_setInt32(encFmt.get(), AMEDIAFORMAT_KEY_BIT_RATE, 32000);

        std::unique_ptr<AMediaCodec, decltype(codecDel)> encoder(AMediaCodec_createEncoderByType("audio/opus"), codecDel);
        if (!encoder || AMediaCodec_configure(encoder.get(), encFmt.get(), nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK) return false;

        int outFd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (outFd < 0) return false;
        FdGuard outGuard{outFd};

        auto muxDel = [](AMediaMuxer* p) { if (p) { AMediaMuxer_stop(p); AMediaMuxer_delete(p); } };
        std::unique_ptr<AMediaMuxer, decltype(muxDel)> muxer(AMediaMuxer_new(outFd, static_cast<OutputFormat>(4)), muxDel);
        if (!muxer || AMediaCodec_start(decoder.get()) != AMEDIA_OK || AMediaCodec_start(encoder.get()) != AMEDIA_OK) return false;

        return PumpAudioLoop(extractor.get(), decoder.get(), encoder.get(), muxer.get(), srcRate, targetCh, state);
    }

    static bool PumpAudioLoop(AMediaExtractor* ext, AMediaCodec* dec, AMediaCodec* enc, AMediaMuxer* mux,
                              int32_t srcRate, int32_t channels, SuiteState& state) {
        bool extDone = false, decDone = false, encDone = false, muxStarted = false;
        ssize_t muxTrack = -1;
        AMediaCodecBufferInfo info{};
        std::vector<int16_t> resampled;

        auto drainEncoder = [&]() {
            AMediaCodecBufferInfo encInfo{};
            while (!encDone) {
                ssize_t encOut = AMediaCodec_dequeueOutputBuffer(enc, &encInfo, 1000);
                if (encOut == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                    AMediaFormat* outFmt = AMediaCodec_getOutputFormat(enc);
                    muxTrack = AMediaMuxer_addTrack(mux, outFmt);
                    AMediaFormat_delete(outFmt);
                    if (muxTrack >= 0 && AMediaMuxer_start(mux) == AMEDIA_OK) muxStarted = true;
                } else if (encOut >= 0) {
                    size_t bitSz = 0;
                    uint8_t* bitPtr = AMediaCodec_getOutputBuffer(enc, static_cast<size_t>(encOut), &bitSz);
                    if (muxStarted && encInfo.size > 0 && bitPtr && (encInfo.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        AMediaMuxer_writeSampleData(mux, static_cast<size_t>(muxTrack), bitPtr + encInfo.offset, &encInfo);
                    }
                    if ((encInfo.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) encDone = true;
                    AMediaCodec_releaseOutputBuffer(enc, static_cast<size_t>(encOut), false);
                } else {
                    break;
                }
            }
        };

        while (!encDone && !state.cancelRequested.load()) {
            if (!extDone) {
                ssize_t inIdx = AMediaCodec_dequeueInputBuffer(dec, 2000);
                if (inIdx >= 0) {
                    size_t cap = 0;
                    uint8_t* dst = AMediaCodec_getInputBuffer(dec, static_cast<size_t>(inIdx), &cap);
                    ssize_t sampleSz = dst ? AMediaExtractor_readSampleData(ext, dst, cap) : -1;
                    if (sampleSz < 0) {
                        AMediaCodec_queueInputBuffer(dec, static_cast<size_t>(inIdx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        extDone = true;
                    } else {
                        int64_t pts = std::max<int64_t>(0, AMediaExtractor_getSampleTime(ext));
                        AMediaCodec_queueInputBuffer(dec, static_cast<size_t>(inIdx), 0, static_cast<size_t>(sampleSz), static_cast<uint64_t>(pts), 0);
                        AMediaExtractor_advance(ext);
                    }
                }
            }
            if (!decDone) {
                ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(dec, &info, 2000);
                if (outIdx >= 0) {
                    size_t pcmSz = 0;
                    uint8_t* pcmPtr = AMediaCodec_getOutputBuffer(dec, static_cast<size_t>(outIdx), &pcmSz);
                    bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                    size_t srcFrames = (info.size > 0 && channels > 0) ? (static_cast<size_t>(info.size) / (2 * static_cast<size_t>(channels))) : 0;
                    ResamplePcm16To48k(reinterpret_cast<const int16_t*>(pcmPtr + info.offset), srcFrames, srcRate, channels, resampled);

                    const auto* rawBytes = reinterpret_cast<const uint8_t*>(resampled.data());
                    size_t totalBytes = resampled.size() * sizeof(int16_t);
                    size_t offset = 0;
                    while ((offset < totalBytes || (eos && totalBytes == 0)) && !state.cancelRequested.load()) {
                        ssize_t encIn = AMediaCodec_dequeueInputBuffer(enc, 2000);
                        if (encIn < 0) {
                            drainEncoder();
                            continue;
                        }
                        size_t encCap = 0;
                        uint8_t* encDst = AMediaCodec_getInputBuffer(enc, static_cast<size_t>(encIn), &encCap);
                        size_t chunk = std::min(encCap, totalBytes - offset);
                        if (chunk > 0 && rawBytes && encDst) std::memcpy(encDst, rawBytes + offset, chunk);
                        offset += chunk;
                        uint32_t flg = (eos && offset >= totalBytes) ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0;
                        AMediaCodec_queueInputBuffer(enc, static_cast<size_t>(encIn), 0, chunk, static_cast<uint64_t>(info.presentationTimeUs), flg);
                        drainEncoder();
                        if (eos && totalBytes == 0) break;
                    }
                    AMediaCodec_releaseOutputBuffer(dec, static_cast<size_t>(outIdx), false);
                    if (eos) decDone = true;
                }
            }
            drainEncoder();
        }
        return muxStarted && !state.cancelRequested.load();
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

        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Codificando para 48kHz Opus...");
        int okCount = 0;
        for (const auto& src : audios) {
            if (state.cancelRequested.load()) break;
            fs::path finalDst = src;
            finalDst.replace_extension(".opus");
            fs::path tmpDst = (FileTools::ToLower(src.extension().string()) == ".opus")
                ? fs::path(src.string() + ".tmp_opus") : finalDst;

            if (TranscodeFileToOpus(src, tmpDst, state) && fs::exists(tmpDst, ec) && fs::file_size(tmpDst, ec) > 0) {
                fs::remove(src, ec);
                if (tmpDst != finalDst) fs::rename(tmpDst, finalDst, ec);
                ++okCount;
            } else {
                fs::remove(tmpDst, ec);
                if (!state.cancelRequested.load()) state.AppendLog("[-] Falha: " + src.filename().string());
            }
            state.progressCurrent.fetch_add(1);
        }
        if (state.cancelRequested.load()) state.AppendLog("[!] Áudios cancelados.");
        else state.AppendLog("[✓] Áudios concluídos: " + std::to_string(okCount) + "/" + std::to_string(total));
    }
};

} // namespace ShawarmaSuite
