#pragma once

#include "FileTools.hpp"
#include "ProcessRunner.hpp"
#include "SuiteCore.hpp"

#include <atomic>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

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

    static bool ProcessSingleAudio(const fs::path& ffmpegBin, const fs::path& src, const std::atomic<bool>& cancelFlag, std::string& errOut) {
        std::vector<std::string> args = {
            "-y", "-v", "error", "-i", "/proc/self/fd/3",
            "-c:a", "libopus", "-b:a", "32k", "-f", "opus", "pipe:1"
        };
        ProcessResult res = ProcessRunner::RunWithInputFd(ffmpegBin, src, args, cancelFlag);
        if (res.exitCode != 0 || res.stdoutBytes.empty()) {
            errOut = res.stderrText.empty() ? "FFmpeg retornou saída vazia." : res.stderrText;
            return false;
        }

        std::error_code ec;
        bool isAlreadyOpus = (FileTools::ToLower(src.extension().string()) == ".opus");
        fs::path dst = src;
        if (isAlreadyOpus) {
            fs::path tmp = src;
            tmp.replace_extension(".tmp_opus");
            if (!WriteRamToFileSafe(tmp, res.stdoutBytes)) {
                fs::remove(tmp, ec);
                errOut = "Falha ao gravar arquivo temporário.";
                return false;
            }
            fs::remove(src, ec);
            fs::rename(tmp, dst, ec);
            return !ec;
        }

        dst.replace_extension(".opus");
        if (!WriteRamToFileSafe(dst, res.stdoutBytes)) {
            errOut = "Falha ao gravar .opus final.";
            return false;
        }
        fs::remove(src, ec);
        return true;
    }

    static void RunConvertAudios(SuiteState& state) {
        state.activeTaskName = "Convertendo Áudios (Opus 32k)";
        fs::path ffmpegBin = state.nativeLibDir / "libffmpeg.so";
        std::error_code ec;
        if (!fs::exists(ffmpegBin, ec)) {
            state.AppendLog("[-] Erro fatal: libffmpeg.so não encontrado.");
            return;
        }

        const std::unordered_set<std::string> targetExts = {".mp3", ".wav", ".wma", ".ogg", ".opus"};
        std::vector<fs::path> audios;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) {
                audios.push_back(it->path());
            }
        }

        int total = static_cast<int>(audios.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum áudio encontrado."); return; }

        state.AppendLog("[+] Total Áudios: " + std::to_string(total) + ". Re-encodando para Opus 32k...");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= audios.size()) break;
                std::string err;
                if (ProcessSingleAudio(ffmpegBin, audios.at(idx), state.cancelRequested, err)) okCount.fetch_add(1);
                else if (!state.cancelRequested.load()) state.AppendLog("[-] Falha (" + audios.at(idx).filename().string() + "): " + err);
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();

        state.AppendLog(state.cancelRequested.load() ? "[!] Conversão de áudio cancelada." : ("[✓] Áudios concluídos: " + std::to_string(okCount.load()) + "/" + std::to_string(total)));
    }
};

} // namespace WorickBSuite

