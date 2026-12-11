#pragma once

#include "FFmpegRamIO.hpp"
#include "FileTools.hpp"
#include "SuiteCore.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace WorickBSuite {

class AudioTools {
public:
    static bool WriteRamToFileSafe(const fs::path& filePath, const std::vector<uint8_t>& ram) {
        if (ram.empty()) return false;
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
        out.close();
        std::error_code ec;
        return fs::exists(filePath, ec) && fs::file_size(filePath, ec) > 0;
    }

    static bool TranscodeAudioToOpusRam(const fs::path& src, std::vector<uint8_t>& outOpus, const std::atomic<bool>& cancelFlag) {
        RamBufferStream inStream;
        if (!inStream.LoadFromFile(src)) return false;

        AVIOContext* inAvio = inStream.CreateAvio(0);
        AVFormatContext* inFmt = avformat_alloc_context();
        if (!inAvio || !inFmt) { RamBufferStream::DestroyAvio(inAvio); avformat_free_context(inFmt); return false; }
        inFmt->pb = inAvio;
        if (avformat_open_input(&inFmt, nullptr, nullptr, nullptr) < 0) {
            RamBufferStream::DestroyAvio(inAvio); return false;
        }
        if (avformat_find_stream_info(inFmt, nullptr) < 0) {
            avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        const AVCodec* dec = nullptr;
        int aIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, &dec, 0);
        if (aIdx < 0 || !dec) { avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false; }

        AVCodecContext* decCtx = avcodec_alloc_context3(dec);
        avcodec_parameters_to_context(decCtx, (*(inFmt->streams + aIdx))->codecpar);
        if (avcodec_open2(decCtx, dec, nullptr) < 0) {
            avcodec_free_context(&decCtx); avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        const AVCodec* enc = avcodec_find_encoder(AV_CODEC_ID_OPUS);
        AVCodecContext* encCtx = avcodec_alloc_context3(enc);
        int outCh = std::clamp(decCtx->ch_layout.nb_channels, 1, 2);
        av_channel_layout_default(&encCtx->ch_layout, outCh);
        encCtx->sample_rate = 48000;
        encCtx->sample_fmt = AV_SAMPLE_FMT_FLT;
        encCtx->bit_rate = 32000;
        if (avcodec_open2(encCtx, enc, nullptr) < 0) {
            avcodec_free_context(&encCtx); avcodec_free_context(&decCtx);
            avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        RamBufferStream outStream;
        AVIOContext* outAvio = outStream.CreateAvio(1);
        AVFormatContext* outFmt = nullptr;
        avformat_alloc_output_context2(&outFmt, nullptr, "opus", nullptr);
        outFmt->pb = outAvio;
        AVStream* outSt = avformat_new_stream(outFmt, nullptr);
        outSt->time_base = {1, 48000};
        avcodec_parameters_from_context(outSt->codecpar, encCtx);
        if (avformat_write_header(outFmt, nullptr) < 0) {
            avformat_free_context(outFmt); RamBufferStream::DestroyAvio(outAvio);
            avcodec_free_context(&encCtx); avcodec_free_context(&decCtx);
            avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio); return false;
        }

        SwrContext* swr = nullptr;
        swr_alloc_set_opts2(&swr, &encCtx->ch_layout, encCtx->sample_fmt, encCtx->sample_rate,
                            &decCtx->ch_layout, decCtx->sample_fmt, decCtx->sample_rate, 0, nullptr);
        swr_init(swr);
        AVAudioFifo* fifo = av_audio_fifo_alloc(encCtx->sample_fmt, outCh, 4096);
        AVPacket* pkt = av_packet_alloc();
        AVPacket* encPkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        AVFrame* encFrame = av_frame_alloc();
        encFrame->nb_samples = encCtx->frame_size;
        encFrame->format = encCtx->sample_fmt;
        av_channel_layout_copy(&encFrame->ch_layout, &encCtx->ch_layout);
        encFrame->sample_rate = encCtx->sample_rate;
        av_frame_get_buffer(encFrame, 0);

        int64_t nextPts = 0;
        auto drainFifo = [&](bool flushAll) {
            while (av_audio_fifo_size(fifo) >= encCtx->frame_size || (flushAll && av_audio_fifo_size(fifo) > 0)) {
                int toRead = std::min(av_audio_fifo_size(fifo), encCtx->frame_size);
                av_frame_make_writable(encFrame);
                encFrame->nb_samples = toRead;
                av_audio_fifo_read(fifo, reinterpret_cast<void**>(encFrame->data), toRead);
                encFrame->pts = nextPts;
                nextPts += toRead;
                if (avcodec_send_frame(encCtx, encFrame) >= 0) {
                    while (avcodec_receive_packet(encCtx, encPkt) >= 0) {
                        av_packet_rescale_ts(encPkt, encCtx->time_base, outSt->time_base);
                        encPkt->stream_index = outSt->index;
                        av_interleaved_write_frame(outFmt, encPkt);
                        av_packet_unref(encPkt);
                    }
                }
            }
        };

        while (!cancelFlag.load() && av_read_frame(inFmt, pkt) >= 0) {
            if (pkt->stream_index == aIdx && avcodec_send_packet(decCtx, pkt) >= 0) {
                while (avcodec_receive_frame(decCtx, frame) >= 0) {
                    int outSamples = swr_get_out_samples(swr, frame->nb_samples);
                    uint8_t** convData = nullptr;
                    av_samples_alloc_array_and_samples(&convData, nullptr, outCh, outSamples, encCtx->sample_fmt, 0);
                    int got = swr_convert(swr, convData, outSamples, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
                    if (got > 0) av_audio_fifo_write(fifo, reinterpret_cast<void**>(convData), got);
                    if (convData) { av_freep(convData); av_freep(&convData); }
                    drainFifo(false);
                }
            }
            av_packet_unref(pkt);
        }

        avcodec_send_packet(decCtx, nullptr);
        while (avcodec_receive_frame(decCtx, frame) >= 0) {
            int outSamples = swr_get_out_samples(swr, frame->nb_samples);
            uint8_t** convData = nullptr;
            av_samples_alloc_array_and_samples(&convData, nullptr, outCh, outSamples, encCtx->sample_fmt, 0);
            int got = swr_convert(swr, convData, outSamples, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
            if (got > 0) av_audio_fifo_write(fifo, reinterpret_cast<void**>(convData), got);
            if (convData) { av_freep(convData); av_freep(&convData); }
        }
        drainFifo(true);
        avcodec_send_frame(encCtx, nullptr);
        while (avcodec_receive_packet(encCtx, encPkt) >= 0) {
            av_packet_rescale_ts(encPkt, encCtx->time_base, outSt->time_base);
            encPkt->stream_index = outSt->index;
            av_interleaved_write_frame(outFmt, encPkt);
            av_packet_unref(encPkt);
        }
        av_write_trailer(outFmt);
        avio_flush(outAvio);

        av_frame_free(&encFrame); av_frame_free(&frame); av_packet_free(&encPkt); av_packet_free(&pkt);
        av_audio_fifo_free(fifo); swr_free(&swr);
        avformat_free_context(outFmt); RamBufferStream::DestroyAvio(outAvio);
        avcodec_free_context(&encCtx); avcodec_free_context(&decCtx);
        avformat_close_input(&inFmt); RamBufferStream::DestroyAvio(inAvio);

        if (cancelFlag.load() || outStream.data.empty()) return false;
        outOpus = std::move(outStream.data);
        return true;
    }

    static void RunConvertAudios(SuiteState& state) {
        state.activeTaskName = "Convertendo Áudios (Opus 32k)";
        const std::unordered_set<std::string> targetExts = {".mp3", ".wav", ".wma", ".ogg", ".opus"};
        std::vector<fs::path> audios;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) {
                audios.push_back(it->path());
            }
        }
        int total = static_cast<int>(audios.size());
        state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum áudio encontrado."); return; }

        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Re-encodando na RAM (Opus 32k)...");
        std::atomic<size_t> nextIdx{0}; std::atomic<int> okCount{0};
        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits(); std::error_code localEc;
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= audios.size()) break;
                const fs::path& src = audios.at(idx);
                std::vector<uint8_t> opusRam;
                if (TranscodeAudioToOpusRam(src, opusRam, state.cancelRequested)) {
                    bool isOpus = (FileTools::ToLower(src.extension().string()) == ".opus");
                    fs::path dst = src;
                    if (isOpus) {
                        fs::path tmp = src; tmp.replace_extension(".tmp_opus");
                        if (WriteRamToFileSafe(tmp, opusRam)) { fs::remove(src, localEc); fs::rename(tmp, dst, localEc); okCount.fetch_add(1); }
                        else fs::remove(tmp, localEc);
                    } else {
                        dst.replace_extension(".opus");
                        if (WriteRamToFileSafe(dst, opusRam)) { fs::remove(src, localEc); okCount.fetch_add(1); }
                    }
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

} // namespace WorickBSuite

