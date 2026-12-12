#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include "stb_image.h"
#include "stb_image_write.h"
#include "libimagequant.h"
#include <jpeglib.h>
#include <webp/decode.h>
#include <webp/encode.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <unordered_set>

namespace WorickBSuite {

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

    static void ResizeRgba1080pIfNeeded(ByteBuffer& rgba, int& w, int& h) {
        int dstW = w, dstH = h;
        if (w >= h && w > 1920) {
            dstW = 1920;
            dstH = std::max(1, static_cast<int>(std::round((static_cast<double>(h) * 1920.0) / w)));
        } else if (h > w && h > 1080) {
            dstH = 1080;
            dstW = std::max(1, static_cast<int>(std::round((static_cast<double>(w) * 1080.0) / h)));
        }
        if (dstW == w && dstH == h) return;

        ByteBuffer scaled(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);
        double scaleX = static_cast<double>(w) / dstW;
        double scaleY = static_cast<double>(h) / dstH;
        for (int y = 0; y < dstH; ++y) {
            int sy = std::min(h - 1, static_cast<int>(y * scaleY));
            for (int x = 0; x < dstW; ++x) {
                int sx = std::min(w - 1, static_cast<int>(x * scaleX));
                size_t sOff = (static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 4;
                size_t dOff = (static_cast<size_t>(y) * static_cast<size_t>(dstW) + static_cast<size_t>(x)) * 4;
                std::memcpy(scaled.data() + dOff, rgba.data() + sOff, 4);
            }
        }
        rgba = std::move(scaled);
        w = dstW;
        h = dstH;
    }

    static void RunConvertToWebP(SuiteState& state) {
        state.activeTaskName = "Converter WebP";
        const std::unordered_set<std::string> targetExts = {".png", ".jpg", ".jpeg"};
        std::vector<fs::path> images;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            if (targetExts.find(FileTools::ToLower(it->path().extension().string())) == targetExts.end()) continue;
            std::string stem = FileTools::ToLower(it->path().stem().string());
            if (stem.rfind("presplash", 0) == 0 || stem.rfind("android-presplash", 0) == 0) continue;
            if (!state.convertGuiBg) {
                std::string gp = FileTools::ToLower(it->path().generic_string());
                std::string fn = FileTools::ToLower(it->path().filename().string());
                bool isBtn = (gp.find("gui/button/") != std::string::npos) || (gp.find("gui/phone/button/") != std::string::npos);
                if (isBtn && fn.size() >= 15 && fn.substr(fn.size() - 15) == "_background.png") continue;
            }
            images.push_back(it->path());
        }
        int total = static_cast<int>(images.size());
        state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("Nenhuma imagem PNG/JPG encontrada."); return; }

        state.AppendLog("Total Imagens: " + std::to_string(total) + ". Convertendo para WebP");
        std::atomic<size_t> nextIdx{0}; std::atomic<int> okCount{0};
        bool limit1080p = state.convertWebp1080p;

        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            std::error_code localEc;
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= images.size()) break;
                const fs::path& src = images.at(idx);
                ByteBuffer rawBytes; int w = 0, h = 0, comp = 0;
                if (ReadFileBytes(src, rawBytes)) {
                    uint8_t* rawPtr = stbi_load_from_memory(rawBytes.data(), static_cast<int>(rawBytes.size()), &w, &h, &comp, 4);
                    if (rawPtr && w > 0 && h > 0) {
                        ByteBuffer rgba(rawPtr, rawPtr + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
                        stbi_image_free(rawPtr);
                        if (limit1080p) ResizeRgba1080pIfNeeded(rgba, w, h);
                        uint8_t* webpOut = nullptr;
                        size_t webpSize = WebPEncodeRGBA(rgba.data(), w, h, w * 4, 90.0f, &webpOut);
                        if (webpOut && webpSize > 0) {
                            fs::path dst = src; dst.replace_extension(".webp");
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
        state.AppendLog("Concluído! " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }

    static void WriteMemoryCallback(void* context, void* data, int size) {
        if (!context || !data || size <= 0) return;
        auto* buf = static_cast<ByteBuffer*>(context);
        const auto* bytes = static_cast<const uint8_t*>(data);
        buf->insert(buf->end(), bytes, bytes + size);
    }

    static void RunRestoreWebP(SuiteState& state) {
        state.activeTaskName = "Restaurando WebP";
        std::vector<fs::path> webpFiles; std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && FileTools::ToLower(it->path().extension().string()) == ".webp") webpFiles.push_back(it->path());
        }
        int total = static_cast<int>(webpFiles.size());
        state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("Nenhum webp encontrado."); return; }

        std::atomic<size_t> nextIdx{0}; std::atomic<int> okCount{0};
        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits(); std::error_code localEc;
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= webpFiles.size()) break;
                const fs::path& src = webpFiles.at(idx);
                ByteBuffer rawBytes; int w = 0, h = 0;
                if (ReadFileBytes(src, rawBytes)) {
                    uint8_t* rgba = WebPDecodeRGBA(rawBytes.data(), rawBytes.size(), &w, &h);
                    if (rgba && w > 0 && h > 0) {
                        bool alpha = false;
                        size_t px = static_cast<size_t>(w) * static_cast<size_t>(h);
                        for (size_t i = 0; i < px; ++i) if (*(rgba + i * 4 + 3) < 255) { alpha = true; break; }
                        ByteBuffer encoded; fs::path dst = src;
                        int ok = 0;
                        if (alpha) { dst.replace_extension(".png"); ok = stbi_write_png_to_func(WriteMemoryCallback, &encoded, w, h, 4, rgba, w * 4); }
                        else { dst.replace_extension(".jpg"); ok = stbi_write_jpg_to_func(WriteMemoryCallback, &encoded, w, h, 4, rgba, 100); }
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
        state.AppendLog("Concluído! " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }

    static void AppendPngChunk(ByteBuffer& png, const std::array<char, 4>& tag, const ByteBuffer& data) {
        uint32_t len = static_cast<uint32_t>(data.size());
        for (int i = 3; i >= 0; --i) png.push_back(static_cast<uint8_t>((len >> (i * 8)) & 0xFF));
        size_t crcStart = png.size();
        for (char c : tag) png.push_back(static_cast<uint8_t>(c));
        png.insert(png.end(), data.begin(), data.end());
        uLong crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, png.data() + crcStart, static_cast<uInt>(png.size() - crcStart));
        for (int i = 3; i >= 0; --i) png.push_back(static_cast<uint8_t>((crc >> (i * 8)) & 0xFF));
    }

    static bool QuantizePng256Ram(const ByteBuffer& inPng, ByteBuffer& outPng) {
        int w = 0, h = 0, comp = 0;
        uint8_t* rgba = stbi_load_from_memory(inPng.data(), static_cast<int>(inPng.size()), &w, &h, &comp, 4);
        if (!rgba || w <= 0 || h <= 0) return false;

        liq_attr* attr = liq_attr_create();
        liq_set_max_colors(attr, 256);
        liq_image* img = liq_image_create_rgba(attr, rgba, w, h, 0.0);
        liq_result* res = nullptr;
        if (liq_image_quantize(img, attr, &res) != LIQ_OK || !res) {
            liq_image_destroy(img); liq_attr_destroy(attr); stbi_image_free(rgba); return false;
        }
        ByteBuffer idxBuf(static_cast<size_t>(w) * static_cast<size_t>(h));
        liq_write_remapped_image(res, img, idxBuf.data(), idxBuf.size());
        const liq_palette* pal = liq_get_palette(res);

        outPng = {137, 80, 78, 71, 13, 10, 26, 10};
        ByteBuffer ihdr(13, 0);
        for (int i = 0; i < 4; ++i) {
            *(ihdr.data() + i) = static_cast<uint8_t>((w >> ((3 - i) * 8)) & 0xFF);
            *(ihdr.data() + 4 + i) = static_cast<uint8_t>((h >> ((3 - i) * 8)) & 0xFF);
        }
        *(ihdr.data() + 8) = 8; *(ihdr.data() + 9) = 3;
        AppendPngChunk(outPng, {'I','H','D','R'}, ihdr);

        ByteBuffer plte, trns;
        for (unsigned int i = 0; i < pal->count; ++i) {
            const liq_color& c = *(pal->entries + i);
            plte.push_back(c.r); plte.push_back(c.g); plte.push_back(c.b);
            trns.push_back(c.a);
        }
        AppendPngChunk(outPng, {'P','L','T','E'}, plte);
        AppendPngChunk(outPng, {'t','R','N','S'}, trns);

        ByteBuffer filtered;
        filtered.reserve(static_cast<size_t>(h) * (static_cast<size_t>(w) + 1));
        for (int y = 0; y < h; ++y) {
            filtered.push_back(0);
            const uint8_t* row = idxBuf.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
            filtered.insert(filtered.end(), row, row + w);
        }
        uLongf compSz = compressBound(static_cast<uLong>(filtered.size()));
        ByteBuffer idat(compSz);
        bool zOk = (compress2(idat.data(), &compSz, filtered.data(), static_cast<uLong>(filtered.size()), Z_BEST_COMPRESSION) == Z_OK);
        if (zOk) { idat.resize(compSz); AppendPngChunk(outPng, {'I','D','A','T'}, idat); }
        AppendPngChunk(outPng, {'I','E','N','D'}, {});

        liq_result_destroy(res); liq_image_destroy(img); liq_attr_destroy(attr); stbi_image_free(rgba);
        return zOk;
    }

    static bool OptimizeJpegLosslessRam(const ByteBuffer& inJpg, ByteBuffer& outJpg) {
        jpeg_decompress_struct srcInfo{}; jpeg_error_mgr jerr{};
        srcInfo.err = jpeg_std_error(&jerr);
        jpeg_create_decompress(&srcInfo);
        jpeg_mem_src(&srcInfo, inJpg.data(), static_cast<unsigned long>(inJpg.size()));
        if (jpeg_read_header(&srcInfo, TRUE) != JPEG_HEADER_OK) { jpeg_destroy_decompress(&srcInfo); return false; }
        jvirt_barray_ptr* coefs = jpeg_read_coefficients(&srcInfo);

        jpeg_compress_struct dstInfo{}; dstInfo.err = jpeg_std_error(&jerr);
        jpeg_create_compress(&dstInfo);
        unsigned char* outBuf = nullptr; unsigned long outSz = 0;
        jpeg_mem_dest(&dstInfo, &outBuf, &outSz);
        jpeg_copy_critical_parameters(&srcInfo, &dstInfo);
        dstInfo.optimize_coding = TRUE;
        jpeg_simple_progression(&dstInfo);
        jpeg_write_coefficients(&dstInfo, coefs);
        jpeg_finish_compress(&dstInfo);
        if (outBuf && outSz > 0) { outJpg.assign(outBuf, outBuf + outSz); std::free(outBuf); }
        jpeg_destroy_compress(&dstInfo);
        jpeg_finish_decompress(&srcInfo);
        jpeg_destroy_decompress(&srcInfo);
        return !outJpg.empty();
    }

    static void RunOptimizeImages(SuiteState& state) {
        state.activeTaskName = "Otimizando Imagens";
        const std::unordered_set<std::string> targetExts = {".png", ".jpg", ".jpeg"};
        std::vector<fs::path> images; std::error_code ec;
        for (fs::recursive_directory_iterator it(state.currentDir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && targetExts.find(FileTools::ToLower(it->path().extension().string())) != targetExts.end()) images.push_back(it->path());
        }
        int total = static_cast<int>(images.size());
        state.progressTotal.store(total); state.progressCurrent.store(0);
        if (total == 0) { state.AppendLog("Nenhuma imagem PNG/JPG encontrada."); return; }

        std::atomic<size_t> nextIdx{0}; std::atomic<int> okCount{0};
        auto worker = [&]() {
            state.ApplyEfficiencyHardwareLimits();
            while (!state.cancelRequested.load()) {
                size_t idx = nextIdx.fetch_add(1);
                if (idx >= images.size()) break;
                const fs::path& src = images.at(idx);
                ByteBuffer rawBytes, optBytes;
                if (ReadFileBytes(src, rawBytes)) {
                    std::string ext = FileTools::ToLower(src.extension().string());
                    bool ok = (ext == ".png") ? QuantizePng256Ram(rawBytes, optBytes) : OptimizeJpegLosslessRam(rawBytes, optBytes);
                    if (ok && !optBytes.empty() && optBytes.size() < rawBytes.size()) WriteFileBytesSafe(src, optBytes.data(), optBytes.size());
                    okCount.fetch_add(1);
                }
                state.progressCurrent.fetch_add(1);
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(worker);
        for (auto& th : pool) if (th.joinable()) th.join();
        state.AppendLog("Concluído! " + std::to_string(okCount.load()) + "/" + std::to_string(total));
    }
};

} // namespace WorickBSuite

