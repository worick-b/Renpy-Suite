#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include "stb_image.h"
#include "stb_image_write.h"
#include <webp/decode.h>
#include <webp/encode.h>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <unordered_set>

namespace ShawarmaSuite {

class ImageTools {
public:
    using ByteBuffer = std::vector<uint8_t>;

    static bool ReadFileBytes(const fs::path& p, ByteBuffer& out) {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in.is_open()) return false;
        std::streamsize sz = in.tellg();
        if (sz <= 0) return false;
        out.resize(static_cast<size_t>(sz));
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(out.data()), sz);
        return in.gcount() == sz;
    }

    static bool WriteFileBytesSafe(const fs::path& dest, const uint8_t* ptr, size_t len) {
        if (!ptr || len == 0) return false;
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(ptr), static_cast<std::streamsize>(len));
        out.close();
        std::error_code ec;
        return fs::exists(dest, ec) && fs::file_size(dest, ec) > 0;
    }

    static void RunConvertToWebP(SuiteState& state) {
        state.activeTaskName = "Convertendo para WebP";
        const std::unordered_set<std::string> targetExts = {".png", ".jpg", ".jpeg"};
        std::vector<fs::path> images;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            std::string ext = FileTools::ToLower(it->path().extension().string());
            if (targetExts.find(ext) == targetExts.end()) continue;

            if (!state.convertGuiBg) {
                std::string genericPath = FileTools::ToLower(it->path().generic_string());
                std::string fileName = FileTools::ToLower(it->path().filename().string());
                bool isGuiBtn = (genericPath.find("gui/button/") != std::string::npos) ||
                                (genericPath.find("gui/phone/button/") != std::string::npos);
                if (isGuiBtn && fileName.size() >= 15 &&
                    fileName.substr(fileName.size() - 15) == "_background.png") {
                    continue;
                }
            }
            images.push_back(it->path());
        }

        int total = static_cast<int>(images.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) {
            state.AppendLog("[-] Nenhuma imagem PNG/JPG encontrada.");
            return;
        }

        state.AppendLog("[+] Total Imagens: " + std::to_string(total) + ". Convertendo para WebP...");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code localEc;
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= images.size()) break;
                const fs::path& src = images.at(idx);

                ByteBuffer rawBytes;
                int w = 0, h = 0, comp = 0;
                if (ReadFileBytes(src, rawBytes)) {
                    uint8_t* rgba = stbi_load_from_memory(rawBytes.data(), static_cast<int>(rawBytes.size()), &w, &h, &comp, 4);
                    if (rgba && w > 0 && h > 0) {
                        uint8_t* webpOut = nullptr;
                        size_t webpSize = WebPEncodeRGBA(rgba, w, h, w * 4, 90.0f, &webpOut);
                        stbi_image_free(rgba);
                        if (webpOut && webpSize > 0) {
                            fs::path dst = src;
                            dst.replace_extension(".webp");
                            if (WriteFileBytesSafe(dst, webpOut, webpSize)) {
                                if (src != dst) fs::remove(src, localEc);
                                okCount.fetch_add(1);
                            }
                            WebPFree(webpOut);
                        }
                    }
                }
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog("[✓] WebP concluído: " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }

    static void WriteMemoryCallback(void* context, void* data, int size) {
        if (!context || !data || size <= 0) return;
        auto* buf = static_cast<ByteBuffer*>(context);
        const auto* bytes = static_cast<const uint8_t*>(data);
        buf->insert(buf->end(), bytes, bytes + size);
    }

    static bool HasAlphaChannel(const uint8_t* rgba, int w, int h) noexcept {
        size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < pixelCount; ++i) {
            if (*(rgba + i * 4 + 3) < 255) return true;
        }
        return false;
    }

    static void RunRestoreWebP(SuiteState& state) {
        state.activeTaskName = "Restaurando WebP";
        std::vector<fs::path> webpFiles;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && FileTools::ToLower(it->path().extension().string()) == ".webp") {
                webpFiles.push_back(it->path());
            }
        }

        int total = static_cast<int>(webpFiles.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhum .webp encontrado."); return; }

        state.AppendLog("[+] Total WebP: " + std::to_string(total) + ". Restaurando para PNG/JPG...");
        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code localEc;
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= webpFiles.size()) break;
                const fs::path& src = webpFiles.at(idx);

                ByteBuffer rawBytes;
                int w = 0, h = 0;
                if (ReadFileBytes(src, rawBytes)) {
                    uint8_t* rgba = WebPDecodeRGBA(rawBytes.data(), rawBytes.size(), &w, &h);
                    if (rgba && w > 0 && h > 0) {
                        bool alpha = HasAlphaChannel(rgba, w, h);
                        ByteBuffer encoded;
                        fs::path dst = src;
                        int ok = 0;
                        if (alpha) {
                            dst.replace_extension(".png");
                            ok = stbi_write_png_to_func(WriteMemoryCallback, &encoded, w, h, 4, rgba, w * 4);
                        } else {
                            dst.replace_extension(".jpg");
                            ok = stbi_write_jpg_to_func(WriteMemoryCallback, &encoded, w, h, 4, rgba, 98);
                        }
                        WebPFree(rgba);
                        if (ok != 0 && WriteFileBytesSafe(dst, encoded.data(), encoded.size())) {
                            if (src != dst) fs::remove(src, localEc);
                            okCount.fetch_add(1);
                        }
                    }
                }
                state.progressCurrent.fetch_add(1);
            }
        };

        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog("[✓] Restauração concluída: " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }

    static void RunOptimizeImages(SuiteState& state) {
        state.activeTaskName = "Otimizando Imagens";
        const std::unordered_set<std::string> targetExts = {".png", ".jpg", ".jpeg"};
        std::vector<fs::path> images;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) {
                images.push_back(it->path());
            }
        }

        int total = static_cast<int>(images.size());
        state.progressTotal.store(total);
        state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("[-] Nenhuma imagem PNG/JPG encontrada."); return; }

        std::atomic<size_t> nextIdx{0};
        std::atomic<int> okCount{0};
        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            while (true) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= images.size()) break;
                const fs::path& src = images.at(idx);
                ByteBuffer rawBytes;
                int w = 0, h = 0, comp = 0;
                if (ReadFileBytes(src, rawBytes)) {
                    uint8_t* rgba = stbi_load_from_memory(rawBytes.data(), static_cast<int>(rawBytes.size()), &w, &h, &comp, 4);
                    if (rgba && w > 0 && h > 0) {
                        ByteBuffer optBuf;
                        std::string ext = FileTools::ToLower(src.extension().string());
                        int ok = (ext == ".png")
                            ? stbi_write_png_to_func(WriteMemoryCallback, &optBuf, w, h, 4, rgba, w * 4)
                            : stbi_write_jpg_to_func(WriteMemoryCallback, &optBuf, w, h, 4, rgba, 82);
                        stbi_image_free(rgba);
                        if (ok != 0 && !optBuf.empty() && optBuf.size() < rawBytes.size()) {
                            WriteFileBytesSafe(src, optBuf.data(), optBuf.size());
                        }
                        okCount.fetch_add(1);
                    }
                }
                state.progressCurrent.fetch_add(1);
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog("[✓] Otimização concluída: " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }
};

} // namespace ShawarmaSuite
