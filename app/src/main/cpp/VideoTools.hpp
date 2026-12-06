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
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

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
        if (iw >= ih) {
            ow = std::min<int32_t>(1920, iw);
            oh = static_cast<int32_t>(std::round((static_cast<double>(ih) * ow) / iw));
        } else {
            oh = std::min<int32_t>(1080, ih);
            ow = static_cast<int32_t>(std::round((static_cast<double>(iw) * oh) / ih));
        }
        return {std::max(2, (ow / 2) * 2), std::max(2, (oh / 2) * 2)};
    }

    static VideoProbeInfo ProbeVideoFast(const fs::path& srcPath) {
        VideoProbeInfo info{};
        std::error_code ec;
        uintmax_t fileSz = fs::file_size(srcPath, ec);
        std::string ext = FileTools::ToLower(srcPath.extension().string());
        if (ext == ".webm" || ext == ".mkv") {
            mkvparser::MkvReader reader;
            if (reader.Open(srcPath.string().c_str()) != 0) return info;
            long long pos = 0; mkvparser::EBMLHeader ebml; mkvparser::Segment* rawSeg = nullptr;
            if (ebml.Parse(&reader, pos) >= 0 && mkvparser::Segment::CreateInstance(&reader, pos, rawSeg) == 0 && rawSeg) {
                std::unique_ptr<mkvparser::Segment> seg(rawSeg);
                if (seg->Load() >= 0 && seg->GetTracks() && seg->GetInfo()) {
                    long long durNs = seg->GetInfo()->GetDuration();
                    if (durNs > 0 && fileSz > 0) info.bitrateKbps = static_cast<int32_t>((fileSz * 8ULL * 1000000ULL) / static_cast<uint64_t>(durNs));
                    for (unsigned long i = 0; i < seg->GetTracks()->GetTracksCount(); ++i) {
                        const mkvparser::Track* tr = seg->GetTracks()->GetTrackByIndex(i);
                        if (tr && tr->GetType() == mkvparser::Track::kVideo) {
                            const auto* vt = static_cast<const mkvparser::VideoTrack*>(tr);
                            info.width = static_cast<int32_t>(vt->GetWidth()); info.height = static_cast<int32_t>(vt->GetHeight());
                            if (vt->GetFrameRate() > 0.1) info.fps = static_cast<float>(vt->GetFrameRate());
                            info.valid = (info.width > 0 && info.height > 0); break;
                        }
                    }
                }
            }
            reader.Close();
        }
        return info;
    }

    static void ScalePlanesToI420(const uint8_t* yPtr, const uint8_t* uPtr, const uint8_t* vPtr,
                                  int32_t srcW, int32_t srcH, int32_t strideY, int32_t strideUV,
                                  std::vector<uint8_t>& outI420, int32_t dstW, int32_t dstH) {
        size_t ySz = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
        size_t uvSz = static_cast<size_t>(dstW / 2) * static_cast<size_t>(dstH / 2);
        outI420.resize(ySz + uvSz * 2);
        uint8_t* dstY = outI420.data(); uint8_t* dstU = dstY + ySz; uint8_t* dstV = dstU + uvSz;
        for (int32_t y = 0; y < dstH; ++y) {
            int32_t sy = static_cast<int32_t>((static_cast<int64_t>(y) * srcH) / dstH);
            const uint8_t* sRow = yPtr + static_cast<size_t>(sy) * static_cast<size_t>(strideY);
            uint8_t* dRow = dstY + static_cast<size_t>(y) * static_cast<size_t>(dstW);
            for (int32_t x = 0; x < dstW; ++x) *(dRow + x) = *(sRow + static_cast<size_t>((static_cast<int64_t>(x) * srcW) / dstW));
        }
        int32_t dstCW = dstW / 2, dstCH = dstH / 2, srcCW = srcW / 2, srcCH = srcH / 2;
        for (int32_t y = 0; y < dstCH; ++y) {
            int32_t sy = static_cast<int32_t>((static_cast<int64_t>(y) * srcCH) / dstCH);
            const uint8_t* sURow = uPtr + static_cast<size_t>(sy) * static_cast<size_t>(strideUV);
            const uint8_t* sVRow = vPtr + static_cast<size_t>(sy) * static_cast<size_t>(strideUV);
            uint8_t* dURow = dstU + static_cast<size_t>(y) * static_cast<size_t>(dstCW);
            uint8_t* dVRow = dstV + static_cast<size_t>(y) * static_cast<size_t>(dstCW);
            for (int32_t x = 0; x < dstCW; ++x) {
                size_t sx = static_cast<size_t>((static_cast<int64_t>(x) * srcCW) / dstCW);
                *(dURow + x) = *(sURow + sx); *(dVRow + x) = *(sVRow + sx);
            }
        }
    }

    class RamMkvWriter final : public mkvmuxer::IMkvWriter {
        std::vector<uint8_t>& out; size_t pos = 0;
    public:
        explicit RamMkvWriter(std::vector<uint8_t>& dst) noexcept : out(dst) {}
        mkvmuxer::int32 Write(const void* buf, mkvmuxer::uint32 len) override { if (!buf || len == 0) return 0; if (pos + len > out.size()) out.resize(pos + len); std::memcpy(out.data() + pos, buf, len); pos += len; return 0; }
        mkvmuxer::int64 Position() const override { return static_cast<mkvmuxer::int64>(pos); }
        mkvmuxer::int32 Position(mkvmuxer::int64 p) override { if (p < 0) return -1; pos = static_cast<size_t>(p); if (pos > out.size()) out.resize(pos); return 0; }
        bool Seekable() const override { return true; }
        void ElementStartNotify(mkvmuxer::uint64, mkvmuxer::int64) override {}
    };

    class WebmStreamEncoder {
        vpx_codec_ctx_t enc{}; bool encOk = false;
        RamMkvWriter writer; mkvmuxer::Segment mux;
        uint64_t vTid = 0, aTid = 0; int32_t w = 0, h = 0, aCh = 0;
        OpusEncoder* aEnc = nullptr; std::vector<int16_t> aRing; uint64_t aSamplesPushed = 0;
    public:
        explicit WebmStreamEncoder(std::vector<uint8_t>& outWebm) : writer(outWebm) {}
        ~WebmStreamEncoder() { if (aEnc) opus_encoder_destroy(aEnc); if (encOk) vpx_codec_destroy(&enc); }

        bool Init(int32_t dstW, int32_t dstH, float fps, int audioChannels) {
            w = dstW; h = dstH;
            vpx_codec_enc_cfg_t cfg{}; if (vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &cfg, 0) != VPX_CODEC_OK) return false;
            cfg.g_w = static_cast<unsigned int>(w); cfg.g_h = static_cast<unsigned int>(h);
            cfg.g_timebase.num = 1; cfg.g_timebase.den = 1000000; cfg.g_threads = 4;
            cfg.rc_end_usage = VPX_CQ; cfg.rc_target_bitrate = 0; cfg.rc_min_quantizer = 4; cfg.rc_max_quantizer = 63; cfg.g_pass = VPX_RC_ONE_PASS;
            if (vpx_codec_enc_init(&enc, vpx_codec_vp9_cx(), &cfg, 0) != VPX_CODEC_OK) return false;
            encOk = true;
            vpx_codec_control(&enc, VP8E_SET_CQ_LEVEL, 38); vpx_codec_control(&enc, VP8E_SET_CPUUSED, 5); vpx_codec_control(&enc, VP9E_SET_ROW_MT, 1);
            if (!mux.Init(&writer)) return false;
            mux.set_mode(mkvmuxer::Segment::kFile);
            vTid = mux.AddVideoTrack(w, h, 1);
            auto* vt = static_cast<mkvmuxer::VideoTrack*>(mux.GetTrackByNumber(vTid));
            if (vt) { vt->set_codec_id(mkvmuxer::Tracks::kVp9CodecId); vt->set_frame_rate(std::min(30.0f, fps)); }
            if (audioChannels > 0) {
                aCh = std::clamp(audioChannels, 1, 2); int err = 0;
                aEnc = opus_encoder_create(48000, aCh, OPUS_APPLICATION_AUDIO, &err);
                if (aEnc && err == OPUS_OK) {
                    opus_encoder_ctl(aEnc, OPUS_SET_BITRATE(32000)); opus_encoder_ctl(aEnc, OPUS_SET_COMPLEXITY(5));
                    aTid = mux.AddAudioTrack(48000, aCh, 2);
                    auto* at = static_cast<mkvmuxer::AudioTrack*>(mux.GetTrackByNumber(aTid));
                    if (at) {
                        at->set_codec_id(mkvmuxer::Tracks::kOpusCodecId);
                        std::array<uint8_t, 19> hd = {'O','p','u','s','H','e','a','d', 1, static_cast<uint8_t>(aCh), 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0};
                        at->SetCodecPrivate(hd.data(), hd.size());
                    }
                }
            }
            return true;
        }

        void PushVideoI420(const std::vector<uint8_t>& i420, int64_t ptsUs, int64_t durUs) {
            if (!encOk || i420.empty()) return;
            vpx_image_t raw{}; vpx_img_wrap(&raw, VPX_IMG_FMT_I420, static_cast<unsigned int>(w), static_cast<unsigned int>(h), 1, const_cast<uint8_t*>(i420.data()));
            if (vpx_codec_encode(&enc, &raw, ptsUs, static_cast<unsigned long>(std::max<int64_t>(1, durUs)), 0, VPX_DL_GOOD_QUALITY) == VPX_CODEC_OK) DrainVideo();
        }

        void PushAudioPcm(const PcmBuffer& chunk) {
            if (!aEnc || chunk.samples.empty()) return;
            PcmBuffer norm; AudioTools::NormalizeTo48kStereoOrMono(chunk, norm);
            if (norm.samples.empty()) return;
            aRing.insert(aRing.end(), norm.samples.begin(), norm.samples.end());
            const size_t step = 960 * static_cast<size_t>(aCh);
            std::vector<uint8_t> pkt(4000, 0);
            while (aRing.size() >= step) {
                opus_int32 nb = opus_encode(aEnc, aRing.data(), 960, pkt.data(), static_cast<opus_int32>(pkt.size()));
                if (nb > 0) mux.AddFrame(pkt.data(), static_cast<size_t>(nb), aTid, (aSamplesPushed * 1000000000ULL) / 48000ULL, true);
                aSamplesPushed += 960; aRing.erase(aRing.begin(), aRing.begin() + static_cast<std::ptrdiff_t>(step));
            }
        }

        void DrainVideo() {
            vpx_codec_iter_t it = nullptr; const vpx_codec_cx_pkt_t* pkt = nullptr;
            while ((pkt = vpx_codec_get_cx_data(&enc, &it)) != nullptr)
                if (pkt->kind == VPX_CODEC_CX_FRAME_PKT) mux.AddFrame(static_cast<const uint8_t*>(pkt->data.frame.buf), pkt->data.frame.sz, vTid, static_cast<uint64_t>(pkt->data.frame.pts) * 1000ULL, (pkt->data.frame.flags & VPX_FRAME_IS_KEY) != 0);
        }

        void Finish() {
            if (aEnc && !aRing.empty()) { aRing.resize(960 * static_cast<size_t>(aCh), 0); PcmBuffer z{}; PushAudioPcm(z); }
            if (encOk) { vpx_codec_encode(&enc, nullptr, 0, 0, 0, VPX_DL_GOOD_QUALITY); DrainVideo(); }
            mux.Finalize();
        }
    };

    class RamMkvReader final : public mkvparser::IMkvReader {
        const std::vector<uint8_t>& buf;
    public:
        explicit RamMkvReader(const std::vector<uint8_t>& data) noexcept : buf(data) {}
        int Read(long long pos, long len, unsigned char* dst) override {
            if (pos < 0 || len < 0 || static_cast<size_t>(pos + len) > buf.size()) return -1;
            if (len > 0 && dst) std::memcpy(dst, buf.data() + static_cast<size_t>(pos), static_cast<size_t>(len));
            return 0;
        }
        int Length(long long* total, long long* available) override {
            long long sz = static_cast<long long>(buf.size());
            if (total) *total = sz; if (available) *available = sz; return 0;
        }
    };

    static bool TranscodeMkvWebmStream(SuiteState& state, const std::vector<uint8_t>& ram, const std::string& name, std::vector<uint8_t>& outWebm) {
        RamMkvReader reader(ram); long long pos = 0; mkvparser::EBMLHeader ebml; mkvparser::Segment* rawSeg = nullptr;
        if (ebml.Parse(&reader, pos) < 0 || mkvparser::Segment::CreateInstance(&reader, pos, rawSeg) != 0 || !rawSeg) return false;
        std::unique_ptr<mkvparser::Segment> seg(rawSeg);
        if (seg->Load() < 0 || !seg->GetTracks() || !seg->GetInfo()) return false;

        long vTid = -1, aTid = -1; int32_t vw = 0, vh = 0, aSr = 0, aCh = 0; float fps = 30.0f;
        std::string vCodec, aCodec; std::vector<uint8_t> aPriv;
        for (unsigned long i = 0; i < seg->GetTracks()->GetTracksCount(); ++i) {
            const mkvparser::Track* tr = seg->GetTracks()->GetTrackByIndex(i);
            if (!tr) continue;
            if (tr->GetType() == mkvparser::Track::kVideo && vTid < 0) {
                const auto* vt = static_cast<const mkvparser::VideoTrack*>(tr);
                vTid = tr->GetNumber(); vCodec = tr->GetCodecId() ? tr->GetCodecId() : "";
                vw = static_cast<int32_t>(vt->GetWidth()); vh = static_cast<int32_t>(vt->GetHeight());
                if (vt->GetFrameRate() > 0.1) fps = static_cast<float>(vt->GetFrameRate());
            } else if (tr->GetType() == mkvparser::Track::kAudio && aTid < 0) {
                const auto* at = static_cast<const mkvparser::AudioTrack*>(tr);
                aTid = tr->GetNumber(); aCodec = tr->GetCodecId() ? tr->GetCodecId() : "";
                aSr = static_cast<int32_t>(at->GetSamplingRate()); aCh = std::clamp<int32_t>(at->GetChannels(), 1, 2);
                size_t pSz = 0; const uint8_t* pPtr = tr->GetCodecPrivate(pSz);
                if (pPtr && pSz > 0) aPriv.assign(pPtr, pPtr + pSz);
            }
        }
        if (vTid < 0 || vw <= 0 || vh <= 0) return false;
        auto res = CalcTargetResolution(vw, vh);
        state.AppendLog("[>] VP9 (" + std::to_string(res.first) + "x" + std::to_string(res.second) + "): " + name);

        WebmStreamEncoder enc(outWebm);
        if (!enc.Init(res.first, res.second, fps, aCh)) return false;

        const vpx_codec_iface_t* iface = (vCodec == "V_VP8") ? vpx_codec_vp8_dx() : vpx_codec_vp9_dx();
        vpx_codec_ctx_t vDec{}; if (vpx_codec_dec_init(&vDec, iface, nullptr, 0) != VPX_CODEC_OK) return false;

        int err = 0; OpusDecoder* opDec = (aCodec == "A_OPUS" && aCh > 0) ? opus_decoder_create(48000, aCh, &err) : nullptr;
        vorbis_info vi{}; vorbis_comment vc{}; vorbis_dsp_state vd{}; vorbis_block vb{}; bool vbOk = false; long vbPno = 3;
        if (aCodec == "A_VORBIS" && aPriv.size() > 6 && *(aPriv.data()) == 2) {
            vorbis_info_init(&vi); vorbis_comment_init(&vc);
            size_t p = 1, h1 = 0, h2 = 0;
            while (p < aPriv.size() && *(aPriv.data() + p) == 255) { h1 += 255; ++p; } if (p < aPriv.size()) h1 += *(aPriv.data() + p++);
            while (p < aPriv.size() && *(aPriv.data() + p) == 255) { h2 += 255; ++p; } if (p < aPriv.size()) h2 += *(aPriv.data() + p++);
            if (p + h1 + h2 < aPriv.size()) {
                ogg_packet o1{const_cast<unsigned char*>(aPriv.data() + p), static_cast<long>(h1), 1, 0, 0, 0};
                ogg_packet o2{const_cast<unsigned char*>(aPriv.data() + p + h1), static_cast<long>(h2), 0, 0, 0, 1};
                ogg_packet o3{const_cast<unsigned char*>(aPriv.data() + p + h1 + h2), static_cast<long>(aPriv.size() - p - h1 - h2), 0, 0, 0, 2};
                if (vorbis_synthesis_headerin(&vi, &vc, &o1) == 0 && vorbis_synthesis_headerin(&vi, &vc, &o2) == 0 && vorbis_synthesis_headerin(&vi, &vc, &o3) == 0 && vorbis_synthesis_init(&vd, &vi) == 0) {
                    vorbis_block_init(&vd, &vb); vbOk = true; aSr = static_cast<int32_t>(vi.rate);
                }
            }
        }

        const int64_t stepUs = (fps > 30.1f) ? 33333LL : 0LL; int64_t nextPtsUs = 0;
        std::vector<uint8_t> pktBuf, frameI420; std::vector<int16_t> opPcm(5760 * 2, 0);
        const mkvparser::Cluster* cl = seg->GetFirst();
        while (cl && !cl->EOS() && !state.cancelRequested.load()) {
            const mkvparser::BlockEntry* be = nullptr; cl->GetFirst(be);
            while (be && !be->EOS() && !state.cancelRequested.load()) {
                const mkvparser::Block* blk = be->GetBlock();
                if (blk && blk->GetTrackNumber() == vTid) {
                    int64_t ptsUs = blk->GetTime(cl) / 1000LL;
                    for (int f = 0; f < blk->GetFrameCount(); ++f) {
                        const mkvparser::Block::Frame& frm = blk->GetFrame(f); pktBuf.resize(static_cast<size_t>(frm.len));
                        if (frm.Read(&reader, pktBuf.data()) == 0 && vpx_codec_decode(&vDec, pktBuf.data(), static_cast<unsigned int>(pktBuf.size()), nullptr, 0) == VPX_CODEC_OK) {
                            vpx_codec_iter_t iter = nullptr; vpx_image_t* img = nullptr;
                            while ((img = vpx_codec_get_frame(&vDec, &iter)) != nullptr) {
                                if (stepUs == 0 || ptsUs >= nextPtsUs) {
                                    if (stepUs > 0) nextPtsUs = ptsUs + stepUs;
                                    ScalePlanesToI420(*(img->planes + 0), *(img->planes + 1), *(img->planes + 2), vw, vh, *(img->stride + 0), *(img->stride + 1), frameI420, res.first, res.second);
                                    enc.PushVideoI420(frameI420, ptsUs, (stepUs > 0) ? 33333LL : static_cast<int64_t>(1000000.0f / std::max(1.0f, fps)));
                                }
                            }
                        }
                    }
                } else if (blk && blk->GetTrackNumber() == aTid) {
                    for (int f = 0; f < blk->GetFrameCount(); ++f) {
                        const mkvparser::Block::Frame& frm = blk->GetFrame(f); pktBuf.resize(static_cast<size_t>(frm.len));
                        if (frm.Read(&reader, pktBuf.data()) != 0) continue;
                        if (opDec) {
                            int got = opus_decode(opDec, pktBuf.data(), static_cast<opus_int32>(pktBuf.size()), opPcm.data(), 5760, 0);
                            if (got > 0) { PcmBuffer ch{48000, aCh, {}}; ch.samples.assign(opPcm.begin(), opPcm.begin() + static_cast<std::ptrdiff_t>(got * aCh)); enc.PushAudioPcm(ch); }
                        } else if (vbOk) {
                            ogg_packet op{pktBuf.data(), static_cast<long>(pktBuf.size()), 0, 0, -1, vbPno++};
                            if (vorbis_synthesis(&vb, &op) == 0) vorbis_synthesis_blockin(&vd, &vb);
                            float** pcm = nullptr; int n = 0;
                            while ((n = vorbis_synthesis_pcmout(&vd, &pcm)) > 0) {
                                PcmBuffer ch{aSr, aCh, {}};
                                for (int i = 0; i < n; ++i) for (int c = 0; c < aCh; ++c) ch.samples.push_back(static_cast<int16_t>(std::clamp(*(*(pcm + c) + i), -1.0f, 1.0f) * 32767.0f));
                                enc.PushAudioPcm(ch); vorbis_synthesis_read(&vd, n);
                            }
                        }
                    }
                }
                cl->GetNext(be, be);
            }
            cl = seg->GetNext(cl);
        }
        if (opDec) opus_decoder_destroy(opDec);
        if (vbOk) { vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); }
        if (aCodec == "A_VORBIS") { vorbis_comment_clear(&vc); vorbis_info_clear(&vi); }
        vpx_codec_destroy(&vDec);
        enc.Finish();
        return !state.cancelRequested.load() && !outWebm.empty();
    }

    static bool TranscodeOgvStream(SuiteState& state, const std::vector<uint8_t>& ram, const std::string& name, std::vector<uint8_t>& outWebm) {
        ogg_sync_state oy{}; ogg_sync_init(&oy);
        char* sb = ogg_sync_buffer(&oy, static_cast<long>(ram.size()));
        if (!sb) { ogg_sync_clear(&oy); return false; }
        std::memcpy(sb, ram.data(), ram.size()); ogg_sync_wrote(&oy, static_cast<long>(ram.size()));
        th_info ti{}; th_info_init(&ti); th_comment tc{}; th_comment_init(&tc); th_setup_info* ts = nullptr;
        vorbis_info vi{}; vorbis_info_init(&vi); vorbis_comment vc{}; vorbis_comment_init(&vc);
        ogg_stream_state to{}, vo{}; bool hasT = false, hasV = false; int thH = 0, vbH = 0; ogg_page og{}; ogg_packet op{};
        while (ogg_sync_pageout(&oy, &og) == 1) {
            int ser = ogg_page_serialno(&og);
            if (!hasT && thH == 0) {
                ogg_stream_state test{}; ogg_stream_init(&test, ser); ogg_stream_pagein(&test, &og);
                if (ogg_stream_packetout(&test, &op) == 1 && th_decode_headerin(&ti, &tc, &ts, &op) >= 0) { to = test; hasT = true; thH = 1; continue; }
                ogg_stream_clear(&test);
            }
            if (!hasV && vbH == 0 && (!hasT || ser != to.serialno)) {
                ogg_stream_state test{}; ogg_stream_init(&test, ser); ogg_stream_pagein(&test, &og);
                if (ogg_stream_packetout(&test, &op) == 1 && vorbis_synthesis_headerin(&vi, &vc, &op) >= 0) { vo = test; hasV = true; vbH = 1; continue; }
                ogg_stream_clear(&test);
            }
            if (hasT && ser == to.serialno) { ogg_stream_pagein(&to, &og); while (thH < 3 && ogg_stream_packetout(&to, &op) == 1) if (th_decode_headerin(&ti, &tc, &ts, &op) >= 0) ++thH; }
            if (hasV && ser == vo.serialno) { ogg_stream_pagein(&vo, &og); while (vbH < 3 && ogg_stream_packetout(&vo, &op) == 1) if (vorbis_synthesis_headerin(&vi, &vc, &op) >= 0) ++vbH; }
        }
        int32_t vw = static_cast<int32_t>(ti.pic_width), vh = static_cast<int32_t>(ti.pic_height);
        float fps = (ti.fps_denominator > 0) ? (static_cast<float>(ti.fps_numerator) / ti.fps_denominator) : 30.0f;
        if (!hasT || thH < 3 || vw <= 0 || vh <= 0) {
            if (ts) th_setup_free(ts);
            if (hasT) ogg_stream_clear(&to);
            if (hasV) ogg_stream_clear(&vo);
            vorbis_comment_clear(&vc); vorbis_info_clear(&vi); th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy);
            return false;
        }
        auto res = CalcTargetResolution(vw, vh);
        state.AppendLog("[>] VP9 (" + std::to_string(res.first) + "x" + std::to_string(res.second) + "): " + name);
        vorbis_dsp_state vd{}; vorbis_block vb{}; bool vOk = (hasV && vbH >= 3 && vorbis_synthesis_init(&vd, &vi) == 0);
        if (vOk) vorbis_block_init(&vd, &vb);
        WebmStreamEncoder enc(outWebm);
        if (!enc.Init(res.first, res.second, fps, vOk ? std::clamp<int>(vi.channels, 1, 2) : 0)) {
            if (vOk) { vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); }
            if (hasV) ogg_stream_clear(&vo);
            th_setup_free(ts); ogg_stream_clear(&to); vorbis_comment_clear(&vc); vorbis_info_clear(&vi); th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy);
            return false;
        }
        th_dec_ctx* td = th_decode_alloc(&ti, ts); th_setup_free(ts);
        ogg_sync_reset(&oy); sb = ogg_sync_buffer(&oy, static_cast<long>(ram.size())); std::memcpy(sb, ram.data(), ram.size()); ogg_sync_wrote(&oy, static_cast<long>(ram.size()));
        ogg_stream_reset(&to); if (hasV) ogg_stream_reset(&vo);
        const int64_t stepUs = (fps > 30.1f) ? 33333LL : 0LL; int64_t nextPtsUs = 0, fIdx = 0; std::vector<uint8_t> frameI420;
        while (ogg_sync_pageout(&oy, &og) == 1 && !state.cancelRequested.load()) {
            int ser = ogg_page_serialno(&og);
            if (ser == to.serialno) {
                ogg_stream_pagein(&to, &og);
                while (ogg_stream_packetout(&to, &op) == 1) if (th_decode_packetin(td, &op, nullptr) == 0) {
                    int64_t ptsUs = static_cast<int64_t>((fIdx++ * 1000000.0) / std::max(1.0f, fps));
                    if (stepUs == 0 || ptsUs >= nextPtsUs) {
                        if (stepUs > 0) nextPtsUs = ptsUs + stepUs;
                        th_ycbcr_buffer yuv{}; th_decode_ycbcr_out(td, yuv);
                        ScalePlanesToI420((yuv + 0)->data, (yuv + 1)->data, (yuv + 2)->data, vw, vh, (yuv + 0)->stride, (yuv + 1)->stride, frameI420, res.first, res.second);
                        enc.PushVideoI420(frameI420, ptsUs, (stepUs > 0) ? 33333LL : static_cast<int64_t>(1000000.0f / std::max(1.0f, fps)));
                    }
                }
            } else if (vOk && ser == vo.serialno) {
                ogg_stream_pagein(&vo, &og);
                while (ogg_stream_packetout(&vo, &op) == 1) {
                    if (vorbis_synthesis(&vb, &op) == 0) vorbis_synthesis_blockin(&vd, &vb);
                    float** pcm = nullptr; int n = 0;
                    while ((n = vorbis_synthesis_pcmout(&vd, &pcm)) > 0) {
                        PcmBuffer ch{static_cast<int32_t>(vi.rate), std::clamp<int32_t>(vi.channels, 1, 2), {}};
                        for (int i = 0; i < n; ++i) for (int c = 0; c < ch.channels; ++c) ch.samples.push_back(static_cast<int16_t>(std::clamp(*(*(pcm + c) + i), -1.0f, 1.0f) * 32767.0f));
                        enc.PushAudioPcm(ch); vorbis_synthesis_read(&vd, n);
                    }
                }
            }
        }
        if (vOk) { vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); }
        if (hasV) ogg_stream_clear(&vo);
        th_decode_free(td); ogg_stream_clear(&to); vorbis_comment_clear(&vc); vorbis_info_clear(&vi); th_comment_clear(&tc); th_info_clear(&ti); ogg_sync_clear(&oy);
        enc.Finish();
        return !state.cancelRequested.load() && !outWebm.empty();
    }

    static void DecodeMp4AudioToStream(const std::vector<uint8_t>& ram, const MP4D_demux_t& mp4, int aTrack, WebmStreamEncoder& enc) {
        if (aTrack < 0) return;
        const MP4D_track_t* tr = mp4.track + static_cast<size_t>(aTrack);
        int sr = static_cast<int>(tr->SampleDescription.audio.samplerate_hz);
        int ch = std::clamp<int>(tr->SampleDescription.audio.channelcount, 1, 2);
        if (sr <= 0 || ch <= 0) return;
        AMediaCodec* raw = AMediaCodec_createDecoderByType("audio/mp4a-latm");
        if (!raw) return;
        auto del = [](AMediaCodec* c) { if (c) { AMediaCodec_stop(c); AMediaCodec_delete(c); } };
        std::unique_ptr<AMediaCodec, decltype(del)> mc(raw, del);
        AMediaFormat* fmt = AMediaFormat_new();
        AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
        AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, sr);
        AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, ch);
        AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_IS_ADTS, 0);
        if (tr->dsi && tr->dsi_bytes > 0) AMediaFormat_setBuffer(fmt, "csd-0", tr->dsi, tr->dsi_bytes);
        if (AMediaCodec_configure(mc.get(), fmt, nullptr, nullptr, 0) != AMEDIA_OK || AMediaCodec_start(mc.get()) != AMEDIA_OK) { AMediaFormat_delete(fmt); return; }
        AMediaFormat_delete(fmt);
        unsigned sIdx = 0; bool inDone = false, outDone = false;
        while (!outDone) {
            if (!inDone) {
                ssize_t inId = AMediaCodec_dequeueInputBuffer(mc.get(), 2000);
                if (inId >= 0) {
                    size_t bSz = 0; uint8_t* bPtr = AMediaCodec_getInputBuffer(mc.get(), static_cast<size_t>(inId), &bSz);
                    if (sIdx < tr->sample_count) {
                        unsigned fB = 0, dts = 0, pts = 0, dur = 0; int sync = 0;
                        MP4D_file_offset_t off = MP4D_frame_offset(&mp4, static_cast<unsigned>(aTrack), sIdx++, &fB, &dts, &pts, &dur, &sync);
                        size_t cp = std::min<size_t>(fB, bSz);
                        if (cp > 0 && static_cast<size_t>(off) + cp <= ram.size()) std::memcpy(bPtr, ram.data() + static_cast<size_t>(off), cp);
                        AMediaCodec_queueInputBuffer(mc.get(), static_cast<size_t>(inId), 0, cp, 0, 0);
                    } else { AMediaCodec_queueInputBuffer(mc.get(), static_cast<size_t>(inId), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM); inDone = true; }
                }
            }
            AMediaCodecBufferInfo info{}; ssize_t outId = AMediaCodec_dequeueOutputBuffer(mc.get(), &info, 2000);
            if (outId >= 0) {
                size_t oSz = 0; uint8_t* oPtr = AMediaCodec_getOutputBuffer(mc.get(), static_cast<size_t>(outId), &oSz);
                if (oPtr && info.size > 0) {
                    const auto* s16 = reinterpret_cast<const int16_t*>(oPtr + info.offset);
                    PcmBuffer chunk{sr, ch, {}}; chunk.samples.assign(s16, s16 + (info.size / 2));
                    enc.PushAudioPcm(chunk);
                }
                AMediaCodec_releaseOutputBuffer(mc.get(), static_cast<size_t>(outId), false);
                if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) outDone = true;
            } else if (outId == AMEDIACODEC_INFO_TRY_AGAIN_LATER && inDone) outDone = true;
        }
    }

    static void AppendAnnexBStart(std::vector<uint8_t>& dst) { dst.push_back(0); dst.push_back(0); dst.push_back(0); dst.push_back(1); }

    static bool TranscodeMp4Stream(SuiteState& state, const std::vector<uint8_t>& ram, const std::string& name, std::vector<uint8_t>& outWebm) {
        ISVCDecoder* rawDec = nullptr;
        if (WelsCreateDecoder(&rawDec) != 0 || !rawDec) return false;
        auto decDel = [](ISVCDecoder* d) { if (d) { d->Uninitialize(); WelsDestroyDecoder(d); } };
        std::unique_ptr<ISVCDecoder, decltype(decDel)> dec(rawDec, decDel);
        SDecodingParam param{}; param.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        if (dec->Initialize(&param) != 0) return false;

        MP4D_demux_t mp4{};
        auto readCb = [](int64_t off, void* dst, size_t sz, void* tok) -> int {
            const auto* v = static_cast<const std::vector<uint8_t>*>(tok);
            if (off < 0 || static_cast<size_t>(off) + sz > v->size()) return 1;
            std::memcpy(dst, v->data() + static_cast<size_t>(off), sz); return 0;
        };
        if (MP4D_open(&mp4, readCb, const_cast<std::vector<uint8_t>*>(&ram), static_cast<int64_t>(ram.size())) == 0) return false;

        int vTrack = -1, aTrack = -1, aCh = 0; int32_t vw = 0, vh = 0;
        for (unsigned i = 0; i < mp4.track_count; ++i) {
            const MP4D_track_t* tr = mp4.track + i;
            if (tr->handler_type == MP4D_HANDLER_TYPE_VIDE && vTrack < 0) {
                vTrack = static_cast<int>(i);
                vw = static_cast<int32_t>(tr->SampleDescription.video.width);
                vh = static_cast<int32_t>(tr->SampleDescription.video.height);
            } else if (tr->handler_type == MP4D_HANDLER_TYPE_SOUN && aTrack < 0) {
                aTrack = static_cast<int>(i);
                aCh = std::clamp<int>(tr->SampleDescription.audio.channelcount, 1, 2);
            }
        }
        if (vTrack < 0 || vw <= 0 || vh <= 0) { MP4D_close(&mp4); return false; }

        auto res = CalcTargetResolution(vw, vh);
        state.AppendLog("[>] VP9 (" + std::to_string(res.first) + "x" + std::to_string(res.second) + "): " + name);
        WebmStreamEncoder enc(outWebm);
        if (!enc.Init(res.first, res.second, 30.0f, aCh)) { MP4D_close(&mp4); return false; }

        std::vector<uint8_t> nalBuf, frameI420; int spsIdx = 0, ppsIdx = 0, spsB = 0, ppsB = 0; const void* ptr = nullptr;
        while ((ptr = MP4D_read_sps(&mp4, static_cast<unsigned>(vTrack), spsIdx++, &spsB)) != nullptr)
            if (spsB > 0) { AppendAnnexBStart(nalBuf); const auto* b = static_cast<const uint8_t*>(ptr); nalBuf.insert(nalBuf.end(), b, b + spsB); }
        while ((ptr = MP4D_read_pps(&mp4, static_cast<unsigned>(vTrack), ppsIdx++, &ppsB)) != nullptr)
            if (ppsB > 0) { AppendAnnexBStart(nalBuf); const auto* b = static_cast<const uint8_t*>(ptr); nalBuf.insert(nalBuf.end(), b, b + ppsB); }
        if (!nalBuf.empty()) { std::array<uint8_t*, 3> dm{nullptr, nullptr, nullptr}; SBufferInfo di{}; dec->DecodeFrameNoDelay(nalBuf.data(), static_cast<int>(nalBuf.size()), dm.data(), &di); }

        const MP4D_track_t* tr = mp4.track + static_cast<size_t>(vTrack);
        for (unsigned s = 0; s < tr->sample_count && !state.cancelRequested.load(); ++s) {
            unsigned fB = 0, dts = 0, ts = 0, dur = 0; int sync = 0;
            MP4D_file_offset_t off = MP4D_frame_offset(&mp4, static_cast<unsigned>(vTrack), s, &fB, &dts, &ts, &dur, &sync);
            if (fB < 5 || static_cast<size_t>(off) + fB > ram.size()) continue;
            nalBuf.clear(); const uint8_t* p = ram.data() + static_cast<size_t>(off); const uint8_t* end = p + fB;
            while (p + 4 <= end) {
                uint32_t len = (static_cast<uint32_t>(*(p + 0)) << 24) | (static_cast<uint32_t>(*(p + 1)) << 16) | (static_cast<uint32_t>(*(p + 2)) << 8) | static_cast<uint32_t>(*(p + 3));
                p += 4; if (len == 0 || p + len > end) break;
                AppendAnnexBStart(nalBuf); nalBuf.insert(nalBuf.end(), p, p + len); p += len;
            }
            std::array<uint8_t*, 3> yuv{nullptr, nullptr, nullptr}; SBufferInfo bi{};
            if (!nalBuf.empty() && dec->DecodeFrameNoDelay(nalBuf.data(), static_cast<int>(nalBuf.size()), yuv.data(), &bi) == 0 && bi.iBufferStatus == 1) {
                int64_t ptsUs = static_cast<int64_t>((static_cast<double>(ts) * 1000000.0) / std::max<unsigned>(1, tr->timescale));
                int64_t durUs = static_cast<int64_t>((static_cast<double>(std::max<unsigned>(1, dur)) * 1000000.0) / std::max<unsigned>(1, tr->timescale));
                ScalePlanesToI420(yuv.at(0), yuv.at(1), yuv.at(2), bi.UsrData.sSystemBuffer.iWidth, bi.UsrData.sSystemBuffer.iHeight, *(bi.UsrData.sSystemBuffer.iStride + 0), *(bi.UsrData.sSystemBuffer.iStride + 1), frameI420, res.first, res.second);
                enc.PushVideoI420(frameI420, ptsUs, durUs);
            }
        }
        if (!state.cancelRequested.load()) DecodeMp4AudioToStream(ram, mp4, aTrack, enc);
        MP4D_close(&mp4);
        enc.Finish();
        return !state.cancelRequested.load() && !outWebm.empty();
    }

    static void RunConvertVideos(SuiteState& state) {
        state.activeTaskName = "Convertendo Vídeos (VP9 CRF 38)";
        const std::unordered_set<std::string> targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        const fs::path histPath = state.currentDir / "suite_historico.txt";
        auto history = LoadHistory(histPath); std::vector<fs::path> videos; std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end() && history.find(it->path().string()) == history.end())
                videos.push_back(it->path());
        }
        int total = static_cast<int>(videos.size()); state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum vídeo novo encontrado."); return; }
        state.AppendLog("[+] Total Vídeos: " + std::to_string(total) + ". Iniciando...");

        int okCount = 0;
        for (const auto& src : videos) {
            if (state.cancelRequested.load()) break;
            std::string ext = FileTools::ToLower(src.extension().string());
            if (ext == ".webm") {
                VideoProbeInfo fast = ProbeVideoFast(src);
                if (fast.valid && fast.fps <= 30.1f && fast.bitrateKbps > 0 && fast.bitrateKbps <= 1000) {
                    AppendHistory(histPath, src); state.AppendLog("[=] Já otimizado: " + src.filename().string()); state.progressCurrent.fetch_add(1); continue;
                }
            }
            std::vector<uint8_t> inRam, outRam;
            if (!AudioTools::LoadFileToRam(src, inRam)) { state.AppendLog("[-] Falha ler: " + src.filename().string()); state.progressCurrent.fetch_add(1); continue; }
            std::string fname = src.filename().string();
            bool ok = (ext == ".ogv") ? TranscodeOgvStream(state, inRam, fname, outRam)
                    : ((ext == ".mp4" || ext == ".avi") ? TranscodeMp4Stream(state, inRam, fname, outRam)
                    : TranscodeMkvWebmStream(state, inRam, fname, outRam));
            inRam.clear(); inRam.shrink_to_fit();
            if (ok && !outRam.empty()) {
                fs::path dst = src; dst.replace_extension(".webm"); fs::remove(src, ec);
                std::ofstream out(dst, std::ios::binary | std::ios::trunc); out.write(reinterpret_cast<const char*>(outRam.data()), static_cast<std::streamsize>(outRam.size())); out.close();
                AppendHistory(histPath, dst); ++okCount;
            } else if (!state.cancelRequested.load()) state.AppendLog("[-] Falha vídeo (" + ext + "): " + fname);
            state.progressCurrent.fetch_add(1);
        }
        state.AppendLog(state.cancelRequested.load() ? "[!] Vídeos cancelados." : ("[✓] Vídeos concluídos: " + std::to_string(okCount) + "/" + std::to_string(total)));
    }
};
} // namespace ShawarmaSuite
