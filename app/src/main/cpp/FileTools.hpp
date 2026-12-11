#pragma once

#include "SuiteCore.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_set>

namespace WorickBSuite {

class FileTools {
public:
    [[nodiscard]] static std::string ToLower(std::string_view sv) {
        std::string out(sv);
        for (char& c : out) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return out;
    }

    [[nodiscard]] static std::string ToUpper(std::string_view sv) {
        std::string out(sv);
        for (char& c : out) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return out;
    }

    static void ReplaceAllInPlace(std::string& str, std::string_view from, std::string_view to) {
        if (from.empty()) return;
        size_t pos = 0;
        while ((pos = str.find(from, pos)) != std::string::npos) {
            str.replace(pos, from.length(), to);
            pos += to.length();
        }
    }

    static void RunListExtensions(SuiteState& state) {
        state.activeTaskName = "Listando Extensões";

        std::map<std::string, int> counts;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec)) {
                std::string ext = ToLower(it->path().extension().string());
                if (ext.empty()) ext = "(sem formato)";
                counts.try_emplace(ext, 0).first->second += 1;
            }
        }

        if (counts.empty()) {
            state.AppendLog("[-] Nenhum arquivo encontrado.");
            return;
        }

        state.AppendLog("Formatos encontrados:");
        for (const auto& pair : counts) {
            state.AppendLog("  " + pair.first + "  ->  " + std::to_string(pair.second) + " un");
        }
        state.AppendLog("Mapeados: " + std::to_string(counts.size()) + " tipos.");
    }

    static void RunRenameRpyExtensions(SuiteState& state) {
        state.activeTaskName = "Atualizando RPY";
        std::vector<fs::path> rpyFiles;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && ToLower(it->path().extension().string()) == ".rpy") {
                rpyFiles.push_back(it->path());
            }
        }

        int total = static_cast<int>(rpyFiles.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) {
            state.AppendLog("[-] Nenhum rpy encontrado.");
            return;
        }

        state.AppendLog("Total RPY: " + std::to_string(total) + ". Atualizando referências");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> modifiedCount{0};

        const std::vector<std::pair<std::string_view, std::string_view>> rules = {
            {".mp3", ".opus"}, {".wav", ".opus"}, {".wma", ".opus"}, {".ogg", ".opus"},
            {".mp4", ".webm"}, {".mkv", ".webm"}, {".avi", ".webm"}, {".ogv", ".webm"},
            {".png", ".webp"}, {".jpg", ".webp"}, {".jpeg", ".webp"}
        };

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= rpyFiles.size()) break;
                const fs::path& file = rpyFiles.at(idx);

                std::ifstream in(file, std::ios::binary);
                if (in.is_open()) {
                    std::ostringstream ss;
                    ss << in.rdbuf();
                    in.close();
                    std::string original = ss.str();
                    std::string modified = original;

                    for (const auto& rule : rules) {
                        ReplaceAllInPlace(modified, rule.first, rule.second);
                        ReplaceAllInPlace(modified, ToUpper(rule.first), rule.second);
                    }

                    if (modified != original) {
                        std::ofstream out(file, std::ios::binary | std::ios::trunc);
                        if (out.is_open()) {
                            out.write(modified.data(), static_cast<std::streamsize>(modified.size()));
                            modifiedCount.fetch_add(1);
                        }
                    }
                }
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();

        state.AppendLog("Concluído! " + std::to_string(modifiedCount.load()) + " arquivos rpy corrigidos.");
    }

    static void CleanEmptyDirectories(const fs::path& rootDir) {
        std::vector<fs::path> dirs;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(rootDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_directory(ec)) dirs.push_back(it->path());
        }
        std::sort(dirs.begin(), dirs.end(), [](const fs::path& a, const fs::path& b) {
            return a.native().size() > b.native().size();
        });
        for (const auto& d : dirs) {
            if (d != rootDir) fs::remove(d, ec);
        }
    }

    static void RunDeleteByCategory(SuiteState& state) {
        std::string catName = "RPY";
        std::unordered_set<std::string> targetExts = {".rpy"};

        if (state.deleteCategoryIdx == 1) {
            catName = "RPYC";
            targetExts = {".rpyc"};
        } else if (state.deleteCategoryIdx == 2) {
            catName = "ÁUDIOS";
            targetExts = {".mp3", ".wav", ".wma", ".ogg", ".opus"};
        } else if (state.deleteCategoryIdx == 3) {
            catName = "VÍDEOS";
            targetExts = {".mp4", ".mkv", ".avi", ".ogv", ".webm"};
        }
        else if (state.deleteCategoryIdx == 4) {
            catName = "IMAGENS";
            targetExts = {".png", ".jpg", ".jpeg", ".webp"};
        }

        state.activeTaskName = "Removendo " + catName;
        std::vector<fs::path> targets;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec)) {
                std::string ext = ToLower(it->path().extension().string());
                if (targetExts.find(ext) != targetExts.end()) targets.push_back(it->path());
            }
        }

        int total = static_cast<int>(targets.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) {
            state.AppendLog("Nenhum arquivo encontrado em " + catName + ".");
            return;
        }

        std::atomic<size_t> nextIdx{0};
        std::atomic<int> deletedCount{0};
        auto delWorker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code localEc;
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= targets.size()) break;
                if (fs::remove(targets.at(idx), localEc)) deletedCount.fetch_add(1);
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(delWorker);
        for (auto& th : pool) if (th.joinable()) th.join();

        CleanEmptyDirectories(state.currentDir);
        state.AppendLog("Eliminados: " + std::to_string(deletedCount.load()) + " de " + std::to_string(total) + " (" + catName + ").");
    }
};

} // namespace WorickBSuite
