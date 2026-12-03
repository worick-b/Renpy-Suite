#pragma once

#include "AudioTools.hpp"
#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <unordered_set>

namespace ShawarmaSuite {

struct VideoProbeInfo {
    bool valid = false;
    int32_t width = 0;
    int32_t height = 0;
    int32_t bitrateKbps = 0;
    float fps = 30.0f;
};

class VideoTools {
public:
    static std::unordered_set<std::string> LoadHistory(const fs::path& histPath) {
        std::unordered_set<std::string> set;
        std::ifstream in(histPath);
        std::string line;
        while (std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) set.insert(line);
        }
        return set;
    }

    static void AppendHistory(const fs::path& histPath, const fs::path& videoPath) {
        std::ofstream out(histPath, std::ios::app);
        if (out.is_open()) out << videoPath.string() << '\n';
    }

    static VideoProbeInfo ProbeVideo(const fs::path& srcPath) {
        VideoProbeInfo info{};
        int fd = open(srcPath.c_str(), O_RDONLY);
        if (fd < 0) return info;
        struct FdGuard { int f; ~FdGuard() { if (f >= 0) close(f); } } guard{fd};

        off_t sz = lseek(fd, 0, SEEK_END);
        lseek(fd, 0, SEEK_SET);
        if (sz <= 0) return info;

        auto extDel = [](AMediaExtractor* p) { if (p) AMediaExtractor_delete(p); };
        std::unique_ptr<AMediaExtractor, decltype(extDel)> ext(AMediaExtractor_new(), extDel);
        if (!ext || AMediaExtractor_setDataSourceFd(ext.get(), fd, 0, sz) != AMEDIA_OK) return info;

        auto fmtDel = [](AMediaFormat* p) { if (p) AMediaFormat_delete(p); };
        std::unique_ptr<AMediaFormat, decltype(fmtDel)> fmt(nullptr, fmtDel);

        size_t tracks = AMediaExtractor_getTrackCount(ext.get());
        for (size_t i = 0; i < tracks; ++i) {
            fmt.reset(AMediaExtractor_getTrackFormat(ext.get(), i));
            const char* mime = nullptr;
            if (!fmt || !AMediaFormat_getString(fmt.get(), AMEDIAFORMAT_KEY_MIME, &mime) || !mime) continue;
            if (std::string_view(mime).rfind("video/", 0) == 0 && !info.valid) {
                AMediaFormat_getInt32(fmt.get(), AMEDIAFORMAT_KEY_WIDTH, &info.width);
                AMediaFormat_getInt32(fmt.get(), AMEDIAFORMAT_KEY_HEIGHT, &info.height);
                int32_t br = 0;
                if (AMediaFormat_getInt32(fmt.get(), AMEDIAFORMAT_KEY_BIT_RATE, &br)) info.bitrateKbps = br / 1000;
                int32_t rateInt = 0;
                float rateFloat = 0.0f;
                if (AMediaFormat_getFloat(fmt.get(), AMEDIAFORMAT_KEY_FRAME_RATE, &rateFloat) && rateFloat > 0.1f) info.fps = rateFloat;
                else if (AMediaFormat_getInt32(fmt.get(), AMEDIAFORMAT_KEY_FRAME_RATE, &rateInt) && rateInt > 0) info.fps = static_cast<float>(rateInt);
                info.valid = (info.width > 0 && info.height > 0);
            }
        }
        return info;
    }

    static std::pair<int32_t, int32_t> CalcTargetResolution(int32_t iw, int32_t ih) noexcept {
        if (iw <= 0 || ih <= 0) return {1280, 720};
        int32_t ow = iw, oh = ih;
        if (iw >= ih && iw > 1920) {
            ow = 1920;
            oh = static_cast<int32_t>(std::round((static_cast<double>(ih) * 1920.0) / iw));
        } else if (ih > iw && ih > 1080) {
            oh = 1080;
            ow = static_cast<int32_t>(std::round((static_cast<double>(iw) * 1080.0) / ih));
        }
        return {std::max(2, (ow / 2) * 2), std::max(2, (oh / 2) * 2)};
    }

    static void ScaleToI420(const uint8_t* src, int32_t srcW, int32_t srcH, int32_t srcStride, int32_t srcSliceH,
                            int32_t srcColorFmt, uint8_t* dst, int32_t dstW, int32_t dstH) noexcept {
        if (!src || !dst || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return;
        const bool isSemiPlanar = (srcColorFmt == 21 || srcColorFmt == 0x7FA30C00 || srcColorFmt == 0x7FA30C04);
        const uint8_t* srcUV = src + static_cast<size_t>(srcStride) * static_cast<size_t>(srcSliceH);
        const uint8_t* srcVPlanar = srcUV + static_cast<size_t>(srcStride / 2) * static_cast<size_t>(srcSliceH / 2);

        uint8_t* dstU = dst + static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
        uint8_t* dstV = dstU + static_cast<size_t>(dstW / 2) * static_cast<size_t>(dstH / 2);

        for (int32_t y = 0; y < dstH; ++y) {
            int32_t sy = static_cast<int32_t>((static_cast<int64_t>(y) * srcH) / dstH);
            const uint8_t* sRow = src + static_cast<size_t>(sy) * static_cast<size_t>(srcStride);
            uint8_t* dRow = dst + static_cast<size_t>(y) * static_cast<size_t>(dstW);
            for (int32_t x = 0; x < dstW; ++x) {
                int32_t sx = static_cast<int32_t>((static_cast<int64_t>(x) * srcW) / dstW);
                *(dRow + x) = *(sRow + sx);
            }
        }
        int32_t dstCW = dstW / 2, dstCH = dstH / 2;
        int32_t srcCW = srcW / 2, srcCH = srcH / 2;
        for (int32_t y = 0; y < dstCH; ++y) {
            int32_t sy = static_cast<int32_t>((static_cast<int64_t>(y) * srcCH) / dstCH);
            uint8_t* dURow = dstU + static_cast<size_t>(y) * static_cast<size_t>(dstCW);
            uint8_t* dVRow = dstV + static_cast<size_t>(y) * static_cast<size_t>(dstCW);
            if (isSemiPlanar) {
                const uint8_t* sRow = srcUV + static_cast<size_t>(sy) * static_cast<size_t>(srcStride);
                for (int32_t x = 0; x < dstCW; ++x) {
                    int32_t sx = static_cast<int32_t>((static_cast<int64_t>(x) * srcCW) / dstCW);
                    *(dURow + x) = *(sRow + sx * 2);
                    *(dVRow + x) = *(sRow + sx * 2 + 1);
                }
            } else {
                const uint8_t* sURow = srcUV + static_cast<size_t>(sy) * static_cast<size_t>(srcStride / 2);
                const uint8_t* sVRow = srcVPlanar + static_cast<size_t>(sy) * static_cast<size_t>(srcStride / 2);
                for (int32_t x = 0; x < dstCW; ++x) {
                    int32_t sx = static_cast<int32_t>((static_cast<int64_t>(x) * srcCW) / dstCW);
                    *(dURow + x) = *(sURow + sx);
                    *(dVRow + x) = *(sVRow + sx);
                }
            }
        }
    }

    static bool TranscodeVideoToWebM(const fs::path& srcPath, const fs::path& dstPath, const VideoProbeInfo& probe, SuiteState& state) {
        int inFd = open(srcPath.c_str(), O_RDONLY);
        if (inFd < 0) return false;
        struct FdGuard { int fd; ~FdGuard() { if (fd >= 0) close(fd); } } inGuard{inFd};

        off_t sz = lseek(inFd, 0, SEEK_END);
        lseek(inFd, 0, SEEK_SET);
        if (sz <= 0) return false;

        auto extDel = [](AMediaExtractor* p) { if (p) AMediaExtractor_delete(p); };
        std::unique_ptr<AMediaExtractor, decltype(extDel)> vExt(AMediaExtractor_new(), extDel);
        std::unique_ptr<AMediaExtractor, decltype(extDel)> aExt(AMediaExtractor_new(), extDel);
        if (!vExt || !aExt || AMediaExtractor_setDataSourceFd(vExt.get(), inFd, 0, sz) != AMEDIA_OK ||
            AMediaExtractor_setDataSourceFd(aExt.get(), inFd, 0, sz) != AMEDIA_OK) return false;

        auto fmtDel = [](AMediaFormat* p) { if (p) AMediaFormat_delete(p); };
        std::unique_ptr<AMediaFormat, decltype(fmtDel)> vInFmt(nullptr, fmtDel), aInFmt(nullptr, fmtDel);
        int vTrack = -1, aTrack = -1;
        const char* vMime = nullptr;
        const char* aMime = nullptr;
        int32_t srcRate = 48000, chCount = 2;

        size_t tracks = AMediaExtractor_getTrackCount(vExt.get());
        for (size_t i = 0; i < tracks; ++i) {
            AMediaFormat* f = AMediaExtractor_getTrackFormat(vExt.get(), i);
            const char* m = nullptr;
            if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m) {
                std::string_view mv(m);
                if (mv.rfind("video/", 0) == 0 && vTrack < 0) { vTrack = static_cast<int>(i); vMime = m; vInFmt.reset(f); continue; }
                if (mv.rfind("audio/", 0) == 0 && aTrack < 0) {
                    aTrack = static_cast<int>(i); aMime = m; aInFmt.reset(f);
                    AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &srcRate);
                    AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &chCount);
                    continue;
                }
            }
            if (f) AMediaFormat_delete(f);
        }
        if (vTrack < 0 || !vMime) return false;
        AMediaExtractor_selectTrack(vExt.get(), static_cast<size_t>(vTrack));
        if (aTrack >= 0) AMediaExtractor_selectTrack(aExt.get(), static_cast<size_t>(aTrack));

        auto res = CalcTargetResolution(probe.width, probe.height);
        int32_t outW = res.first, outH = res.second;
        int32_t outFps = (probe.fps > 30.1f) ? 30 : std::max(1, static_cast<int32_t>(std::round(probe.fps)));
        int32_t targetBitrate = std::clamp((outW * outH * outFps) / 14, 250000, 1200000);

        auto codecDel = [](AMediaCodec* p) { if (p) { AMediaCodec_stop(p); AMediaCodec_delete(p); } };
        std::unique_ptr<AMediaCodec, decltype(codecDel)> vDec(AMediaCodec_createDecoderByType(vMime), codecDel);
        AMediaFormat_setInt32(vInFmt.get(), AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7F420888);
        if (!vDec || AMediaCodec_configure(vDec.get(), vInFmt.get(), nullptr, nullptr, 0) != AMEDIA_OK) return false;

        std::unique_ptr<AMediaFormat, decltype(fmtDel)> vEncFmt(AMediaFormat_new(), fmtDel);
        AMediaFormat_setString(vEncFmt.get(), AMEDIAFORMAT_KEY_MIME, "video/x-vnd.on2.vp9");
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_WIDTH, outW);
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_HEIGHT, outH);
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_COLOR_FORMAT, 19);
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_BIT_RATE, targetBitrate);
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_FRAME_RATE, outFps);
        AMediaFormat_setInt32(vEncFmt.get(), AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 2);

        std::unique_ptr<AMediaCodec, decltype(codecDel)> vEnc(AMediaCodec_createEncoderByType("video/x-vnd.on2.vp9"), codecDel);
        if (!vEnc || AMediaCodec_configure(vEnc.get(), vEncFmt.get(), nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK) return false;

        int32_t targetCh = std::clamp(chCount, 1, 2);
        std::unique_ptr<AMediaCodec, decltype(codecDel)> aDec(nullptr, codecDel), aEnc(nullptr, codecDel);
        if (aTrack >= 0 && aMime) {
            aDec.reset(AMediaCodec_createDecoderByType(aMime));
            if (aDec && AMediaCodec_configure(aDec.get(), aInFmt.get(), nullptr, nullptr, 0) == AMEDIA_OK) {
                std::unique_ptr<AMediaFormat, decltype(fmtDel)> aEncFmt(AMediaFormat_new(), fmtDel);
                AMediaFormat_setString(aEncFmt.get(), AMEDIAFORMAT_KEY_MIME, "audio/opus");
                AMediaFormat_setInt32(aEncFmt.get(), AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
                AMediaFormat_setInt32(aEncFmt.get(), AMEDIAFORMAT_KEY_CHANNEL_COUNT, targetCh);
                AMediaFormat_setInt32(aEncFmt.get(), AMEDIAFORMAT_KEY_BIT_RATE, 32000);
                aEnc.reset(AMediaCodec_createEncoderByType("audio/opus"));
                if (!aEnc || AMediaCodec_configure(aEnc.get(), aEncFmt.get(), nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) != AMEDIA_OK) {
                    aDec.reset(); aEnc.reset();
                }
            } else { aDec.reset(); }
        }

        int outFd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (outFd < 0) return false;
        struct OutGuard { int f; ~OutGuard() { if (f >= 0) close(f); } } outGuard{outFd};

        auto muxDel = [](AMediaMuxer* p) { if (p) { AMediaMuxer_stop(p); AMediaMuxer_delete(p); } };
        std::unique_ptr<AMediaMuxer, decltype(muxDel)> mux(AMediaMuxer_new(outFd, AMEDIAMUXER_OUTPUT_FORMAT_WEBM), muxDel);
        if (!mux || AMediaCodec_start(vDec.get()) != AMEDIA_OK || AMediaCodec_start(vEnc.get()) != AMEDIA_OK) return false;
        if (aDec && aEnc && (AMediaCodec_start(aDec.get()) != AMEDIA_OK || AMediaCodec_start(aEnc.get()) != AMEDIA_OK)) {
            aDec.reset(); aEnc.reset();
        }

        bool vExtDone = false, vDecDone = false, vEncDone = false;
        bool aExtDone = !aDec, aDecDone = !aDec, aEncDone = !aEnc;
        ssize_t vMuxIdx = -1, aMuxIdx = -1;
        bool muxStarted = false;
        int64_t nextKeepPtsUs = 0;
        const int64_t frameStepUs = (probe.fps > 30.1f) ? 33333LL : 0LL;
        AMediaCodecBufferInfo info{};
        std::vector<int16_t> resampledPcm;

        auto tryStartMux = [&]() {
            if (!muxStarted && vMuxIdx >= 0 && (!aEnc || aMuxIdx >= 0)) {
                if (AMediaMuxer_start(mux.get()) == AMEDIA_OK) muxStarted = true;
            }
        };

        while ((!vEncDone || !aEncDone) && !state.cancelRequested.load()) {
            if (!vExtDone) {
                ssize_t inIdx = AMediaCodec_dequeueInputBuffer(vDec.get(), 2000);
                if (inIdx >= 0) {
                    size_t cap = 0;
                    uint8_t* dst = AMediaCodec_getInputBuffer(vDec.get(), static_cast<size_t>(inIdx), &cap);
                    ssize_t r = dst ? AMediaExtractor_readSampleData(vExt.get(), dst, cap) : -1;
                    if (r < 0) {
                        AMediaCodec_queueInputBuffer(vDec.get(), static_cast<size_t>(inIdx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        vExtDone = true;
                    } else {
                        int64_t pts = std::max<int64_t>(0, AMediaExtractor_getSampleTime(vExt.get()));
                        AMediaCodec_queueInputBuffer(vDec.get(), static_cast<size_t>(inIdx), 0, static_cast<size_t>(r), static_cast<uint64_t>(pts), 0);
                        AMediaExtractor_advance(vExt.get());
                    }
                }
            }
            if (!vDecDone) {
                ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(vDec.get(), &info, 2000);
                if (outIdx >= 0) {
                    bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                    bool keep = eos || (frameStepUs == 0) || (info.presentationTimeUs >= nextKeepPtsUs);
                    if (keep && info.size > 0) {
                        if (frameStepUs > 0 && !eos) nextKeepPtsUs = info.presentationTimeUs + frameStepUs;
                        ssize_t encIn = AMediaCodec_dequeueInputBuffer(vEnc.get(), 10000);
                        if (encIn >= 0) {
                            size_t sCap = 0, dCap = 0;
                            uint8_t* sPtr = AMediaCodec_getOutputBuffer(vDec.get(), static_cast<size_t>(outIdx), &sCap);
                            uint8_t* dPtr = AMediaCodec_getInputBuffer(vEnc.get(), static_cast<size_t>(encIn), &dCap);
                            AMediaFormat* dFmt = AMediaCodec_getOutputFormat(vDec.get());
                            int32_t stride = probe.width, sliceH = probe.height, colorFmt = 21;
                            if (dFmt) {
                                AMediaFormat_getInt32(dFmt, AMEDIAFORMAT_KEY_STRIDE, &stride);
                                AMediaFormat_getInt32(dFmt, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &sliceH);
                                AMediaFormat_getInt32(dFmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, &colorFmt);
                                AMediaFormat_delete(dFmt);
                            }
                            size_t outBytes = static_cast<size_t>(outW) * static_cast<size_t>(outH) * 3 / 2;
                            if (sPtr && dPtr && dCap >= outBytes) {
                                ScaleToI420(sPtr + info.offset, probe.width, probe.height,
                                            std::max(stride, probe.width), std::max(sliceH, probe.height),
                                            colorFmt, dPtr, outW, outH);
                                AMediaCodec_queueInputBuffer(vEnc.get(), static_cast<size_t>(encIn), 0, outBytes,
                                                             static_cast<uint64_t>(info.presentationTimeUs),
                                                             eos ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0);
                            }
                        }
                    } else if (eos) {
                        ssize_t encIn = AMediaCodec_dequeueInputBuffer(vEnc.get(), 10000);
                        if (encIn >= 0) AMediaCodec_queueInputBuffer(vEnc.get(), static_cast<size_t>(encIn), 0, 0, static_cast<uint64_t>(info.presentationTimeUs), AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    }
                    AMediaCodec_releaseOutputBuffer(vDec.get(), static_cast<size_t>(outIdx), false);
                    if (eos) vDecDone = true;
                }
            }

            if (!vEncDone) {
                ssize_t vOut = AMediaCodec_dequeueOutputBuffer(vEnc.get(), &info, 2000);
                if (vOut == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                    AMediaFormat* f = AMediaCodec_getOutputFormat(vEnc.get());
                    vMuxIdx = AMediaMuxer_addTrack(mux.get(), f);
                    AMediaFormat_delete(f);
                    tryStartMux();
                } else if (vOut >= 0) {
                    size_t bSz = 0;
                    uint8_t* bPtr = AMediaCodec_getOutputBuffer(vEnc.get(), static_cast<size_t>(vOut), &bSz);
                    if (muxStarted && info.size > 0 && bPtr && (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        AMediaMuxer_writeSampleData(mux.get(), static_cast<size_t>(vMuxIdx), bPtr, &info);
                    }
                    if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) vEncDone = true;
                    AMediaCodec_releaseOutputBuffer(vEnc.get(), static_cast<size_t>(vOut), false);
                }
            }
            auto drainAudioEncoder = [&]() {
                AMediaCodecBufferInfo aeInfo{};
                while (!aEncDone) {
                    ssize_t aeOut = AMediaCodec_dequeueOutputBuffer(aEnc.get(), &aeInfo, 1000);
                    if (aeOut == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                        AMediaFormat* f = AMediaCodec_getOutputFormat(aEnc.get());
                        aMuxIdx = AMediaMuxer_addTrack(mux.get(), f);
                        AMediaFormat_delete(f);
                        tryStartMux();
                    } else if (aeOut >= 0) {
                        size_t bSz = 0;
                        uint8_t* bPtr = AMediaCodec_getOutputBuffer(aEnc.get(), static_cast<size_t>(aeOut), &bSz);
                        if (muxStarted && aeInfo.size > 0 && bPtr && (aeInfo.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) == 0) {
                            AMediaMuxer_writeSampleData(mux.get(), static_cast<size_t>(aMuxIdx), bPtr + aeInfo.offset, &aeInfo);
                        }
                        if ((aeInfo.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) aEncDone = true;
                        AMediaCodec_releaseOutputBuffer(aEnc.get(), static_cast<size_t>(aeOut), false);
                    } else {
                        break;
                    }
                }
            };

            if (!aExtDone) {
                ssize_t aIn = AMediaCodec_dequeueInputBuffer(aDec.get(), 2000);
                if (aIn >= 0) {
                    size_t cap = 0;
                    uint8_t* dst = AMediaCodec_getInputBuffer(aDec.get(), static_cast<size_t>(aIn), &cap);
                    ssize_t r = dst ? AMediaExtractor_readSampleData(aExt.get(), dst, cap) : -1;
                    if (r < 0) {
                        AMediaCodec_queueInputBuffer(aDec.get(), static_cast<size_t>(aIn), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        aExtDone = true;
                    } else {
                        int64_t pts = std::max<int64_t>(0, AMediaExtractor_getSampleTime(aExt.get()));
                        AMediaCodec_queueInputBuffer(aDec.get(), static_cast<size_t>(aIn), 0, static_cast<size_t>(r), static_cast<uint64_t>(pts), 0);
                        AMediaExtractor_advance(aExt.get());
                    }
                }
            }
            if (!aDecDone) {
                ssize_t aOut = AMediaCodec_dequeueOutputBuffer(aDec.get(), &info, 2000);
                if (aOut >= 0) {
                    size_t pSz = 0;
                    uint8_t* pPtr = AMediaCodec_getOutputBuffer(aDec.get(), static_cast<size_t>(aOut), &pSz);
                    bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                    size_t sFrames = (info.size > 0 && targetCh > 0) ? (static_cast<size_t>(info.size) / (2 * static_cast<size_t>(targetCh))) : 0;
                    AudioTools::ResamplePcm16To48k(reinterpret_cast<const int16_t*>(pPtr + info.offset), sFrames, srcRate, targetCh, resampledPcm);
                    const auto* rawBytes = reinterpret_cast<const uint8_t*>(resampledPcm.data());
                    size_t totB = resampledPcm.size() * sizeof(int16_t), offB = 0;
                    while ((offB < totB || (eos && totB == 0)) && !state.cancelRequested.load()) {
                        ssize_t aeIn = AMediaCodec_dequeueInputBuffer(aEnc.get(), 2000);
                        if (aeIn < 0) {
                            drainAudioEncoder();
                            continue;
                        }
                        size_t aeCap = 0;
                        uint8_t* aeDst = AMediaCodec_getInputBuffer(aEnc.get(), static_cast<size_t>(aeIn), &aeCap);
                        size_t cp = std::min(aeCap, totB - offB);
                        if (cp > 0 && rawBytes && aeDst) std::memcpy(aeDst, rawBytes + offB, cp);
                        offB += cp;
                        uint32_t flg = (eos && offB >= totB) ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0;
                        AMediaCodec_queueInputBuffer(aEnc.get(), static_cast<size_t>(aeIn), 0, cp, static_cast<uint64_t>(info.presentationTimeUs), flg);
                        drainAudioEncoder();
                        if (eos && totB == 0) break;
                    }
                    AMediaCodec_releaseOutputBuffer(aDec.get(), static_cast<size_t>(aOut), false);
                    if (eos) aDecDone = true;
                }
            }
            if (!aEncDone) drainAudioEncoder();
        }
        return muxStarted && !state.cancelRequested.load();
    }

    static void RunConvertVideos(SuiteState& state) {
        state.activeTaskName = "Convertendo Vídeos (WebM VP9)";
        const std::unordered_set<std::string> targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        const fs::path histPath = state.currentDir / "suite_historico.txt";
        auto history = LoadHistory(histPath);
        std::vector<fs::path> videos;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;
        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            std::string ext = FileTools::ToLower(it->path().extension().string());
            if (targetExts.find(ext) != targetExts.end() && history.find(it->path().string()) == history.end()) videos.push_back(it->path());
        }
        int total = static_cast<int>(videos.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum vídeo novo encontrado."); return; }

        state.AppendLog("[+] Total Vídeos: " + std::to_string(total) + ". Codificando VP9 + Opus...");
        int okCount = 0;
        for (const auto& src : videos) {
            if (state.cancelRequested.load()) break;
            VideoProbeInfo probe = ProbeVideo(src);
            std::string ext = FileTools::ToLower(src.extension().string());
            if (ext == ".webm" && probe.valid && probe.fps <= 30.1f && probe.bitrateKbps > 0 && probe.bitrateKbps <= 1000) {
                AppendHistory(histPath, src);
                state.progressCurrent.fetch_add(1);
                continue;
            }
            fs::path finalDst = src;
            finalDst.replace_extension(".webm");
            fs::path tmpDst = (ext == ".webm") ? fs::path(src.string() + ".tmp_webm") : finalDst;

            if (probe.valid && TranscodeVideoToWebM(src, tmpDst, probe, state) && fs::exists(tmpDst, ec) && fs::file_size(tmpDst, ec) > 0) {
                fs::remove(src, ec);
                if (tmpDst != finalDst) fs::rename(tmpDst, finalDst, ec);
                AppendHistory(histPath, finalDst);
                ++okCount;
            } else {
                fs::remove(tmpDst, ec);
                if (!state.cancelRequested.load()) state.AppendLog("[-] Falha: " + src.filename().string());
            }
            state.progressCurrent.fetch_add(1);
        }
        if (state.cancelRequested.load()) state.AppendLog("[!] Vídeos cancelados.");
        else state.AppendLog("[✓] Vídeos concluídos: " + std::to_string(okCount) + "/" + std::to_string(total));
    }
};

} // namespace ShawarmaSuite
