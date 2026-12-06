#pragma once

#include "AudioTools.hpp"
#include "FileTools.hpp"
#include "SuiteCore.hpp"

#include <vpx/vpx_decoder.h>
#include <vpx/vpx_encoder.h>
#include <vpx/vp8dx.h>
#include <vpx/vp8cx.h>
#include <theora/theoradec.h>
#include <vorbis/codec.h>
#include <wels/codec_api.h>
#include <mkvparser/mkvparser.h>
#include <mkvparser/mkvreader.h>
#include <mkvmuxer/mkvmuxer.h>

#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <unordered_set>
#include <vector>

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

    static void ScalePlanesToI420(const uint8_t* yPtr, const uint8_t* uPtr, const uint8_t* vPtr,
                                  int32_t srcW, int32_t srcH, int32_t strideY, int32_t strideUV,
                                  std::vector<uint8_t>& outI420, int32_t dstW, int32_t dstH) {
        size_t ySz = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
        size_t uvSz = static_cast<size_t>(dstW / 2) * static_cast<size_t>(dstH / 2);
        if (outI420.size() != ySz + uvSz * 2) outI420.resize(ySz + uvSz * 2);
        uint8_t* dstY = outI420.data();
        uint8_t* dstU = dstY + ySz;
        uint8_t* dstV = dstU + uvSz;
        int32_t dstCW = dstW / 2, dstCH = dstH / 2, srcCW = srcW / 2, srcCH = srcH / 2;

        if (srcW == dstW && srcH == dstH) {
            for (int32_t y = 0; y < dstH; ++y) std::memcpy(dstY + static_cast<size_t>(y) * dstW, yPtr + static_cast<size_t>(y) * strideY, dstW);
            for (int32_t y = 0; y < dstCH; ++y) {
                std::memcpy(dstU + static_cast<size_t>(y) * dstCW, uPtr + static_cast<size_t>(y) * strideUV, dstCW);
                std::memcpy(dstV + static_cast<size_t>(y) * dstCW, vPtr + static_cast<size_t>(y) * strideUV, dstCW);
            }
            return;
        }
        uint32_t stepX = (static_cast<uint32_t>(srcW) << 16) / static_cast<uint32_t>(dstW);
        uint32_t stepY = (static_cast<uint32_t>(srcH) << 16) / static_cast<uint32_t>(dstH);
        for (int32_t y = 0; y < dstH; ++y) {
            const uint8_t* sRow = yPtr + static_cast<size_t>((static_cast<uint32_t>(y) * stepY) >> 16) * strideY;
            uint8_t* dRow = dstY + static_cast<size_t>(y) * dstW;
            uint32_t sx = 0;
            for (int32_t x = 0; x < dstW; ++x, sx += stepX) *(dRow + x) = *(sRow + (sx >> 16));
        }
        uint32_t stepCX = (static_cast<uint32_t>(srcCW) << 16) / static_cast<uint32_t>(dstCW);
        uint32_t stepCY = (static_cast<uint32_t>(srcCH) << 16) / static_cast<uint32_t>(dstCH);
        for (int32_t y = 0; y < dstCH; ++y) {
            size_t sy = static_cast<size_t>((static_cast<uint32_t>(y) * stepCY) >> 16) * strideUV;
            const uint8_t* sURow = uPtr + sy;
            const uint8_t* sVRow = vPtr + sy;
            uint8_t* dURow = dstU + static_cast<size_t>(y) * dstCW;
            uint8_t* dVRow = dstV + static_cast<size_t>(y) * dstCW;
            uint32_t sx = 0;
            for (int32_t x = 0; x < dstCW; ++x, sx += stepCX) {
                size_t ix = sx >> 16;
                *(dURow + x) = *(sURow + ix);
                *(dVRow + x) = *(sVRow + ix);
            }
        }
    }

    class RamMkvWriter final : public mkvmuxer::IMkvWriter {
        std::vector<uint8_t>& out;
        size_t pos = 0;
    public:
        explicit RamMkvWriter(std::vector<uint8_t>& dst) noexcept : out(dst) {}
        mkvmuxer::int32 Write(const void* buf, mkvmuxer::uint32 len) override {
            if (!buf || len == 0) return 0;
            if (pos + len > out.size()) out.resize(pos + len);
            std::memcpy(out.data() + pos, buf, len);
            pos += len;
            return 0;
        }
        mkvmuxer::int64 Position() const override { return static_cast<mkvmuxer::int64>(pos); }
        mkvmuxer::int32 Position(mkvmuxer::int64 p) override {
            if (p < 0) return -1;
            pos = static_cast<size_t>(p);
            if (pos > out.size()) out.resize(pos);
            return 0;
        }
        bool Seekable() const override { return true; }
        void ElementStartNotify(mkvmuxer::uint64, mkvmuxer::int64) override {}
    };
	
	static void MuxOpusTrack(mkvmuxer::Segment& mux, const PcmBuffer& rawAudio) {
        if (rawAudio.samples.empty()) return;
        PcmBuffer pcm48;
        AudioTools::NormalizeTo48kStereoOrMono(rawAudio, pcm48);
        if (pcm48.samples.empty()) return;
        int err = 0;
        auto del = [](OpusEncoder* p) { if (p) opus_encoder_destroy(p); };
        std::unique_ptr<OpusEncoder, decltype(del)> aEnc(opus_encoder_create(48000, pcm48.channels, OPUS_APPLICATION_AUDIO, &err), del);
        if (!aEnc || err != OPUS_OK) return;
        opus_encoder_ctl(aEnc.get(), OPUS_SET_BITRATE(32000));
        opus_encoder_ctl(aEnc.get(), OPUS_SET_COMPLEXITY(5));
        uint64_t aTid = mux.AddAudioTrack(48000, pcm48.channels, 2);
        auto* aTrack = static_cast<mkvmuxer::AudioTrack*>(mux.GetTrackByNumber(aTid));
        if (!aTrack) return;
        aTrack->set_codec_id(mkvmuxer::Tracks::kOpusCodecId);
        std::array<uint8_t, 19> hd = {'O','p','u','s','H','e','a','d', 1, static_cast<uint8_t>(pcm48.channels), 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0};
        aTrack->SetCodecPrivate(hd.data(), hd.size());
        size_t tot = pcm48.samples.size() / static_cast<size_t>(pcm48.channels);
        std::vector<int16_t> inB(960 * static_cast<size_t>(pcm48.channels), 0);
        std::vector<uint8_t> outB(4000, 0);
        for (size_t p = 0; p < tot; p += 960) {
            size_t av = std::min<size_t>(960, tot - p);
            std::fill(inB.begin(), inB.end(), 0);
            std::copy_n(pcm48.samples.begin() + static_cast<std::ptrdiff_t>(p * static_cast<size_t>(pcm48.channels)), av * static_cast<size_t>(pcm48.channels), inB.begin());
            opus_int32 nb = opus_encode(aEnc.get(), inB.data(), 960, outB.data(), static_cast<opus_int32>(outB.size()));
            if (nb > 0) mux.AddFrame(outB.data(), static_cast<size_t>(nb), aTid, (static_cast<uint64_t>(p) * 1000000000ULL) / 48000ULL, true);
        }
    }

    class Vp9RamStreamEncoder {
        vpx_codec_ctx_t enc{};
        std::unique_ptr<RamMkvWriter> writer;
        mkvmuxer::Segment mux;
        vpx_image_t raw{};
        std::vector<uint8_t> i420Buf;
        uint64_t vTid = 0;
        int32_t dstW = 0, dstH = 0;
        int64_t lastPtsUs = -1, stepUs = 0;
        bool active = false;

        void DrainPackets() {
            vpx_codec_iter_t it = nullptr;
            const vpx_codec_cx_pkt_t* pkt = nullptr;
            while ((pkt = vpx_codec_get_cx_data(&enc, &it)) != nullptr) {
                if (pkt->kind == VPX_CODEC_CX_FRAME_PKT) {
                    bool kf = (pkt->data.frame.flags & VPX_FRAME_IS_KEY) != 0;
                    mux.AddFrame(static_cast<const uint8_t*>(pkt->data.frame.buf), pkt->data.frame.sz, vTid, static_cast<uint64_t>(pkt->data.frame.pts) * 1000ULL, kf);
                }
            }
        }
    public:
        ~Vp9RamStreamEncoder() { if (active) vpx_codec_destroy(&enc); }

        bool Open(std::vector<uint8_t>& outWebm, int32_t srcW, int32_t srcH, float fps) {
            outWebm.clear();
            auto res = CalcTargetResolution(srcW, srcH);
            dstW = res.first; dstH = res.second;
            stepUs = (fps > 30.1f) ? 33333LL : 0LL;

            vpx_codec_enc_cfg_t cfg{};
            if (vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &cfg, 0) != VPX_CODEC_OK) return false;
            cfg.g_w = static_cast<unsigned int>(dstW); cfg.g_h = static_cast<unsigned int>(dstH);
            cfg.g_timebase.num = 1; cfg.g_timebase.den = 1000000; cfg.g_threads = 4;
            cfg.rc_end_usage = VPX_CQ; cfg.rc_target_bitrate = 0; cfg.g_pass = VPX_RC_ONE_PASS;

            if (vpx_codec_enc_init(&enc, vpx_codec_vp9_cx(), &cfg, 0) != VPX_CODEC_OK) return false;
            vpx_codec_control(&enc, VP8E_SET_CQ_LEVEL, 38);
            vpx_codec_control(&enc, VP8E_SET_CPUUSED, 5);
            vpx_codec_control(&enc, VP9E_SET_ROW_MT, 1);

            writer = std::make_unique<RamMkvWriter>(outWebm);
            if (!mux.Init(writer.get())) { vpx_codec_destroy(&enc); return false; }
            mux.set_mode(mkvmuxer::Segment::kFile);
            vTid = mux.AddVideoTrack(dstW, dstH, 1);
            auto* vTrack = static_cast<mkvmuxer::VideoTrack*>(mux.GetTrackByNumber(vTid));
            if (vTrack) { vTrack->set_codec_id(mkvmuxer::Tracks::kVp9CodecId); vTrack->set_frame_rate(std::min(30.0f, fps)); }

            i420Buf.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 3 / 2);
            vpx_img_wrap(&raw, VPX_IMG_FMT_I420, static_cast<unsigned int>(dstW), static_cast<unsigned int>(dstH), 1, i420Buf.data());
            active = true;
            return true;
        }

        void PushFrame(const uint8_t* y, const uint8_t* u, const uint8_t* v, int32_t sw, int32_t sh, int32_t sy, int32_t suv, int64_t ptsUs) {
            if (!active) return;
            if (stepUs > 0 && lastPtsUs >= 0 && ptsUs < lastPtsUs + stepUs) return;
            if (ptsUs <= lastPtsUs) ptsUs = lastPtsUs + 1;
            lastPtsUs = ptsUs;
            ScalePlanesToI420(y, u, v, sw, sh, sy, suv, i420Buf, dstW, dstH);
            size_t ySz = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
            *(raw.planes + 0) = i420Buf.data();
            *(raw.planes + 1) = i420Buf.data() + ySz;
            *(raw.planes + 2) = i420Buf.data() + ySz + ySz / 4;
            if (vpx_codec_encode(&enc, &raw, ptsUs, 33333UL, 0, VPX_DL_GOOD_QUALITY) == VPX_CODEC_OK) DrainPackets();
        }

        bool Finish(const PcmBuffer& rawAudio) {
            if (!active) return false;
            MuxOpusTrack(mux, rawAudio);
            vpx_codec_encode(&enc, nullptr, 0, 0, 0, VPX_DL_GOOD_QUALITY);
            DrainPackets();
            mux.Finalize();
            vpx_codec_destroy(&enc);
            active = false;
            return lastPtsUs >= 0;
        }
    };

    static void AppendAnnexBStart(std::vector<uint8_t>& dst) {
        dst.push_back(0x00); dst.push_back(0x00); dst.push_back(0x00); dst.push_back(0x01);
    }

    static bool TranscodeMp4Stream(SuiteState& state, const fs::path& srcPath, std::vector<uint8_t>& outWebm) {
        std::ifstream file(srcPath, std::ios::binary | std::ios::ate);
        if (!file.is_open()) return false;
        int64_t fileSize = static_cast<int64_t>(file.tellg());
        file.seekg(0, std::ios::beg);
        if (fileSize <= 0) return false;

        ISVCDecoder* rawDec = nullptr;
        if (WelsCreateDecoder(&rawDec) != 0 || !rawDec) return false;
        auto decDel = [](ISVCDecoder* d) { if (d) { d->Uninitialize(); WelsDestroyDecoder(d); } };
        std::unique_ptr<ISVCDecoder, decltype(decDel)> dec(rawDec, decDel);
        SDecodingParam param{};
        param.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        if (dec->Initialize(&param) != 0) return false;

        MP4D_demux_t mp4{};
        auto readCb = [](int64_t off, void* dst, size_t sz, void* tok) -> int {
            auto* f = static_cast<std::ifstream*>(tok);
            f->clear(); f->seekg(off, std::ios::beg);
            return f->read(static_cast<char*>(dst), static_cast<std::streamsize>(sz)) ? 0 : 1;
        };
        if (MP4D_open(&mp4, readCb, &file, fileSize) == 0) return false;

        int vTrack = -1; int32_t w = 0, h = 0;
        for (unsigned i = 0; i < mp4.track_count; ++i) {
            const MP4D_track_t* tr = mp4.track + i;
            if (tr->handler_type == MP4D_HANDLER_TYPE_VIDE) {
                vTrack = static_cast<int>(i);
                w = static_cast<int32_t>(tr->SampleDescription.video.width);
                h = static_cast<int32_t>(tr->SampleDescription.video.height);
                break;
            }
        }
        if (vTrack < 0 || w <= 0 || h <= 0) { MP4D_close(&mp4); return false; }

        Vp9RamStreamEncoder vp9;
        if (!vp9.Open(outWebm, w, h, 30.0f)) { MP4D_close(&mp4); return false; }

        std::vector<uint8_t> nalBuf, pktBuf;
        int spsIdx = 0, ppsIdx = 0, spsBytes = 0, ppsBytes = 0;
        const void* spsPtr = nullptr; const void* ppsPtr = nullptr;
        while ((spsPtr = MP4D_read_sps(&mp4, static_cast<unsigned>(vTrack), spsIdx++, &spsBytes)) != nullptr) {
            if (spsBytes > 0) { AppendAnnexBStart(nalBuf); const auto* b = static_cast<const uint8_t*>(spsPtr); nalBuf.insert(nalBuf.end(), b, b + spsBytes); }
        }
        while ((ppsPtr = MP4D_read_pps(&mp4, static_cast<unsigned>(vTrack), ppsIdx++, &ppsBytes)) != nullptr) {
            if (ppsBytes > 0) { AppendAnnexBStart(nalBuf); const auto* b = static_cast<const uint8_t*>(ppsPtr); nalBuf.insert(nalBuf.end(), b, b + ppsBytes); }
        }
        if (!nalBuf.empty()) {
            std::array<uint8_t*, 3> dummyPtrs{nullptr, nullptr, nullptr}; SBufferInfo dummyInfo{};
            dec->DecodeFrameNoDelay(nalBuf.data(), static_cast<int>(nalBuf.size()), dummyPtrs.data(), &dummyInfo);
        }

        const MP4D_track_t* tr = mp4.track + static_cast<size_t>(vTrack);
        state.AppendLog("[>] VP9 (" + std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(tr->sample_count) + "f): " + srcPath.filename().string());

        for (unsigned s = 0; s < tr->sample_count; ++s) {
            if (state.cancelRequested.load()) break;
            unsigned fBytes = 0, dts = 0, ts = 0, dur = 0; int isSync = 0;
            MP4D_file_offset_t off = MP4D_frame_offset(&mp4, static_cast<unsigned>(vTrack), s, &fBytes, &dts, &ts, &dur, &isSync);
            if (fBytes < 5) continue;
            pktBuf.resize(fBytes); file.clear(); file.seekg(off, std::ios::beg);
            if (!file.read(reinterpret_cast<char*>(pktBuf.data()), fBytes)) continue;
            nalBuf.clear();
            const uint8_t* p = pktBuf.data(); const uint8_t* end = p + fBytes;
            while (p + 4 <= end) {
                uint32_t nalLen = (static_cast<uint32_t>(*(p + 0)) << 24) | (static_cast<uint32_t>(*(p + 1)) << 16) | (static_cast<uint32_t>(*(p + 2)) << 8) | static_cast<uint32_t>(*(p + 3));
                p += 4;
                if (nalLen == 0 || p + nalLen > end) break;
                AppendAnnexBStart(nalBuf); nalBuf.insert(nalBuf.end(), p, p + nalLen); p += nalLen;
            }
            std::array<uint8_t*, 3> yuvPtrs{nullptr, nullptr, nullptr}; SBufferInfo bufInfo{};
            if (!nalBuf.empty() && dec->DecodeFrameNoDelay(nalBuf.data(), static_cast<int>(nalBuf.size()), yuvPtrs.data(), &bufInfo) == 0 && bufInfo.iBufferStatus == 1) {
                int64_t ptsUs = static_cast<int64_t>((static_cast<double>(ts) * 1000000.0) / std::max<unsigned>(1, tr->timescale));
                vp9.PushFrame(yuvPtrs.at(0), yuvPtrs.at(1), yuvPtrs.at(2), bufInfo.UsrData.sSystemBuffer.iWidth, bufInfo.UsrData.sSystemBuffer.iHeight, *(bufInfo.UsrData.sSystemBuffer.iStride + 0), *(bufInfo.UsrData.sSystemBuffer.iStride + 1), ptsUs);
            }
        }
        MP4D_close(&mp4);
        PcmBuffer emptyAudio;
        return !state.cancelRequested.load() && vp9.Finish(emptyAudio);
    }

    static bool TranscodeMkvWebmStream(SuiteState& state, const fs::path& srcPath, std::vector<uint8_t>& outWebm, bool isWebm, bool& skippedAlreadyOk) {
        skippedAlreadyOk = false;
        mkvparser::MkvReader reader;
        if (reader.Open(srcPath.string().c_str()) != 0) return false;
        long long pos = 0;
        mkvparser::EBMLHeader ebml;
        if (ebml.Parse(&reader, pos) < 0) { reader.Close(); return false; }
        mkvparser::Segment* rawSeg = nullptr;
        if (mkvparser::Segment::CreateInstance(&reader, pos, rawSeg) != 0 || !rawSeg) { reader.Close(); return false; }
        std::unique_ptr<mkvparser::Segment> seg(rawSeg);
        if (seg->Load() < 0) { reader.Close(); return false; }

        const mkvparser::Tracks* tracks = seg->GetTracks();
        const mkvparser::SegmentInfo* segInfo = seg->GetInfo();
        if (!tracks || !segInfo) { reader.Close(); return false; }

        long vTrackNum = -1, aTrackNum = -1;
        int32_t w = 0, h = 0, aRate = 0, aCh = 0;
        float fps = 30.0f;
        std::string vCodec, aCodec;
        for (unsigned long i = 0; i < tracks->GetTracksCount(); ++i) {
            const mkvparser::Track* tr = tracks->GetTrackByIndex(i);
            if (!tr) continue;
            if (tr->GetType() == mkvparser::Track::kVideo && vTrackNum < 0) {
                const auto* vt = static_cast<const mkvparser::VideoTrack*>(tr);
                vTrackNum = tr->GetNumber(); vCodec = tr->GetCodecId() ? tr->GetCodecId() : "";
                w = static_cast<int32_t>(vt->GetWidth()); h = static_cast<int32_t>(vt->GetHeight());
                if (vt->GetFrameRate() > 0.1) fps = static_cast<float>(vt->GetFrameRate());
            } else if (tr->GetType() == mkvparser::Track::kAudio && aTrackNum < 0) {
                const auto* at = static_cast<const mkvparser::AudioTrack*>(tr);
                aTrackNum = tr->GetNumber(); aCodec = tr->GetCodecId() ? tr->GetCodecId() : "";
                aRate = static_cast<int32_t>(at->GetSamplingRate()); aCh = static_cast<int32_t>(at->GetChannels());
            }
        }
        long long durNs = segInfo->GetDuration();
        std::error_code ec;
        uintmax_t fSz = fs::file_size(srcPath, ec);
        int32_t kbps = (durNs > 0) ? static_cast<int32_t>((fSz * 8ULL * 1000000ULL) / static_cast<uint64_t>(durNs)) : 0;
        if (isWebm && w > 0 && h > 0 && fps <= 30.1f && kbps > 0 && kbps <= 1000) {
            skippedAlreadyOk = true; reader.Close(); return true;
        }
        if (vTrackNum < 0 || w <= 0 || h <= 0) { reader.Close(); return false; }

        const vpx_codec_iface_t* iface = (vCodec == "V_VP8") ? vpx_codec_vp8_dx() : vpx_codec_vp9_dx();
        vpx_codec_ctx_t vDec{};
        if (vpx_codec_dec_init(&vDec, iface, nullptr, 0) != VPX_CODEC_OK) { reader.Close(); return false; }

        Vp9RamStreamEncoder vp9;
        if (!vp9.Open(outWebm, w, h, fps)) { vpx_codec_destroy(&vDec); reader.Close(); return false; }
        state.AppendLog("[>] VP9 (" + std::to_string(w) + "x" + std::to_string(h) + "): " + srcPath.filename().string());

        PcmBuffer audio{aRate, std::clamp(aCh, 1, 2), {}};
        int opErr = 0;
        auto opDel = [](OpusDecoder* d) { if (d) opus_decoder_destroy(d); };
        std::unique_ptr<OpusDecoder, decltype(opDel)> opDec((aCodec == "A_OPUS" && aCh > 0) ? opus_decoder_create(48000, audio.channels, &opErr) : nullptr, opDel);
        if (opDec && opErr == OPUS_OK) audio.sampleRate = 48000;

        std::vector<uint8_t> pktBuf;
        std::vector<int16_t> pcmTmp(5760 * static_cast<size_t>(std::max(1, audio.channels)), 0);
        const mkvparser::Cluster* cl = seg->GetFirst();
        while (cl && !cl->EOS() && !state.cancelRequested.load()) {
            const mkvparser::BlockEntry* be = nullptr;
            cl->GetFirst(be);
            while (be && !be->EOS() && !state.cancelRequested.load()) {
                const mkvparser::Block* blk = be->GetBlock();
                if (blk && blk->GetTrackNumber() == vTrackNum) {
                    int64_t ptsUs = blk->GetTime(cl) / 1000LL;
                    for (int f = 0; f < blk->GetFrameCount(); ++f) {
                        const mkvparser::Block::Frame& frm = blk->GetFrame(f);
                        pktBuf.resize(static_cast<size_t>(frm.len));
                        if (frm.Read(&reader, pktBuf.data()) == 0 && vpx_codec_decode(&vDec, pktBuf.data(), static_cast<unsigned int>(pktBuf.size()), nullptr, 0) == VPX_CODEC_OK) {
                            vpx_codec_iter_t iter = nullptr; vpx_image_t* img = nullptr;
                            while ((img = vpx_codec_get_frame(&vDec, &iter)) != nullptr)
                                vp9.PushFrame(*(img->planes + 0), *(img->planes + 1), *(img->planes + 2), w, h, *(img->stride + 0), *(img->stride + 1), ptsUs);
                        }
                    }
                } else if (blk && blk->GetTrackNumber() == aTrackNum && opDec && opErr == OPUS_OK) {
                    for (int f = 0; f < blk->GetFrameCount(); ++f) {
                        const mkvparser::Block::Frame& frm = blk->GetFrame(f);
                        pktBuf.resize(static_cast<size_t>(frm.len));
                        if (frm.Read(&reader, pktBuf.data()) == 0) {
                            int got = opus_decode(opDec.get(), pktBuf.data(), static_cast<opus_int32>(pktBuf.size()), pcmTmp.data(), 5760, 0);
                            if (got > 0) audio.samples.insert(audio.samples.end(), pcmTmp.begin(), pcmTmp.begin() + static_cast<std::ptrdiff_t>(got * audio.channels));
                        }
                    }
                }
                cl->GetNext(be, be);
            }
            cl = seg->GetNext(cl);
        }
        vpx_codec_destroy(&vDec);
        reader.Close();
        return !state.cancelRequested.load() && vp9.Finish(audio);
    }

    static bool TranscodeOgvStream(SuiteState& state, const fs::path& srcPath, std::vector<uint8_t>& outWebm) {
        std::ifstream file(srcPath, std::ios::binary);
        if (!file.is_open()) return false;
        ogg_sync_state oy{}; ogg_sync_init(&oy);
        th_info ti{}; th_info_init(&ti); th_comment tc{}; th_comment_init(&tc);
        th_setup_info* ts = nullptr; ogg_stream_state to{};
        bool hasTheora = false; int thHeaders = 0;
        ogg_page og{}; ogg_packet op{};

        auto feedChunk = [&]() -> bool {
            char* buf = ogg_sync_buffer(&oy, 65536);
            if (!buf) return false;
            file.read(buf, 65536);
            long got = static_cast<long>(file.gcount());
            if (got <= 0) return false;
            ogg_sync_wrote(&oy, got);
            return true;
        };

        while (thHeaders < 3) {
            while (ogg_sync_pageout(&oy, &og) == 1) {
                if (!hasTheora) {
                    ogg_stream_state test{}; ogg_stream_init(&test, ogg_page_serialno(&og)); ogg_stream_pagein(&test, &og);
                    if (ogg_stream_packetout(&test, &op) == 1 && th_decode_headerin(&ti, &tc, &ts, &op) >= 0) {
                        to = test; hasTheora = true; thHeaders = 1; continue;
                    }
                    ogg_stream_clear(&test);
                } else if (ogg_page_serialno(&og) == to.serialno) {
                    ogg_stream_pagein(&to, &og);
                    while (thHeaders < 3 && ogg_stream_packetout(&to, &op) == 1)
                        if (th_decode_headerin(&ti, &tc, &ts, &op) >= 0) ++thHeaders;
                }
            }
            if (thHeaders < 3 && !feedChunk()) break;
        }
        int32_t w = static_cast<int32_t>(ti.pic_width), h = static_cast<int32_t>(ti.pic_height);
        float fps = (ti.fps_denominator > 0) ? (static_cast<float>(ti.fps_numerator) / ti.fps_denominator) : 30.0f;
        if (!hasTheora || thHeaders < 3 || w <= 0 || h <= 0) {
            if (ts) th_setup_free(ts); if (hasTheora) ogg_stream_clear(&to);
            th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy); return false;
        }

        th_dec_ctx* td = th_decode_alloc(&ti, ts); th_setup_free(ts);
        Vp9RamStreamEncoder vp9;
        if (!vp9.Open(outWebm, w, h, fps)) {
            th_decode_free(td); ogg_stream_clear(&to); th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy); return false;
        }
        state.AppendLog("[>] VP9 (" + std::to_string(w) + "x" + std::to_string(h) + "): " + srcPath.filename().string());

        int64_t frameIdx = 0;
        while (!state.cancelRequested.load()) {
            while (ogg_sync_pageout(&oy, &og) == 1) {
                if (ogg_page_serialno(&og) != to.serialno) continue;
                ogg_stream_pagein(&to, &og);
                while (ogg_stream_packetout(&to, &op) == 1) {
                    if (th_decode_packetin(td, &op, nullptr) == 0) {
                        int64_t ptsUs = static_cast<int64_t>((frameIdx++ * 1000000.0) / std::max(1.0f, fps));
                        th_ycbcr_buffer yuv{}; th_decode_ycbcr_out(td, yuv);
                        const th_img_plane& py = *(yuv + 0); const th_img_plane& pu = *(yuv + 1); const th_img_plane& pv = *(yuv + 2);
                        vp9.PushFrame(py.data, pu.data, pv.data, w, h, py.stride, pu.stride, ptsUs);
                    }
                }
            }
            if (!feedChunk()) break;
        }
        th_decode_free(td); ogg_stream_clear(&to); th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy);
        PcmBuffer emptyAudio;
        return !state.cancelRequested.load() && vp9.Finish(emptyAudio);
    }

    static void RunConvertVideos(SuiteState& state) {
        state.activeTaskName = "Convertendo Vídeos (VP9 CRF 38)";
        const std::unordered_set<std::string> targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        const fs::path histPath = state.currentDir / "suite_historico.txt";
        auto history = LoadHistory(histPath);
        std::vector<fs::path> videos;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end() && history.find(it->path().string()) == history.end())
                videos.push_back(it->path());
        }
        int total = static_cast<int>(videos.size());
        state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum vídeo novo encontrado."); return; }
        state.AppendLog("[+] Total Vídeos: " + std::to_string(total) + ". Iniciando...");

        int okCount = 0;
        for (const auto& src : videos) {
            if (state.cancelRequested.load()) break;
            std::string ext = FileTools::ToLower(src.extension().string());
            std::vector<uint8_t> outRam;
            bool skipped = false, ok = false;
            if (ext == ".ogv") ok = TranscodeOgvStream(state, src, outRam);
            else if (ext == ".mp4" || ext == ".avi") ok = TranscodeMp4Stream(state, src, outRam);
            else ok = TranscodeMkvWebmStream(state, src, outRam, ext == ".webm", skipped);

            if (skipped) { AppendHistory(histPath, src); state.AppendLog("[=] Já otimizado: " + src.filename().string()); }
            else if (ok && !outRam.empty()) {
                fs::path dst = src; dst.replace_extension(".webm");
                fs::remove(src, ec);
                std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(outRam.data()), static_cast<std::streamsize>(outRam.size()));
                out.close(); AppendHistory(histPath, dst); ++okCount;
            } else state.AppendLog("[-] Falha vídeo (" + ext + "): " + src.filename().string());
            state.progressCurrent.fetch_add(1);
        }
        state.AppendLog(state.cancelRequested.load() ? "[!] Vídeos cancelados." : ("[✓] Vídeos concluídos: " + std::to_string(okCount) + "/" + std::to_string(total)));
    }
};
} // namespace ShawarmaSuite
