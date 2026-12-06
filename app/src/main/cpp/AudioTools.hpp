#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#include <vorbis/vorbisfile.h>
#include <opus.h>
#include <opusfile.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

extern "C" int wma_decode_mem_to_pcm16(const uint8_t* data, size_t size, int16_t** out_pcm, size_t* out_samples, int* out_rate, int* out_ch);

namespace ShawarmaSuite {

struct PcmBuffer {
    int32_t sampleRate = 48000;
    int32_t channels = 2;
    std::vector<int16_t> samples;
};

class AudioTools {
public:
    static bool LoadFileToRam(const fs::path& filePath, std::vector<uint8_t>& outRam) {
        std::ifstream in(filePath, std::ios::binary | std::ios::ate);
        if (!in.is_open()) return false;
        std::streamsize sz = in.tellg();
        if (sz <= 0) return false;
        in.seekg(0, std::ios::beg);
        outRam.resize(static_cast<size_t>(sz));
        return static_cast<bool>(in.read(reinterpret_cast<char*>(outRam.data()), sz));
    }

    static bool WriteRamToFile(const fs::path& filePath, const std::vector<uint8_t>& ram) {
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
        return out.good();
    }

    static void NormalizeTo48kStereoOrMono(const PcmBuffer& src, PcmBuffer& dst) {
        if (src.samples.empty() || src.sampleRate <= 0 || src.channels <= 0) return;
        int32_t outCh = (src.channels >= 2) ? 2 : 1;
        dst.sampleRate = 48000;
        dst.channels = outCh;
        size_t inFrames = src.samples.size() / static_cast<size_t>(src.channels);
        if (inFrames == 0) return;

        if (src.sampleRate == 48000 && src.channels == outCh) {
            dst.samples = src.samples;
            return;
        }
        size_t outFrames = static_cast<size_t>((static_cast<uint64_t>(inFrames) * 48000ULL) / static_cast<uint64_t>(src.sampleRate));
        if (outFrames == 0) return;
        dst.samples.resize(outFrames * static_cast<size_t>(outCh));

        double step = static_cast<double>(inFrames) / static_cast<double>(outFrames);
        for (size_t i = 0; i < outFrames; ++i) {
            double pos = static_cast<double>(i) * step;
            size_t idx0 = std::min(inFrames - 1, static_cast<size_t>(pos));
            size_t idx1 = std::min(inFrames - 1, idx0 + 1);
            double frac = pos - static_cast<double>(idx0);
            for (int32_t c = 0; c < outCh; ++c) {
                int32_t sc = std::min(c, src.channels - 1);
                double s0 = static_cast<double>(*(src.samples.data() + idx0 * static_cast<size_t>(src.channels) + static_cast<size_t>(sc)));
                double s1 = static_cast<double>(*(src.samples.data() + idx1 * static_cast<size_t>(src.channels) + static_cast<size_t>(sc)));
                int32_t val = static_cast<int32_t>(std::lrint(s0 + (s1 - s0) * frac));
                *(dst.samples.data() + i * static_cast<size_t>(outCh) + static_cast<size_t>(c)) = static_cast<int16_t>(std::clamp(val, -32768, 32767));
            }
        }
    }

    static bool DecodeWavFromFile(const fs::path& path, PcmBuffer& out) {
        drwav wav{};
        if (!drwav_init_file(&wav, path.string().c_str(), nullptr)) return false;
        out.sampleRate = static_cast<int32_t>(wav.sampleRate);
        out.channels = static_cast<int32_t>(wav.channels);
        size_t total = static_cast<size_t>(wav.totalPCMFrameCount) * static_cast<size_t>(wav.channels);
        out.samples.resize(total);
        size_t got = drwav_read_pcm_frames_s16(&wav, wav.totalPCMFrameCount, out.samples.data());
        drwav_uninit(&wav);
        out.samples.resize(got * static_cast<size_t>(out.channels));
        return !out.samples.empty();
    }

    static bool DecodeMp3FromFile(const fs::path& path, PcmBuffer& out) {
        drmp3 mp3{};
        if (!drmp3_init_file(&mp3, path.string().c_str(), nullptr)) return false;
        out.sampleRate = static_cast<int32_t>(mp3.sampleRate);
        out.channels = static_cast<int32_t>(mp3.channels);
        std::vector<int16_t> chunk(8192 * static_cast<size_t>(std::max(1, out.channels)), 0);
        while (true) {
            drmp3_uint64 got = drmp3_read_pcm_frames_s16(&mp3, 8192, chunk.data());
            if (got == 0) break;
            out.samples.insert(out.samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got * static_cast<drmp3_uint64>(out.channels)));
        }
        drmp3_uninit(&mp3);
        return !out.samples.empty();
    }

    static bool DecodeOggFromFile(const fs::path& path, PcmBuffer& out) {
        OggVorbis_File vf{};
        if (ov_fopen(path.string().c_str(), &vf) != 0) return false;
        vorbis_info* vi = ov_info(&vf, -1);
        if (!vi) { ov_clear(&vf); return false; }
        out.sampleRate = static_cast<int32_t>(vi->rate);
        out.channels = static_cast<int32_t>(vi->channels);
        int bitStream = 0;
        std::vector<char> pcmChunk(16384, 0);
        while (true) {
            long bytes = ov_read(&vf, pcmChunk.data(), static_cast<int>(pcmChunk.size()), 0, 2, 1, &bitStream);
            if (bytes <= 0) break;
            size_t cnt = static_cast<size_t>(bytes) / sizeof(int16_t);
            const auto* ptr = reinterpret_cast<const int16_t*>(pcmChunk.data());
            out.samples.insert(out.samples.end(), ptr, ptr + cnt);
        }
        ov_clear(&vf);
        return !out.samples.empty();
    }

    static bool DecodeOpusFromFile(const fs::path& path, PcmBuffer& out, int32_t& outBitrateKbps) {
        int err = 0;
        OggOpusFile* of = op_open_file(path.string().c_str(), &err);
        if (!of || err != 0) return false;
        const OpusHead* head = op_head(of, -1);
        out.sampleRate = 48000;
        out.channels = head ? std::clamp(head->channel_count, 1, 2) : 2;
        opus_int32 br = op_bitrate(of, -1);
        outBitrateKbps = (br > 0) ? (br / 1000) : 0;
        std::vector<int16_t> chunk(5760 * static_cast<size_t>(out.channels), 0);
        while (true) {
            int got = op_read(of, chunk.data(), static_cast<int>(chunk.size()), nullptr);
            if (got <= 0) break;
            out.samples.insert(out.samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got * out.channels));
        }
        op_free(of);
        return !out.samples.empty();
    }

    static bool DecodeWmaFromFile(const fs::path& path, PcmBuffer& out) {
        std::vector<uint8_t> ram;
        if (!LoadFileToRam(path, ram)) return false;
        int16_t* raw = nullptr;
        size_t total = 0;
        int rate = 0, ch = 0;
        if (wma_decode_mem_to_pcm16(ram.data(), ram.size(), &raw, &total, &rate, &ch) != 0 || !raw || total == 0) {
            if (raw) std::free(raw);
            return false;
        }
        out.sampleRate = rate;
        out.channels = ch;
        out.samples.assign(raw, raw + total);
        std::free(raw);
        return true;
    }

    static uint32_t ComputeOggCrc(const uint8_t* data, size_t len) noexcept {
        uint32_t crc = 0;
        for (size_t i = 0; i < len; ++i) {
            crc ^= static_cast<uint32_t>(*(data + i)) << 24;
            for (int b = 0; b < 8; ++b) crc = (crc & 0x80000000U) ? ((crc << 1) ^ 0x04C11DB7U) : (crc << 1);
        }
        return crc;
    }

    static void AppendOggPage(std::vector<uint8_t>& out, uint8_t headerType, uint64_t granulePos,
                              uint32_t serial, uint32_t seqNo, const std::vector<uint8_t>& payload) {
        size_t startIdx = out.size();
        out.push_back('O'); out.push_back('g'); out.push_back('g'); out.push_back('S');
        out.push_back(0);
        out.push_back(headerType);
        for (int b = 0; b < 8; ++b) out.push_back(static_cast<uint8_t>((granulePos >> (b * 8)) & 0xFF));
        for (int b = 0; b < 4; ++b) out.push_back(static_cast<uint8_t>((serial >> (b * 8)) & 0xFF));
        for (int b = 0; b < 4; ++b) out.push_back(static_cast<uint8_t>((seqNo >> (b * 8)) & 0xFF));
        for (int b = 0; b < 4; ++b) out.push_back(0);

        size_t fullSegs = payload.size() / 255;
        uint8_t remSeg = static_cast<uint8_t>(payload.size() % 255);
        uint8_t numSegs = static_cast<uint8_t>(fullSegs + 1);
        out.push_back(numSegs);
        for (size_t s = 0; s < fullSegs; ++s) out.push_back(255);
        out.push_back(remSeg);
        out.insert(out.end(), payload.begin(), payload.end());

        uint32_t crc = ComputeOggCrc(out.data() + startIdx, out.size() - startIdx);
        for (int b = 0; b < 4; ++b) *(out.data() + startIdx + 22 + static_cast<size_t>(b)) = static_cast<uint8_t>((crc >> (b * 8)) & 0xFF);
    }

    static bool EncodePcmToOpusRam(const PcmBuffer& rawPcm, std::vector<uint8_t>& outOpus) {
        PcmBuffer pcm48;
        NormalizeTo48kStereoOrMono(rawPcm, pcm48);
        if (pcm48.samples.empty()) return false;

        int err = 0;
        auto encDel = [](OpusEncoder* p) { if (p) opus_encoder_destroy(p); };
        std::unique_ptr<OpusEncoder, decltype(encDel)> enc(opus_encoder_create(48000, pcm48.channels, OPUS_APPLICATION_AUDIO, &err), encDel);
        if (!enc || err != OPUS_OK) return false;
        opus_encoder_ctl(enc.get(), OPUS_SET_BITRATE(32000));
        opus_encoder_ctl(enc.get(), OPUS_SET_COMPLEXITY(5));

        constexpr uint32_t kSerial = 0x574F524B;
        uint32_t seqNo = 0;
        outOpus.clear();
        outOpus.reserve((pcm48.samples.size() / 12) + 4096);

        std::vector<uint8_t> opusHead = {'O','p','u','s','H','e','a','d', 1, static_cast<uint8_t>(pcm48.channels), 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0};
        AppendOggPage(outOpus, 0x02, 0, kSerial, seqNo++, opusHead);

        std::string vendor = "WorickB-Suite";
        std::vector<uint8_t> opusTags = {'O','p','u','s','T','a','g','s'};
        uint32_t vLen = static_cast<uint32_t>(vendor.size());
        for (int b = 0; b < 4; ++b) opusTags.push_back(static_cast<uint8_t>((vLen >> (b * 8)) & 0xFF));
        opusTags.insert(opusTags.end(), vendor.begin(), vendor.end());
        for (int b = 0; b < 4; ++b) opusTags.push_back(0);
        AppendOggPage(outOpus, 0x00, 0, kSerial, seqNo++, opusTags);

        constexpr size_t kFrame = 960;
        size_t totalFrames = pcm48.samples.size() / static_cast<size_t>(pcm48.channels);
        std::vector<int16_t> frameIn(kFrame * static_cast<size_t>(pcm48.channels), 0);
        std::vector<uint8_t> pktOut(4000, 0);
        uint64_t granule = 312;

        for (size_t pos = 0; pos < totalFrames; pos += kFrame) {
            size_t avail = std::min(kFrame, totalFrames - pos);
            std::fill(frameIn.begin(), frameIn.end(), 0);
            std::copy_n(pcm48.samples.begin() + static_cast<std::ptrdiff_t>(pos * static_cast<size_t>(pcm48.channels)),
                        avail * static_cast<size_t>(pcm48.channels), frameIn.begin());
            opus_int32 nBytes = opus_encode(enc.get(), frameIn.data(), static_cast<int>(kFrame), pktOut.data(), static_cast<opus_int32>(pktOut.size()));
            if (nBytes <= 0) return false;
            granule += static_cast<uint64_t>(avail);
            bool isLast = (pos + kFrame >= totalFrames);
            std::vector<uint8_t> pktPayload(pktOut.begin(), pktOut.begin() + nBytes);
            AppendOggPage(outOpus, isLast ? 0x04 : 0x00, granule, kSerial, seqNo++, pktPayload);
        }
        return !outOpus.empty();
    }

    static void RunConvertAudios(SuiteState& state) {
        state.activeTaskName = "Convertendo Áudios (Opus 32k)";
        const std::unordered_set<std::string> targetExts = {".mp3", ".wav", ".ogg", ".opus", ".wma"};
        std::vector<fs::path> audios;
        std::error_code ec;

        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec)) {
                std::string ext = FileTools::ToLower(it->path().extension().string());
                if (targetExts.find(ext) != targetExts.end()) audios.push_back(it->path());
            }
        }

        int total = static_cast<int>(audios.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) {
            state.AppendLog("[-] Nenhum arquivo de áudio encontrado.");
            return;
        }
        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Iniciando...");

        int okCount = 0, skipCount = 0;
        for (const auto& src : audios) {
            if (state.cancelRequested.load()) break;
            std::string ext = FileTools::ToLower(src.extension().string());
            PcmBuffer pcm;
            int32_t opusKbps = 0;
            bool okDec = false;

            if (ext == ".wav") okDec = DecodeWavFromFile(src, pcm);
            else if (ext == ".mp3") okDec = DecodeMp3FromFile(src, pcm);
            else if (ext == ".ogg") okDec = DecodeOggFromFile(src, pcm);
            else if (ext == ".wma") okDec = DecodeWmaFromFile(src, pcm);
            else if (ext == ".opus") {
                okDec = DecodeOpusFromFile(src, pcm, opusKbps);
                if (okDec && opusKbps > 0 && opusKbps <= 42) {
                    ++skipCount;
                    state.progressCurrent.fetch_add(1);
                    continue;
                }
            }

            if (!okDec || pcm.samples.empty()) {
                state.AppendLog("[-] Falha decode (" + ext + "): " + src.filename().string());
                state.progressCurrent.fetch_add(1);
                continue;
            }

            std::vector<uint8_t> outRam;
            if (EncodePcmToOpusRam(pcm, outRam)) {
                fs::path dst = src;
                dst.replace_extension(".opus");
                fs::remove(src, ec);
                if (WriteRamToFile(dst, outRam)) ++okCount;
            } else {
                state.AppendLog("[-] Falha encode Opus: " + src.filename().string());
            }
            state.progressCurrent.fetch_add(1);
        }

        if (state.cancelRequested.load()) state.AppendLog("[!] Conversão de áudio cancelada.");
        else state.AppendLog("[✓] Áudios concluídos: " + std::to_string(okCount) + " convertidos, " + std::to_string(skipCount) + " já otimizados.");
    }
};

} // namespace ShawarmaSuite
