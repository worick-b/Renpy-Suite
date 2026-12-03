#pragma once

#include "AudioTools.hpp"
#include "FileTools.hpp"
#include "ImageTools.hpp"
#include "RpaEngine.hpp"
#include "SuiteUI.hpp"
#include "VideoTools.hpp"

namespace ShawarmaSuite {

class SuiteController {
public:
    SuiteApp app;
    std::thread workerThread;

    ~SuiteController() {
        app.state.cancelRequested.store(true);
        if (workerThread.joinable()) workerThread.join();
    }

    void Init(ShawarmaUI::Context& ctx) {
        ctx.LoadIconFontFromMemory(
            ShawarmaUI::kIconFontTTF.data(),
            static_cast<int>(ShawarmaUI::kIconFontTTF.size())
        );
        app.state.EnsureValidDirectory();
        app.state.AppendLog("[+] ShawarmaSuite pronta no Redmi 12C (Núcleos 0-3, nice 15).");

        app.onLaunchTask = [this, &ctx](TaskType task) {
            LaunchAsync(ctx, task);
        };
    }

    void LaunchAsync(ShawarmaUI::Context& ctx, TaskType task) {
        if (app.state.isBusy.exchange(true)) return;
        if (workerThread.joinable()) workerThread.join();

        app.state.cancelRequested.store(false);
        app.state.progressCurrent.store(0);
        app.state.progressTotal.store(0);
        app.state.taskStartMs.store(SuiteState::NowMs());
        ctx.RequestRedraw(true);

        workerThread = std::thread([this, &ctx, task]() {
            app.state.ApplyEfficiencyHardwareLimits();
            app.state.EnsureValidDirectory();

            switch (task) {
                case TaskType::ListarExtensoes:
                    FileTools::RunListExtensions(app.state);
                    break;
                case TaskType::RenomearRpy:
                    FileTools::RunRenameRpyExtensions(app.state);
                    break;
                case TaskType::RestaurarWebP:
                    ImageTools::RunRestoreWebP(app.state);
                    break;
                case TaskType::ConverterWebP:
                    ImageTools::RunConvertToWebP(app.state);
                    break;
                case TaskType::ConverterAudios:
                    AudioTools::RunConvertAudios(app.state);
                    break;
                case TaskType::ConverterVideos:
                    VideoTools::RunConvertVideos(app.state);
                    break;
                case TaskType::ExtrairRpa:
                    RpaEngine::RunExtractRpa(app.state);
                    break;
                case TaskType::CompactarRpa:
                    RpaEngine::RunPackRpa(app.state);
                    break;
                case TaskType::OtimizarImagens:
                    ImageTools::RunOptimizeImages(app.state);
                    break;
                case TaskType::DeletarArquivos:
                    FileTools::RunDeleteByCategory(app.state);
                    break;
                default:
                    break;
            }

            bool wasCancelled = app.state.cancelRequested.load();
            app.state.isBusy.store(false);
            if (wasCancelled) {
                ctx.Toast("Tarefa cancelada!", ctx.style.warning, 2500);
            } else {
                ctx.Toast("Tarefa concluída!", ctx.style.success, 2500);
            }
            ctx.RequestRedraw(true);
        });
    }
};

} // namespace ShawarmaSuite
