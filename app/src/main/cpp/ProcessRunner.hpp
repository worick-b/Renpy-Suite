#pragma once

#include "SuiteCore.hpp"
#include <array>
#include <cstdint>
#include <fcntl.h>
#include <functional>
#include <poll.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace WorickBSuite {

struct ProcessResult {
    int exitCode = -1;
    std::vector<uint8_t> stdoutBytes;
    std::string stderrText;
};

class ProcessRunner {
public:
    using ProgressCb = std::function<void(std::string_view)>;

    static ProcessResult RunWithInputFd(const fs::path& binPath,
                                        const fs::path& inputFile,
                                        const std::vector<std::string>& args,
                                        const std::atomic<bool>& cancelFlag,
                                        const ProgressCb& onStderrChunk = nullptr) {
        ProcessResult res;
        int inFd = open(inputFile.c_str(), O_RDONLY);
        if (inFd < 0) {
            res.stderrText = "Não foi possível abrir o arquivo de entrada.";
            return res;
        }

        std::array<int, 2> outPipe{-1, -1};
        std::array<int, 2> errPipe{-1, -1};
        if (pipe(outPipe.data()) != 0) { close(inFd); return res; }
        if (pipe(errPipe.data()) != 0) { close(inFd); close(outPipe.at(0)); close(outPipe.at(1)); return res; }

        pid_t pid = fork();
        if (pid < 0) {
            close(inFd); close(outPipe.at(0)); close(outPipe.at(1)); close(errPipe.at(0)); close(errPipe.at(1));
            return res;
        }

        if (pid == 0) {
            if (inFd != 3) { dup2(inFd, 3); close(inFd); }
            dup2(outPipe.at(1), STDOUT_FILENO);
            dup2(errPipe.at(1), STDERR_FILENO);
            close(outPipe.at(0)); close(outPipe.at(1));
            close(errPipe.at(0)); close(errPipe.at(1));

            int devNull = open("/dev/null", O_RDONLY);
            if (devNull >= 0) { dup2(devNull, STDIN_FILENO); close(devNull); }

            cpu_set_t mask;
            CPU_ZERO(&mask);
            CPU_SET(0, &mask); CPU_SET(1, &mask); CPU_SET(2, &mask); CPU_SET(3, &mask);
            sched_setaffinity(0, sizeof(cpu_set_t), &mask);
            setpriority(PRIO_PROCESS, 0, 15);

            std::string binStr = binPath.string();
            std::vector<char*> argv;
            argv.reserve(args.size() + 2);
            argv.push_back(const_cast<char*>(binStr.c_str()));
            for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
            argv.push_back(nullptr);

            execv(binStr.c_str(), argv.data());
            _exit(127);
        }

        close(inFd); close(outPipe.at(1)); close(errPipe.at(1));

        std::array<pollfd, 2> pfds{{ {outPipe.at(0), POLLIN, 0}, {errPipe.at(0), POLLIN, 0} }};
        std::array<uint8_t, 65536> buf{};
        int openCount = 2;

        while (openCount > 0) {
            if (cancelFlag.load()) { kill(pid, SIGKILL); break; }
            if (poll(pfds.data(), pfds.size(), 100) <= 0) continue;
            for (size_t i = 0; i < pfds.size(); ++i) {
                auto& pfd = pfds.at(i);
                if (pfd.fd < 0 || (pfd.revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;
                ssize_t n = read(pfd.fd, buf.data(), buf.size());
                if (n > 0) {
                    if (i == 0) res.stdoutBytes.insert(res.stdoutBytes.end(), buf.begin(), buf.begin() + n);
                    else {
                        std::string_view sv(reinterpret_cast<const char*>(buf.data()), static_cast<size_t>(n));
                        res.stderrText.append(sv);
                        if (onStderrChunk) onStderrChunk(sv);
                    }
                } else { close(pfd.fd); pfd.fd = -1; --openCount; }
            }
        }
        if (pfds.at(0).fd >= 0) close(pfds.at(0).fd);
        if (pfds.at(1).fd >= 0) close(pfds.at(1).fd);
        int status = 0;
        waitpid(pid, &status, 0);
        if (!cancelFlag.load() && WIFEXITED(status)) res.exitCode = WEXITSTATUS(status);
        return res;
    }
};

} // namespace WorickBSuite

