#pragma once

#include "AudioTools.hpp"
#include "FileTools.hpp"
#include "ProcessRunner.hpp"
#include "SuiteCore.hpp"

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace WorickBSuite {

struct VideoMeta {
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

    static VideoMeta ProbeVideoMeta(const fs::path& ffprobeBin, const fs::path& videoPath, const std::atomic<bool>& cancelFlag) {
        VideoMeta meta;
        std::vector<std::string> args = {
            "-v", "error", "-select_streams", "v:0",
            "-show_entries", "stream=r_frame_rate,bit_rate",
            "-show_entries", "format=bit_rate,duration",
            "-of", "default=noprint_wrappers=1",
            videoPath.string()
        };
        ProcessResult res = ProcessRunner::RunCaptureRam(ffprobeBin, args, cancelFlag);
        if (res.exitCode != 0 || res.stdoutBytes.empty()) return meta;

        std::string text(reinterpret_cast<const char*>(res.stdoutBytes.data()), res.stdoutBytes.size());
        std::istringstream iss(text);
        std::string line;
        double durationSec = 0.0;

        while (std::getline(iss, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.rfind("r_frame_rate=", 0) == 0) {
                std::string val = line.substr(13);
                size_t slash = val.find('/');
                if (slash != std::string::npos) {
                    double num = std::strtod(val.substr(0, slash).c_str(), nullptr);
                    double den = std::strtod(val.substr(slash + 1).c_str(), nullptr);
                    if (den > 0.0) meta.fps = static_cast<float>(num / den);
                } else {
                    meta.fps = static_cast<float>(std::strtod(val.c_str(), nullptr));
                }
            } else if (line.rfind("bit_rate=", 0) == 0) {
                std::string val = line.substr(9);
                if (val != "N/A" && !val.empty()) {
                    int64_t bps = std::strtoll(val.c_str(), nullptr, 10);
                    if (bps > 0 && meta.bitrateKbps == 0) meta.bitrateKbps = static_cast<int32_t>(bps / 1000LL);
                }
            } else if (line.rfind("duration=", 0) == 0) {
                std::string val = line.substr(9);
                if (val != "N/A" && !val.empty()) durationSec = std::strtod(val.c_str(), nullptr);
            }
        }

        if (meta.bitrateKbps == 0 && durationSec > 0.1) {
            std::error_code ec;
            uintmax_t sz = fs::file_size(videoPath, ec);
            if (!ec && sz > 0) meta.bitrateKbps = static_cast<int32_t>((static_cast<double>(sz) * 8.0) / (durationSec * 1000.0));
        }
        return meta;
    }

    static void RunConvertVideos(SuiteState& state) {
        state.activeTaskName = "Convertendo Vídeos (VP9 CRF 38)";
        fs::path ffmpegBin = state.nativeLibDir / "libffmpeg.so";
        fs::path ffprobeBin = state.nativeLibDir / "libffprobe.so";
        std::error_code ec;
        if (!fs::exists(ffmpegBin, ec) || !fs::exists(ffprobeBin, ec)) {
            state.AppendLog("[-] Erro fatal: libffmpeg.so ou libffprobe.so não encontrados.");
            return;
        }

        const std::unordered_set<std::string> targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        const fs::path histPath = state.currentDir / "suite_historico.txt";
        auto history = LoadHistory(histPath);
        std::vector<fs::path> videos;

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
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum vídeo novo encontrado."); return; }

        state.AppendLog("[+] Analisando " + std::to_string(total) + " vídeos em paralelo...");
        std::vector<VideoMeta> metaList(videos.size());
        std::atomic<size_t> probeIdx{0};
        auto probeWorker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            while (!state.cancelRequested.load()) {
                size_t i = probeIdx.fetch_add(1);
                if (i >= videos.size()) break;
                metaList.at(i) = ProbeVideoMeta(ffprobeBin, videos.at(i), state.cancelRequested);
            }
        };
        std::vector<std::thread> probePool;
        for (int t = 0; t < 4; ++t) probePool.emplace_back(probeWorker);
        for (auto& th : probePool) if (th.joinable()) th.join();

        int okCount = 0;
        for (size_t i = 0; i < videos.size() && !state.cancelRequested.load(); ++i) {
            const fs::path& src = videos.at(i);
            const VideoMeta& meta = metaList.at(i);
            std::string ext = FileTools::ToLower(src.extension().string());

            if (ext == ".webm" && (meta.fps <= 0.0f || meta.fps <= 30.1f) && (meta.bitrateKbps <= 0 || meta.bitrateKbps <= 1000)) {
                AppendHistory(histPath, src);
                state.AppendLog("[=] Já otimizado: " + src.filename().string());
                state.progressCurrent.fetch_add(1);
                continue;
            }

            std::string vf = "scale='if(gte(iw,ih),trunc(min(1920,iw)/2)*2,-2)':'if(gte(iw,ih),-2,trunc(min(1080,ih)/2)*2)'";
            if (meta.fps > 30.1f) vf += ",fps=30";

            std::vector<std::string> args = {
                "-y", "-v", "error", "-fflags", "+genpts", "-i", src.string(),
                "-avoid_negative_ts", "make_zero", "-map", "0:v:0", "-map", "0:a:0?",
                "-vf", vf, "-pix_fmt", "yuv420p",
                "-c:v", "libvpx-vp9", "-crf", "38", "-b:v", "0",
                "-deadline", "good", "-row-mt", "1", "-cpu-used", "5", "-threads", "4",
                "-c:a", "libopus", "-b:a", "32k", "-f", "webm", "pipe:1"
            };

            ProcessResult res = ProcessRunner::RunCaptureRam(ffmpegBin, args, state.cancelRequested);
            if (res.exitCode == 0 && !res.stdoutBytes.empty()) {
                fs::path dst = src;
                dst.replace_extension(".webm");
                if (ext == ".webm") {
                    fs::path tmp = src; tmp.replace_extension(".tmp_webm");
                    if (AudioTools::WriteRamToFileSafe(tmp, res.stdoutBytes)) {
                        fs::remove(src, ec); fs::rename(tmp, dst, ec);
                        AppendHistory(histPath, dst); ++okCount;
                    } else fs::remove(tmp, ec);
                } else if (AudioTools::WriteRamToFileSafe(dst, res.stdoutBytes)) {
                    fs::remove(src, ec);
                    AppendHistory(histPath, dst); ++okCount;
                }
            } else if (!state.cancelRequested.load()) {
                state.AppendLog("[-] Erro em " + src.filename().string() + ": " + res.stderrText);
            }
            state.progressCurrent.fetch_add(1);
        }

        state.AppendLog(state.cancelRequested.load() ? "[!] Vídeos cancelados." : ("[✓] Vídeos concluídos: " + std::to_string(okCount) + "/" + std::to_string(total)));
    }
};

} // namespace WorickBSuite

