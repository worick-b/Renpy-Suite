#pragma once

#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <sched.h>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <vector>
#include <functional>

namespace WorickBSuite {

namespace fs = std::filesystem;

enum class TaskType : uint8_t {
    None = 0,
    ListarExtensoes,
    RenomearRpy,
    RestaurarWebP,
    ConverterWebP,
    ConverterAudios,
    ConverterVideos,
    ExtrairRpa,
    CompactarRpa,
    OtimizarImagens,
    DeletarArquivos
};

struct SuiteState {
    fs::path rootLimit = "/storage/emulated/0";
    fs::path currentDir = "/storage/emulated/0/Download";
    fs::path browseTempDir = "/storage/emulated/0/Download";
    fs::path nativeLibDir;

    std::atomic<bool> isBusy{false};
    std::atomic<bool> cancelRequested{false};
    std::atomic<int> progressCurrent{0};
    std::atomic<int> progressTotal{0};
    std::atomic<uint64_t> taskStartMs{0};

    bool convertGuiBg = false;
    bool convertWebp1080p = false;
    bool needsStoragePermission = false;
    std::function<void()> onRequestStoragePermission;
    std::function<void(const std::string&)> onCopyClipboard;
    std::string configFilePath;
    std::string appVersion = "1.0.0";
    std::string updateStatusText = "Toque para checar";
    std::string latestReleaseUrl = std::string("https://github.com") + "/worick-b/Renpy-Suite/releases";
    bool checkingUpdate = false;
    bool updateAvailable = false;

    std::function<void(const std::string&)> onOpenUrl;
    std::function<void(const std::string&)> onCheckUpdate;
    std::function<void()> onSaveConfig;
    int deleteCategoryIdx = 0;
    std::string activeTaskName;
    std::string logOutput;
    std::mutex logMutex;

    void ApplyEfficiencyHardwareLimits() noexcept {
        cpu_set_t mask;
        CPU_ZERO(&mask);
        CPU_SET(0, &mask);
        CPU_SET(1, &mask);
        CPU_SET(2, &mask);
        CPU_SET(3, &mask);
        sched_setaffinity(0, sizeof(cpu_set_t), &mask);
        setpriority(PRIO_PROCESS, 0, 15);
    }

    [[nodiscard]] static uint64_t NowMs() noexcept {
        using namespace std::chrono;
        return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    void EnsureValidDirectory() {
        std::error_code ec;
        if (!fs::exists(rootLimit, ec) || !fs::is_directory(rootLimit, ec)) {
            rootLimit = fs::path("/sdcard");
        }
        if (fs::exists(currentDir, ec) && fs::is_directory(currentDir, ec)) {
            currentDir = fs::canonical(currentDir, ec);
            return;
        }
        fs::path fallback = rootLimit / "Download";
        if (fs::exists(fallback, ec) && fs::is_directory(fallback, ec)) {
            currentDir = fs::canonical(fallback, ec);
        } else {
            currentDir = fs::canonical(rootLimit, ec);
        }
    }

    void AppendLog(std::string_view line) {
        std::lock_guard<std::mutex> lock(logMutex);
        if (logOutput.size() > 16384) logOutput.erase(0, 4096);
        logOutput.append(line);
        logOutput.push_back('\n');
    }

    [[nodiscard]] std::string GetLogSnapshot() {
        std::lock_guard<std::mutex> lock(logMutex);
        return logOutput;
    }

    [[nodiscard]] std::string GetDisplayLocation() const {
        std::string name = currentDir.filename().string();
        std::string lowerName = name;
        for (char& ch : lowerName) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lowerName == "game" && currentDir.has_parent_path()) {
            return currentDir.parent_path().filename().string() + "/" + name;
        }
        return name.empty() ? currentDir.string() : name;
    }
};

} // namespace WorickBSuite

