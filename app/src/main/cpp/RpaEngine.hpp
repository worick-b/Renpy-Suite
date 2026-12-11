#pragma once

#include "FileTools.hpp"
#include "SuiteCore.hpp"
#include <zlib.h>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <iomanip>

namespace WorickBSuite {

struct RpaEntry {
    uint64_t offset = 0;
    uint64_t length = 0;
    std::string prefix;
};

class RpaEngine {
public:
    using ByteBuffer = std::vector<uint8_t>;
    using IndexMap = std::unordered_map<std::string, RpaEntry>;

    static bool ZlibDecompress(const ByteBuffer& compressed, ByteBuffer& outRaw) {
        outRaw.clear();
        if (compressed.empty()) return false;

        z_stream strm{};
        strm.next_in = const_cast<Bytef*>(compressed.data());
        strm.avail_in = static_cast<uInt>(compressed.size());

        if (inflateInit(&strm) != Z_OK) return false;

        ByteBuffer chunk(32768, 0);
        int ret = Z_OK;
        while (ret == Z_OK) {
            strm.next_out = chunk.data();
            strm.avail_out = static_cast<uInt>(chunk.size());
            ret = inflate(&strm, Z_NO_FLUSH);
            if (ret != Z_OK && ret != Z_STREAM_END) {
                inflateEnd(&strm);
                return false;
            }
            size_t produced = chunk.size() - strm.avail_out;
            outRaw.insert(outRaw.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
        }
        inflateEnd(&strm);
        return ret == Z_STREAM_END;
    }

    static bool ZlibCompress(const ByteBuffer& raw, ByteBuffer& outCompressed) {
        outCompressed.clear();
        uLongf bound = compressBound(static_cast<uLong>(raw.size()));
        outCompressed.resize(bound);

        int res = compress2(outCompressed.data(), &bound, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_SPEED);
        if (res != Z_OK) return false;

        outCompressed.resize(bound);
        return true;
    }

private:
    class PickleReader {
        const ByteBuffer& buf;
        size_t pos = 0;

    public:
        explicit PickleReader(const ByteBuffer& data) noexcept : buf(data) {}

        [[nodiscard]] bool HasBytes(size_t n) const noexcept { return pos + n <= buf.size(); }

        uint8_t ReadU8() {
            if (!HasBytes(1)) return 0;
            return buf.at(pos++);
        }

        uint16_t ReadU16LE() {
            if (!HasBytes(2)) return 0;
            uint16_t v = static_cast<uint16_t>(buf.at(pos)) |
                         (static_cast<uint16_t>(buf.at(pos + 1)) << 8);
            pos += 2;
            return v;
        }

        uint32_t ReadU32LE() {
            if (!HasBytes(4)) return 0;
            uint32_t v = static_cast<uint32_t>(buf.at(pos)) |
                         (static_cast<uint32_t>(buf.at(pos + 1)) << 8) |
                         (static_cast<uint32_t>(buf.at(pos + 2)) << 16) |
                         (static_cast<uint32_t>(buf.at(pos + 3)) << 24);
            pos += 4;
            return v;
        }

        uint64_t ReadU64LE() {
            uint64_t lo = ReadU32LE();
            uint64_t hi = ReadU32LE();
            return lo | (hi << 32);
        }

        std::string ReadBytesStr(size_t len) {
            if (!HasBytes(len)) { pos = buf.size(); return {}; }
            std::string s(reinterpret_cast<const char*>(buf.data() + pos), len);
            pos += len;
            return s;
        }

        std::string ReadLine() {
            size_t start = pos;
            while (pos < buf.size() && buf.at(pos) != '\n') ++pos;
            std::string line(reinterpret_cast<const char*>(buf.data() + start), pos - start);
            if (pos < buf.size() && buf.at(pos) == '\n') ++pos;
            return line;
        }

        bool ParseRpaIndex(IndexMap& outMap) {
            outMap.clear();
            struct Val {
                enum Kind { None, Int, Str, List, Tuple, Dict, Mark } kind = None;
                uint64_t num = 0;
                std::string str;
                std::vector<Val> items;
                std::vector<std::pair<Val, Val>> dictItems;
            };
            std::vector<Val> stack;
            std::unordered_map<uint32_t, Val> memo;
            uint32_t nextPutId = 0;

            while (HasBytes(1)) {
                uint8_t op = ReadU8();
                if (op == '.') break;
                if (op == 0x80 || op == 0x95) { if (op == 0x80) ReadU8(); else ReadU64LE(); }
                else if (op == '(') stack.push_back(Val{Val::Mark});
                else if (op == '}') stack.push_back(Val{Val::Dict});
                else if (op == ']') stack.push_back(Val{Val::List});
                else if (op == 'K') stack.push_back(Val{Val::Int, ReadU8()});
                else if (op == 'M') stack.push_back(Val{Val::Int, ReadU16LE()});
                else if (op == 'J') stack.push_back(Val{Val::Int, ReadU32LE()});
                else if (op == 0x8A || op == 0x8B) {
                    size_t n = (op == 0x8A) ? ReadU8() : ReadU32LE();
                    uint64_t v = 0;
                    for (size_t i = 0; i < n && i < 8; ++i) v |= (static_cast<uint64_t>(ReadU8()) << (i * 8));
                    if (n > 8) ReadBytesStr(n - 8);
                    stack.push_back(Val{Val::Int, v});
                } else if (op == 'I' || op == 'L') {
                    std::string s = ReadLine();
                    if (!s.empty() && s.back() == 'L') s.pop_back();
                    stack.push_back(Val{Val::Int, static_cast<uint64_t>(std::strtoull(s.c_str(), nullptr, 10))});
                } else if (op == 'U' || op == 'T' || op == 'X' || op == 'C' || op == 'B' || op == 0x8C) {
                    size_t len = (op == 'U' || op == 'C' || op == 0x8C) ? ReadU8() : ReadU32LE();
                    stack.push_back(Val{Val::Str, 0, ReadBytesStr(len)});
                } else if (op == 0x8E) {
                    size_t len = static_cast<size_t>(ReadU64LE());
                    stack.push_back(Val{Val::Str, 0, ReadBytesStr(len)});
                } else if (op == 'q' || op == 'r') {
                    uint32_t id = (op == 'q') ? ReadU8() : ReadU32LE();
                    if (!stack.empty()) memo.insert_or_assign(id, stack.back());
                } else if (op == 0x94) {
                    if (!stack.empty()) memo.insert_or_assign(nextPutId++, stack.back());
                } else if (op == 'h' || op == 'j') {
                    uint32_t id = (op == 'h') ? ReadU8() : ReadU32LE();
                    if (auto it = memo.find(id); it != memo.end()) stack.push_back(it->second);
                } else if (op == 't' || op == 0x85 || op == 0x86 || op == 0x87) {
                    Val tup{Val::Tuple};
                    if (op == 't') {
                        while (!stack.empty() && stack.back().kind != Val::Mark) {
                            tup.items.insert(tup.items.begin(), std::move(stack.back()));
                            stack.pop_back();
                        }
                        if (!stack.empty()) stack.pop_back();
                    } else {
                        size_t cnt = (op == 0x85) ? 1 : (op == 0x86 ? 2 : 3);
                        for (size_t i = 0; i < cnt && !stack.empty(); ++i) {
                            tup.items.insert(tup.items.begin(), std::move(stack.back()));
                            stack.pop_back();
                        }
                    }
                    stack.push_back(std::move(tup));
                } else if (op == 'a' || op == 'e') {
                    std::vector<Val> elems;
                    if (op == 'a' && !stack.empty()) { elems.push_back(std::move(stack.back())); stack.pop_back(); }
                    else {
                        while (!stack.empty() && stack.back().kind != Val::Mark) {
                            elems.insert(elems.begin(), std::move(stack.back()));
                            stack.pop_back();
                        }
                        if (!stack.empty()) stack.pop_back();
                    }
                    if (!stack.empty() && stack.back().kind == Val::List) {
                        for (auto& el : elems) stack.back().items.push_back(std::move(el));
                    }
                } else if (op == 's' && stack.size() >= 3) {
                    Val v = std::move(stack.back()); stack.pop_back();
                    Val k = std::move(stack.back()); stack.pop_back();
                    if (stack.back().kind == Val::Dict) stack.back().dictItems.emplace_back(std::move(k), std::move(v));
                } else if (op == 'u') {
                    std::vector<Val> kv;
                    while (!stack.empty() && stack.back().kind != Val::Mark) {
                        kv.insert(kv.begin(), std::move(stack.back()));
                        stack.pop_back();
                    }
                    if (!stack.empty()) stack.pop_back();
                    if (!stack.empty() && stack.back().kind == Val::Dict) {
                        for (size_t i = 0; i + 1 < kv.size(); i += 2) {
                            stack.back().dictItems.emplace_back(std::move(kv.at(i)), std::move(kv.at(i + 1)));
                        }
                    }
                }
            }
            if (stack.empty() || stack.back().kind != Val::Dict) return false;
            for (const auto& pair : stack.back().dictItems) {
                if (pair.first.kind == Val::Str && pair.second.kind == Val::List && !pair.second.items.empty()) {
                    const auto& tup = pair.second.items.front();
                    if (tup.items.size() >= 2) {
                        RpaEntry ent{tup.items.at(0).num, tup.items.at(1).num, (tup.items.size() >= 3) ? tup.items.at(2).str : ""};
                        outMap.emplace(pair.first.str, std::move(ent));
                    }
                }
            }
            return !outMap.empty();
        }
    };

    static void AppendU64Pickle(ByteBuffer& out, uint64_t val) {
        if (val <= 0xFFULL) { out.push_back('K'); out.push_back(static_cast<uint8_t>(val)); }
        else if (val <= 0xFFFFULL) {
            out.push_back('M');
            out.push_back(static_cast<uint8_t>(val & 0xFF));
            out.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
        } else {
            out.push_back(0x8A); out.push_back(8);
            for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFF));
        }
    }

    static ByteBuffer SerializeRpaIndex(const IndexMap& indexMap) {
        ByteBuffer out;
        out.reserve(indexMap.size() * 64 + 16);
        out.push_back(0x80); out.push_back(0x02);
        out.push_back('}'); out.push_back('(');
        for (const auto& kv : indexMap) {
            uint32_t len = static_cast<uint32_t>(kv.first.size());
            out.push_back('T');
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((len >> (i * 8)) & 0xFF));
            out.insert(out.end(), kv.first.begin(), kv.first.end());
            out.push_back(']');
            AppendU64Pickle(out, kv.second.offset);
            AppendU64Pickle(out, kv.second.length);
            out.push_back(0x86); out.push_back('a');
        }
        out.push_back('u'); out.push_back('.');
        return out;
    }

public:
    static void RunExtractRpa(SuiteState& state) {
        state.activeTaskName = "Extraindo RPA";
        std::vector<fs::path> rpaFiles;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(state.currentDir, ec)) {
            if (entry.is_regular_file(ec) && FileTools::ToLower(entry.path().extension().string()) == ".rpa") {
                rpaFiles.push_back(entry.path());
            }
        }
        if (rpaFiles.empty()) { state.AppendLog("[-] Nenhum .rpa encontrado."); return; }

        struct LoadedRpa { fs::path path; uint64_t key; IndexMap entries; };
        std::vector<LoadedRpa> loadedList;
        int totalInternalFiles = 0;

        for (const auto& rpaPath : rpaFiles) {
            std::ifstream in(rpaPath, std::ios::binary);
            std::string header;
            if (!in.is_open() || !std::getline(in, header)) continue;
            std::istringstream hs(header);
            std::string magic, offHex, keyHex;
            hs >> magic >> offHex >> keyHex;
            uint64_t idxOffset = std::strtoull(offHex.c_str(), nullptr, 16);
            uint64_t key = (magic == "RPA-3.0") ? std::strtoull(keyHex.c_str(), nullptr, 16) : 0ULL;

            in.seekg(static_cast<std::streamoff>(idxOffset), std::ios::beg);
            ByteBuffer comp((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            ByteBuffer rawPickle;
            IndexMap idxMap;
            if (ZlibDecompress(comp, rawPickle) && PickleReader(rawPickle).ParseRpaIndex(idxMap)) {
                totalInternalFiles += static_cast<int>(idxMap.size());
                loadedList.push_back(LoadedRpa{rpaPath, key, std::move(idxMap)});
            } else {
                state.AppendLog("[-] Falha no índice: " + rpaPath.filename().string());
            }
        }

        state.progressTotal.store(totalInternalFiles);
        state.progressCurrent.store(0);
        state.AppendLog("[+] Extraindo " + std::to_string(totalInternalFiles) + " arquivos de " + std::to_string(loadedList.size()) + " RPA...");

        fs::path outRoot = state.currentDir / "extraido";
        fs::create_directories(outRoot, ec);
        std::unordered_set<std::string> createdDirs;
        std::vector<char> writeBuf(262144, 0);
        ByteBuffer ioBuf(262144, 0);
        int removed = 0;

        for (const auto& rpa : loadedList) {
            if (state.cancelRequested.load()) break;
            std::ifstream in(rpa.path, std::ios::binary);
            if (!in.is_open()) continue;
            bool ok = true;

            for (const auto& item : rpa.entries) {
                if (state.cancelRequested.load()) { ok = false; break; }
                uint64_t off = item.second.offset ^ rpa.key;
                uint64_t len = item.second.length ^ rpa.key;
                fs::path dest = outRoot / fs::path(item.first);
                std::string parentStr = dest.parent_path().string();
                if (createdDirs.insert(parentStr).second) {
                    fs::create_directories(dest.parent_path(), ec);
                }

                std::ofstream out(dest, std::ios::binary | std::ios::trunc);
                out.rdbuf()->pubsetbuf(writeBuf.data(), static_cast<std::streamsize>(writeBuf.size()));
                if (!out.is_open()) { ok = false; break; }

                if (!item.second.prefix.empty()) {
                    out.write(item.second.prefix.data(), static_cast<std::streamsize>(item.second.prefix.size()));
                }
                uint64_t rem = len - item.second.prefix.size();
                in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
                while (rem > 0 && in) {
                    size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, ioBuf.size()));
                    in.read(reinterpret_cast<char*>(ioBuf.data()), static_cast<std::streamsize>(chunk));
                    out.write(reinterpret_cast<const char*>(ioBuf.data()), static_cast<std::streamsize>(chunk));
                    rem -= chunk;
                }
                state.progressCurrent.fetch_add(1);
            }
            in.close();
            if (ok && !state.cancelRequested.load() && fs::remove(rpa.path, ec)) ++removed;
        }
        if (state.cancelRequested.load()) state.AppendLog("[!] Extração cancelada pelo usuário.");
        else state.AppendLog("[✓] RPA extraídos: " + std::to_string(removed) + "/" + std::to_string(loadedList.size()));
    }

    static void RunPackRpa(SuiteState& state) {
        state.activeTaskName = "Compactando RPA";
        const std::unordered_set<std::string> ignored = {
            "script_version.txt", "shaders.txt", "build_info.json", "suite_historico.txt"
        };
        const std::vector<std::pair<std::string, std::unordered_set<std::string>>> rules = {
            {"audio.rpa",   {".opus", ".mp3", ".ogg", ".wav"}},
            {"video.rpa",   {".webm", ".mp4"}},
            {"images.rpa",  {".png", ".jpg", ".jpeg", ".webp"}},
            {"font.rpa",    {".ttf", ".otf"}},
            {"script.rpa",  {".rpy", ".rpyc"}},
            {"archive.rpa", {".txt", ".json", ".xml"}}
        };

        std::map<std::string, std::vector<fs::path>> buckets;
        int totalFiles = 0;
        std::error_code ec;
        auto opts = fs::directory_options::skip_permission_denied;

        for (fs::recursive_directory_iterator it(state.currentDir, opts, ec), end; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec)) continue;
            std::string fnLower = FileTools::ToLower(it->path().filename().string());
            std::string extLower = FileTools::ToLower(it->path().extension().string());
            if (extLower == ".rpa" || ignored.find(fnLower) != ignored.end()) continue;

            for (const auto& rule : rules) {
                if (rule.second.find(extLower) != rule.second.end()) {
                    buckets.try_emplace(rule.first).first->second.push_back(it->path());
                    ++totalFiles;
                    break;
                }
            }
        }

        state.progressTotal.store(totalFiles);
        state.progressCurrent.store(0);
        if (buckets.empty()) {
            state.AppendLog("[-] Nenhum arquivo válido para compactar.");
            return;
        }

        state.AppendLog("[+] Iniciando geração de " + std::to_string(buckets.size()) + " pacote(s) .rpa...");
        constexpr uint32_t kObfuscationKey = 0xDEADBEEFu;

        for (const auto& bucket : buckets) {
            fs::path outRpa = state.currentDir / bucket.first;
            std::ofstream out(outRpa, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                state.AppendLog("[-] Falha ao criar: " + bucket.first);
                continue;
            }

            uint64_t offset = 34ULL;
            out.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
            IndexMap indexMap;
            ByteBuffer ioBuf(65536, 0);
            bool packOk = true;

            for (const auto& src : bucket.second) {
                std::ifstream in(src, std::ios::binary);
                if (!in.is_open()) { packOk = false; break; }

                uint64_t fileLen = 0;
                while (in) {
                    in.read(reinterpret_cast<char*>(ioBuf.data()), static_cast<std::streamsize>(ioBuf.size()));
                    std::streamsize got = in.gcount();
                    if (got > 0) {
                        out.write(reinterpret_cast<const char*>(ioBuf.data()), got);
                        fileLen += static_cast<uint64_t>(got);
                    }
                }
                std::string relKey = fs::relative(src, state.currentDir, ec).generic_string();
                indexMap.emplace(std::move(relKey), RpaEntry{offset ^ kObfuscationKey, fileLen ^ kObfuscationKey, ""});
                offset += fileLen;
                state.progressCurrent.fetch_add(1);
            }

            ByteBuffer rawPickle = SerializeRpaIndex(indexMap);
            ByteBuffer compPickle;
            if (!packOk || !ZlibCompress(rawPickle, compPickle)) {
                out.close();
                fs::remove(outRpa, ec);
                state.AppendLog("[-] Erro ao comprimir índice de " + bucket.first + " (originais mantidos).");
                continue;
            }

            out.write(reinterpret_cast<const char*>(compPickle.data()), static_cast<std::streamsize>(compPickle.size()));
            out.seekp(0, std::ios::beg);
            char hdrBuf = '\0';
            std::string headerStr = "RPA-3.0 ";
            std::ostringstream oss;
            oss << "RPA-3.0 " << std::hex << std::setfill('0') << std::setw(16) << offset
                << " " << std::setw(8) << kObfuscationKey << "\n";
            std::string finalHdr = oss.str();
            out.write(finalHdr.data(), static_cast<std::streamsize>(finalHdr.size()));
            out.close();

            if (fs::exists(outRpa, ec) && fs::file_size(outRpa, ec) > 0) {
                for (const auto& src : bucket.second) fs::remove(src, ec);
                state.AppendLog("[✓] " + bucket.first + " gerado e originais limpos!");
            }
        }
        FileTools::CleanEmptyDirectories(state.currentDir);
    }
};

} // namespace WorickBSuite
