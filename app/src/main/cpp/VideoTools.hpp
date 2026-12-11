#pragma once

#include "AudioTools.hpp"
#include "FFmpegRamIO.hpp"
#include "FileTools.hpp"
#include "SuiteCore.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace WorickBSuite {

struct WebmProbeInfo {
    float fps = 0.0f;
    int32_t bitrateKbps = 0;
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

    static WebmProbeInfo InspectWebmRam(const fs::path& webmPath) {
        WebmProbeInfo info;
        RamBufferStream st;
        if (!st.LoadFromFile(webmPath)) return info;
        AVIOContext* avio = st.CreateAvio(0);
        AVFormatContext* fmt = avformat_alloc_context();
        if (!avio || !fmt) { RamBufferStream::DestroyAvio(avio); avformat_free_context(fmt); return info; }
        fmt->pb = avio;
        if (avformat_open_input(&fmt, nullptr, nullptr, nullptr) < 0) { RamBufferStream::DestroyAvio(avio); return info; }
        if (avformat_find_stream_info(fmt, nullptr) >= 0) {
            int vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            if (vIdx >= 0) {
                AVStream* vSt = *(fmt->streams + vIdx);
                AVRational fr = av_guess_frame_rate(fmt, vSt, nullptr);
                if (fr.den > 0 && fr.num > 0) info.fps = static_cast<float>(av_q2d(fr));
                if (vSt->codecpar->bit_rate > 0) info.bitrateKbps = static_cast<int32_t>(vSt->codecpar->bit_rate / 1000LL);
            }
            if (info.bitrateKbps <= 0 && fmt->bit_rate > 0) info.bitrateKbps = static_cast<int32_t>(fmt->bit_rate / 1000LL);
            if (info.bitrateKbps <= 0 && fmt->duration > 100000) {
                double sec = static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE);
                info.bitrateKbps = static_cast<int32_t>((static_cast<double>(st.data.size()) * 8.0) / (sec * 1000.0));
            }
        }
        avformat_close_input(&fmt);
        RamBufferStream::DestroyAvio(avio);
        return info;
    }

    static bool TranscodeVideoToWebmRam(const fs::path& src, std::vector<uint8_t>& outWebm,
                                        std::atomic<int>& progressCur, int baseProgress,
                                        const std::atomic<bool>& cancelFlag) {
        RamBufferStream inStream;
        if (!inStream.LoadFromFile(src)) return false;
        AVIOContext* inAvio = inStream.CreateAvio(0);
        AVFormatContext* inFmt = avformat_alloc_context();
        if (!inAvio || !inFmt) { RamBufferStream::DestroyAvio(inAvio); avformat_free_context(inFmt); return false; }
        inFmt->pb = inAvio;
        if (avformat_open_input(&inFmt, nullptr, nullptr, nullptr) < 0) { RamBufferStream::DestroyAvio(inAvio); return false; }
        if (avformat_find_stream_info(inFmt, nullptr) < 0) { avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false; }

        const AVCodec* vDec = nullptr;
        int vIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_VIDEO, -1, -1, &vDec, 0);
        if (vIdx < 0 || !vDec) { avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false; }

        AVStream* inVSt = *(inFmt->streams + vIdx);
        AVCodecContext* vDecCtx = avcodec_alloc_context3(vDec);
        avcodec_parameters_to_context(vDecCtx, inVSt->codecpar);
        vDecCtx->pkt_timebase = inVSt->time_base;
        if (avcodec_open2(vDecCtx, vDec, nullptr) < 0) {
            avcodec_free_context(&vDecCtx); avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        AVRational srcFps = av_guess_frame_rate(inFmt, inVSt, nullptr);
        double fpsVal = (srcFps.den > 0 && srcFps.num > 0) ? av_q2d(srcFps) : 30.0;
        bool capFps = (fpsVal > 30.1);
        AVRational outFps = capFps ? AVRational{30, 1} : ((srcFps.num > 0 && srcFps.den > 0) ? srcFps : AVRational{30, 1});

        AVFilterGraph* graph = avfilter_graph_alloc();
        AVFilterContext* bufSrc = nullptr;
        AVFilterContext* bufSink = nullptr;
        char srcArgs[256];
        std::snprintf(srcArgs, sizeof(srcArgs), "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d",
                      vDecCtx->width, vDecCtx->height, vDecCtx->pix_fmt,
                      inVSt->time_base.num, inVSt->time_base.den,
                      std::max(1, vDecCtx->sample_aspect_ratio.num), std::max(1, vDecCtx->sample_aspect_ratio.den));
        avfilter_graph_create_filter(&bufSrc, avfilter_get_by_name("buffer"), "in", srcArgs, nullptr, graph);
        avfilter_graph_create_filter(&bufSink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, graph);

        std::string fSpec = "scale='if(gte(iw,ih),trunc(min(1920,iw)/2)*2,-2)':'if(gte(iw,ih),-2,trunc(min(1080,ih)/2)*2)'";
        if (capFps) fSpec += ",fps=30";
        fSpec += ",format=yuv420p";

        AVFilterInOut* outputs = avfilter_inout_alloc();
        AVFilterInOut* inputs = avfilter_inout_alloc();
        outputs->name = av_strdup("in"); outputs->filter_ctx = bufSrc; outputs->pad_idx = 0; outputs->next = nullptr;
        inputs->name = av_strdup("out"); inputs->filter_ctx = bufSink; inputs->pad_idx = 0; inputs->next = nullptr;
        if (avfilter_graph_parse_ptr(graph, fSpec.c_str(), &inputs, &outputs, nullptr) < 0 || avfilter_graph_config(graph, nullptr) < 0) {
            avfilter_inout_free(&inputs); avfilter_inout_free(&outputs); avfilter_graph_free(&graph);
            avcodec_free_context(&vDecCtx); avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }
        avfilter_inout_free(&inputs); avfilter_inout_free(&outputs);

        const AVCodec* vEnc = avcodec_find_encoder_by_name("libvpx-vp9");
        AVCodecContext* vEncCtx = avcodec_alloc_context3(vEnc);
        vEncCtx->width = av_buffersink_get_w(bufSink);
        vEncCtx->height = av_buffersink_get_h(bufSink);
        vEncCtx->pix_fmt = AV_PIX_FMT_YUV420P;
        vEncCtx->time_base = av_inv_q(outFps);
        vEncCtx->framerate = outFps;
        vEncCtx->bit_rate = 0;
        vEncCtx->thread_count = 4;
        av_opt_set_int(vEncCtx->priv_data, "crf", 38, 0);
        av_opt_set(vEncCtx->priv_data, "deadline", "good", 0);
        av_opt_set_int(vEncCtx->priv_data, "cpu-used", 5, 0);
        av_opt_set_int(vEncCtx->priv_data, "row-mt", 1, 0);
        if (avcodec_open2(vEncCtx, vEnc, nullptr) < 0) {
            avcodec_free_context(&vEncCtx); avfilter_graph_free(&graph);
            avcodec_free_context(&vDecCtx); avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        const AVCodec* aDec = nullptr;
        int aIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, &aDec, 0);
        AVCodecContext* aDecCtx = nullptr; AVCodecContext* aEncCtx = nullptr;
        SwrContext* swr = nullptr; AVAudioFifo* fifo = nullptr;
        if (aIdx >= 0 && aDec) {
            aDecCtx = avcodec_alloc_context3(aDec);
            avcodec_parameters_to_context(aDecCtx, (*(inFmt->streams + aIdx))->codecpar);
            if (avcodec_open2(aDecCtx, aDec, nullptr) >= 0) {
                const AVCodec* aEnc = avcodec_find_encoder(AV_CODEC_ID_OPUS);
                aEncCtx = avcodec_alloc_context3(aEnc);
                int outCh = std::clamp(aDecCtx->ch_layout.nb_channels, 1, 2);
                av_channel_layout_default(&aEncCtx->ch_layout, outCh);
                aEncCtx->sample_rate = 48000; aEncCtx->sample_fmt = AV_SAMPLE_FMT_FLT; aEncCtx->bit_rate = 32000;
                if (avcodec_open2(aEncCtx, aEnc, nullptr) >= 0) {
                    swr_alloc_set_opts2(&swr, &aEncCtx->ch_layout, aEncCtx->sample_fmt, 48000,
                                        &aDecCtx->ch_layout, aDecCtx->sample_fmt, aDecCtx->sample_rate, 0, nullptr);
                    swr_init(swr);
                    fifo = av_audio_fifo_alloc(aEncCtx->sample_fmt, outCh, 4096);
                } else avcodec_free_context(&aEncCtx);
            } else avcodec_free_context(&aDecCtx);
        }

        RamBufferStream outStream;
        AVIOContext* outAvio = outStream.CreateAvio(1);
        AVFormatContext* outFmt = nullptr;
        avformat_alloc_output_context2(&outFmt, nullptr, "webm", nullptr);
        outFmt->pb = outAvio;
        AVStream* outVSt = avformat_new_stream(outFmt, nullptr);
        outVSt->time_base = vEncCtx->time_base;
        avcodec_parameters_from_context(outVSt->codecpar, vEncCtx);
        AVStream* outASt = nullptr;
        if (aEncCtx) {
            outASt = avformat_new_stream(outFmt, nullptr);
            outASt->time_base = {1, 48000};
            avcodec_parameters_from_context(outASt->codecpar, aEncCtx);
        }
        bool hdrOk = (avformat_write_header(outFmt, nullptr) >= 0);

        AVPacket* pkt = av_packet_alloc(); AVPacket* encPkt = av_packet_alloc();
        AVFrame* decFr = av_frame_alloc(); AVFrame* filtFr = av_frame_alloc();
        AVFrame* aDecFr = av_frame_alloc(); AVFrame* aEncFr = av_frame_alloc();
        if (aEncCtx) {
            aEncFr->nb_samples = aEncCtx->frame_size; aEncFr->format = aEncCtx->sample_fmt;
            av_channel_layout_copy(&aEncFr->ch_layout, &aEncCtx->ch_layout); aEncFr->sample_rate = 48000;
            av_frame_get_buffer(aEncFr, 0);
        }

        double totalSec = (inFmt->duration > 0) ? (static_cast<double>(inFmt->duration) / AV_TIME_BASE) : 0.0;
        int64_t aNextPts = 0;
        auto pushVideoFrame = [&](AVFrame* f) {
            if (av_buffersrc_add_frame_flags(bufSrc, f, AV_BUFFERSRC_FLAG_KEEP_REF) < 0) return;
            while (av_buffersink_get_frame(bufSink, filtFr) >= 0) {
                filtFr->pts = av_rescale_q(filtFr->pts, av_buffersink_get_time_base(bufSink), vEncCtx->time_base);
                if (totalSec > 0.1) {
                    double curSec = filtFr->pts * av_q2d(vEncCtx->time_base);
                    progressCur.store(baseProgress + std::clamp(static_cast<int>((curSec / totalSec) * 99.0), 0, 99));
                }
                if (avcodec_send_frame(vEncCtx, filtFr) >= 0) {
                    while (avcodec_receive_packet(vEncCtx, encPkt) >= 0) {
                        av_packet_rescale_ts(encPkt, vEncCtx->time_base, outVSt->time_base);
                        encPkt->stream_index = outVSt->index;
                        av_interleaved_write_frame(outFmt, encPkt);
                        av_packet_unref(encPkt);
                    }
                }
                av_frame_unref(filtFr);
            }
        };
        auto drainAudio = [&](bool flush) {
            if (!aEncCtx || !fifo || !outASt) return;
            while (av_audio_fifo_size(fifo) >= aEncCtx->frame_size || (flush && av_audio_fifo_size(fifo) > 0)) {
                int n = std::min(av_audio_fifo_size(fifo), aEncCtx->frame_size);
                av_frame_make_writable(aEncFr); aEncFr->nb_samples = n;
                av_audio_fifo_read(fifo, reinterpret_cast<void**>(aEncFr->data), n);
                aEncFr->pts = aNextPts; aNextPts += n;
                if (avcodec_send_frame(aEncCtx, aEncFr) >= 0) {
                    while (avcodec_receive_packet(aEncCtx, encPkt) >= 0) {
                        av_packet_rescale_ts(encPkt, aEncCtx->time_base, outASt->time_base);
                        encPkt->stream_index = outASt->index;
                        av_interleaved_write_frame(outFmt, encPkt);
                        av_packet_unref(encPkt);
                    }
                }
            }
        };

        while (hdrOk && !cancelFlag.load() && av_read_frame(inFmt, pkt) >= 0) {
            if (pkt->stream_index == vIdx && avcodec_send_packet(vDecCtx, pkt) >= 0) {
                while (avcodec_receive_frame(vDecCtx, decFr) >= 0) { pushVideoFrame(decFr); av_frame_unref(decFr); }
            } else if (aDecCtx && pkt->stream_index == aIdx && avcodec_send_packet(aDecCtx, pkt) >= 0) {
                while (avcodec_receive_frame(aDecCtx, aDecFr) >= 0) {
                    int outS = swr_get_out_samples(swr, aDecFr->nb_samples);
                    uint8_t** cData = nullptr;
                    av_samples_alloc_array_and_samples(&cData, nullptr, aEncCtx->ch_layout.nb_channels, outS, aEncCtx->sample_fmt, 0);
                    int got = swr_convert(swr, cData, outS, const_cast<const uint8_t**>(aDecFr->extended_data), aDecFr->nb_samples);
                    if (got > 0) av_audio_fifo_write(fifo, reinterpret_cast<void**>(cData), got);
                    if (cData) { av_freep(cData); av_freep(&cData); }
                    drainAudio(false); av_frame_unref(aDecFr);
                }
            }
            av_packet_unref(pkt);
        }

        if (hdrOk && !cancelFlag.load()) {
            avcodec_send_packet(vDecCtx, nullptr);
            while (avcodec_receive_frame(vDecCtx, decFr) >= 0) { pushVideoFrame(decFr); av_frame_unref(decFr); }
            pushVideoFrame(nullptr);
            avcodec_send_frame(vEncCtx, nullptr);
            while (avcodec_receive_packet(vEncCtx, encPkt) >= 0) {
                av_packet_rescale_ts(encPkt, vEncCtx->time_base, outVSt->time_base);
                encPkt->stream_index = outVSt->index;
                av_interleaved_write_frame(outFmt, encPkt);
                av_packet_unref(encPkt);
            }
            if (aEncCtx) {
                drainAudio(true); avcodec_send_frame(aEncCtx, nullptr);
                while (avcodec_receive_packet(aEncCtx, encPkt) >= 0) {
                    av_packet_rescale_ts(encPkt, aEncCtx->time_base, outASt->time_base);
                    encPkt->stream_index = outASt->index;
                    av_interleaved_write_frame(outFmt, encPkt);
                    av_packet_unref(encPkt);
                }
            }
            av_write_trailer(outFmt); avio_flush(outAvio);
        }

        av_frame_free(&aEncFr); av_frame_free(&aDecFr); av_frame_free(&filtFr); av_frame_free(&decFr);
        av_packet_free(&encPkt); av_packet_free(&pkt);
        if (fifo) av_audio_fifo_free(fifo); if (swr) swr_free(&swr);
        if (aEncCtx) avcodec_free_context(&aEncCtx); if (aDecCtx) avcodec_free_context(&aDecCtx);
        avformat_free_context(outFmt); RamBufferStream::DestroyAvio(outAvio);
        avcodec_free_context(&vEncCtx); avfilter_graph_free(&graph);
        avcodec_free_context(&vDecCtx); avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio);

        if (!hdrOk || cancelFlag.load() || outStream.data.empty()) return false;
        outWebm = std::move(outStream.data);
        return true;
    }

    static void RunConvertVideos(SuiteState& state) {
        state.activeTaskName = "Convertendo Vídeos (VP9 CRF 38)";
        const std::unordered_set<std::string> targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        const fs::path histPath = state.currentDir / "suite_historico.txt";
        auto history = LoadHistory(histPath);
        std::vector<fs::path> videos;
        std::error_code ec;

        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && it->path().filename() != "suite_historico.txt" &&
                targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end() &&
                history.find(it->path().string()) == history.end()) {
                videos.push_back(it->path());
            }
        }

        int total = static_cast<int>(videos.size());
        state.progressTotal.store(total * 100);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum vídeo novo encontrado."); return; }

        state.AppendLog("[+] Iniciando conversão nativa de " + std::to_string(total) + " vídeo(s)...");
        int okCount = 0;

        for (size_t i = 0; i < videos.size() && !state.cancelRequested.load(); ++i) {
            const fs::path& src = videos.at(i);
            std::string ext = FileTools::ToLower(src.extension().string());
            int baseProg = static_cast<int>(i) * 100;

            if (ext == ".webm") {
                WebmProbeInfo info = InspectWebmRam(src);
                if ((info.fps <= 0.0f || info.fps <= 30.1f) && (info.bitrateKbps <= 0 || info.bitrateKbps <= 1000)) {
                    AppendHistory(histPath, src);
                    state.AppendLog("[=] Já otimizado: " + src.filename().string());
                    state.progressCurrent.store(baseProg + 100);
                    continue;
                }
            }

            std::vector<uint8_t> webmRam;
            if (TranscodeVideoToWebmRam(src, webmRam, state.progressCurrent, baseProg, state.cancelRequested)) {
                fs::path dst = src; dst.replace_extension(".webm");
                if (ext == ".webm") {
                    fs::path tmp = src; tmp.replace_extension(".tmp_webm");
                    if (AudioTools::WriteRamToFileSafe(tmp, webmRam)) {
                        fs::remove(src, ec); fs::rename(tmp, dst, ec);
                        AppendHistory(histPath, dst); ++okCount;
                    } else fs::remove(tmp, ec);
                } else if (AudioTools::WriteRamToFileSafe(dst, webmRam)) {
                    fs::remove(src, ec);
                    AppendHistory(histPath, dst); ++okCount;
                }
            } else if (!state.cancelRequested.load()) {
                state.AppendLog("[-] Falha ao converter: " + src.filename().string());
            }
            state.progressCurrent.store(baseProg + 100);
        }

        state.AppendLog(state.cancelRequested.load() ? "[!] Vídeos cancelados." : ("[✓] Vídeos concluídos: " + std::to_string(okCount) + "/" + std::to_string(total)));
    }
};

} // namespace WorickBSuite
