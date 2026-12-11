#pragma once

#include "KiraThorneUI_Android.h"
#include "KiraThorneUI_Icons.h"
#include "SuiteCore.hpp"
#include <algorithm>

namespace WorickBSuite {

class SuiteApp {
public:
    SuiteState state;
    int activeTab = 0;
    std::function<void(TaskType)> onLaunchTask;

    void RenderHeader(KTUI::Context& ctx) {
        if (auto p = ctx.Panel()) {
            std::string title = std::string(KTUI_Icons::Gamepad) + "  Worick B. Ren'Py Suite";
            ctx.TextColored(ctx.style.accent, title, true);
            ctx.SameLineRight(145).ThemeSwitcherButton(145, 32);

            std::string loc = std::string(KTUI_Icons::Folder) + "  " + state.GetDisplayLocation();
            ctx.AlignText().TextColored(ctx.style.text, loc, true);
            ctx.SameLineRight(115);
            if (auto d = ctx.Disabled(state.isBusy.load())) {
                std::string btnDir = std::string(KTUI_Icons::Search) + " Pasta";
                if (ctx.Button(btnDir, 115, 34)) {
                    state.browseTempDir = state.currentDir;
                    ctx.OpenPopup("modal_folder");
                }
            }
        }
    }

    void RenderProgress(KTUI::Context& ctx) {
        bool busy = state.isBusy.load();
        int cur = state.progressCurrent.load();
        int tot = state.progressTotal.load();
        if (!busy && tot <= 0) return;

        if (auto p = ctx.Panel()) {
            if (busy) {
                ctx.Spinner(20);
                ctx.SameLine().AlignText().TextColored(ctx.style.accent, state.activeTaskName, true);
                ctx.SameLineRight(105);
                bool cancelling = state.cancelRequested.load();
                if (auto d = ctx.Disabled(cancelling)) {
                    std::string cLbl = cancelling ? "Parando..." : (std::string(KTUI_Icons::SquareX) + " Cancelar");
                    if (ctx.Button(cLbl, 105, 32, ctx.style.danger, ctx.style.buttonHover)) {
                        state.cancelRequested.store(true);
                        state.AppendLog("[!] Cancelamento solicitado...");
                    }
                }
            } else {
                std::string doneLbl = std::string(KTUI_Icons::CheckCircle) + "  " + state.activeTaskName;
                ctx.TextColored(ctx.style.success, doneLbl, true);
            }
            float frac = (tot > 0) ? (static_cast<float>(cur) / static_cast<float>(tot)) : 0.0f;
            int pct = static_cast<int>(frac * 100.0f);
            std::string ov = std::to_string(pct) + "% (" + std::to_string(cur) + "/" + std::to_string(tot) + ")";
            if (busy && cur > 0 && tot > cur) {
                uint64_t el = SuiteState::NowMs() - state.taskStartMs.load();
                uint64_t rem = ((el / static_cast<uint64_t>(cur)) * static_cast<uint64_t>(tot - cur)) / 1000ULL;
                ov += " - " + std::to_string(rem) + "s";
            }
            ctx.ProgressBar(frac, -1, 22, ctx.style.button, ov);
        }
    }

    void RenderTabArquivos(KTUI::Context& ctx) {
        auto dis = ctx.Disabled(state.isBusy.load());
        ctx.SeparatorText("SCRIPTS & PROJETO");
        std::vector<std::string> r1 = {
            std::string(KTUI_Icons::BarChart2) + " Extensões",
            std::string(KTUI_Icons::Code) + " Ren. Ext. RPY"
        };
        int hit1 = ctx.ButtonRow(r1, 44);
        if (hit1 == 0 && onLaunchTask) onLaunchTask(TaskType::ListarExtensoes);
        if (hit1 == 1 && onLaunchTask) onLaunchTask(TaskType::RenomearRpy);

        ctx.SeparatorText("PACOTES REN'PY (.RPA)");
        std::vector<std::string> r2 = {
            std::string(KTUI_Icons::Download) + " Extrair RPA",
            std::string(KTUI_Icons::Archive) + " Compactar RPA"
        };
        int hit2 = ctx.ButtonRow(r2, 44);
        if (hit2 == 0 && onLaunchTask) onLaunchTask(TaskType::ExtrairRpa);
        if (hit2 == 1) ctx.OpenPopup("modal_pack_rpa");

        ctx.SeparatorText("MANUTENÇÃO");
        std::string delBtn = std::string(KTUI_Icons::Trash2) + "  Deletar Arquivos por Categoria";
        if (ctx.Button(delBtn, -1, 44, ctx.style.danger, ctx.style.buttonHover)) {
            ctx.OpenPopup("modal_delete");
        }
    }

    void RenderTabMidia(KTUI::Context& ctx) {
        auto dis = ctx.Disabled(state.isBusy.load());
        ctx.SeparatorText("IMAGENS (WEBP / PNG / JPG)");
        std::vector<std::string> r1 = {
            std::string(KTUI_Icons::Image) + " Conv. WebP",
            std::string(KTUI_Icons::RefreshCw) + " Restaurar WebP"
        };
        int hit1 = ctx.ButtonRow(r1, 44);
        if (hit1 == 0) ctx.OpenPopup("modal_webp");
        if (hit1 == 1 && onLaunchTask) onLaunchTask(TaskType::RestaurarWebP);

        std::string optBtn = std::string(KTUI_Icons::Zap) + "  Otimizar PNG / JPG";
        if (ctx.Button(optBtn, -1, 42) && onLaunchTask) onLaunchTask(TaskType::OtimizarImagens);

        ctx.SeparatorText("ÁUDIO & VÍDEO");
        std::vector<std::string> r2 = {
            std::string(KTUI_Icons::Headphones) + " Conv. Áudios",
            std::string(KTUI_Icons::Film) + " Conv. Vídeos"
        };
        int hit2 = ctx.ButtonRow(r2, 44);
        if (hit2 == 0 && onLaunchTask) onLaunchTask(TaskType::ConverterAudios);
        if (hit2 == 1 && onLaunchTask) onLaunchTask(TaskType::ConverterVideos);
    }

    void RenderTabConsole(KTUI::Context& ctx) {
        ctx.KeyValue("Caminho Ativo", state.currentDir.string(), ctx.style.accent);
        std::string logs = state.GetLogSnapshot();
        int logH = std::clamp(ctx.GetLogicalHeight() - 390, 160, 280);
        ctx.InputTextMultiline("console_out", logs, -1, logH, true);

        std::vector<std::string> btns = {
            std::string(KTUI_Icons::Copy) + " Copiar Log",
            std::string(KTUI_Icons::Trash2) + " Limpar"
        };
        int hit = ctx.ButtonRow(btns, 38);
        if (hit == 0) {
            if (state.onCopyClipboard) state.onCopyClipboard(logs);
            ctx.Toast("Log copiado!", ctx.style.success, 2000);
        } else if (hit == 1) {
            std::lock_guard<std::mutex> lock(state.logMutex);
            state.logOutput.clear();
        }
    }

    void RenderFolderModal(KTUI::Context& ctx) {
        int modalH = std::max(340, ctx.GetLogicalHeight() - 140);
        if (auto m = ctx.Modal("modal_folder", 360, modalH)) {
            std::string hdr = std::string(KTUI_Icons::Folder) + "  " + state.browseTempDir.filename().string();
            ctx.TextColored(ctx.style.accent, hdr, true);
            ctx.Separator();
            int listH = std::max(160, modalH - 125);
            if (auto c = ctx.Child("dir_list", -1, listH, true)) {
                std::error_code ec;
                fs::path lim = fs::weakly_canonical(state.rootLimit, ec);
                fs::path cur = fs::weakly_canonical(state.browseTempDir, ec);
                if (cur != lim && cur.has_parent_path()) {
                    std::string backLbl = std::string(KTUI_Icons::ChevronLeft) + "  Voltar (..)";
                    if (ctx.SelectableRow(backLbl, "", false, 40)) state.browseTempDir = cur.parent_path();
                }
                std::vector<fs::path> dirs;
                for (const auto& e : fs::directory_iterator(cur, fs::directory_options::skip_permission_denied, ec)) {
                    if (e.is_directory(ec)) {
                        std::string fn = e.path().filename().string();
                        if (!fn.empty() && fn.front() != '.') dirs.push_back(e.path());
                    }
                }
                std::sort(dirs.begin(), dirs.end());
                for (size_t i = 0; i < dirs.size(); ++i) {
                    auto scopeId = ctx.ID(static_cast<int>(i));
                    std::string rowLbl = std::string(KTUI_Icons::Folder) + "  " + dirs.at(i).filename().string();
                    if (ctx.SelectableRow(rowLbl, "", false, 40)) state.browseTempDir = dirs.at(i);
                }
            }
            std::vector<std::string> actions = {
                std::string(KTUI_Icons::CheckCircle) + " Definir",
                std::string(KTUI_Icons::SquareX) + " Cancelar"
            };
            int hit = ctx.ButtonRow(actions, 38);
            if (hit == 0) { state.currentDir = state.browseTempDir; state.EnsureValidDirectory(); ctx.CloseCurrentPopup(); }
            else if (hit == 1) ctx.CloseCurrentPopup();
        }
    }

    void RenderModals(KTUI::Context& ctx) {
        if (auto m = ctx.Modal("modal_webp", 330, 220)) {
            ctx.TextColored(ctx.style.accent, "CONVERTER PARA WEBP", true);
            ctx.Separator();
            ctx.ToggleSwitch("Converter gui background?", state.convertGuiBg);
            ctx.ToggleSwitch("Converter para 1080p?", state.convertWebp1080p);
            ctx.Spacing(6);
            std::vector<std::string> btns = { "Iniciar", "Cancelar" };
            int hit = ctx.ButtonRow(btns, 38);
            if (hit == 0) { ctx.CloseCurrentPopup(); if (onLaunchTask) onLaunchTask(TaskType::ConverterWebP); }
            else if (hit == 1) ctx.CloseCurrentPopup();
        }
        if (auto m = ctx.Modal("modal_pack_rpa", 330, 190)) {
            ctx.TextColored(ctx.style.warning, "COMPACTAR PROJETO .RPA", true);
            ctx.Separator();
            ctx.TextWrapped("Empacota os arquivos e remove os originais da pasta atual.");
            ctx.Spacing(6);
            std::vector<std::string> btns = { "Compactar", "Cancelar" };
            int hit = ctx.ButtonRow(btns, 38);
            if (hit == 0) { ctx.CloseCurrentPopup(); if (onLaunchTask) onLaunchTask(TaskType::CompactarRpa); }
            else if (hit == 1) ctx.CloseCurrentPopup();
        }
        if (auto m = ctx.Modal("modal_delete", 340, 325)) {
            ctx.TextColored(ctx.style.danger, "LIMPEZA POR CATEGORIA", true);
            ctx.Separator();
            std::vector<std::string> cats = {
                "RPY (.rpy)", "RPYC (.rpyc)", "Áudios (.mp3/.wav...)", "Vídeos (.mp4/.mkv...)"
            };
            for (int i = 0; i < static_cast<int>(cats.size()); ++i) {
                auto idScope = ctx.ID(i);
                bool sel = (state.deleteCategoryIdx == i);
                if (ctx.SelectableRow(cats.at(static_cast<size_t>(i)), sel ? "Ativo" : "", sel, 36)) {
                    state.deleteCategoryIdx = i;
                }
            }
            ctx.Spacing(6);
            std::vector<std::string> btns = { "Apagar Agora", "Cancelar" };
            int hit = ctx.ButtonRow(btns, 38);
            if (hit == 0) { ctx.CloseCurrentPopup(); if (onLaunchTask) onLaunchTask(TaskType::DeletarArquivos); }
            else if (hit == 1) ctx.CloseCurrentPopup();
        }
        if (auto m = ctx.Modal("modal_perm", 340, 215)) {
            if (!state.needsStoragePermission) {
                ctx.CloseCurrentPopup();
            } else {
                std::string hdr = std::string(KTUI_Icons::ShieldAlert) + "  PERMISSÃO NECESSÁRIA";
                ctx.TextColored(ctx.style.warning, hdr, true);
                ctx.Separator();
                ctx.TextWrapped("Para ler, extrair e otimizar arquivos de jogos no armazenamento, conceda acesso a todos os arquivos.");
                ctx.Spacing(6);
                std::vector<std::string> btns = { "Conceder Acesso", "Agora Não" };
                int hit = ctx.ButtonRow(btns, 38);
                if (hit == 0) {
                    if (state.onRequestStoragePermission) state.onRequestStoragePermission();
                } else if (hit == 1) {
                    state.needsStoragePermission = false;
                    ctx.CloseCurrentPopup();
                }
            }
        }
    }

    void Render(KTUI::Context& ctx) {
        RenderHeader(ctx);
        RenderProgress(ctx);
        std::vector<std::string> tabs = {
            std::string(KTUI_Icons::Folder) + " Arquivos",
            std::string(KTUI_Icons::Film) + " Mídia",
            std::string(KTUI_Icons::Terminal) + " Console"
        };
        ctx.TabBar(activeTab, tabs, 40);
        if (auto p = ctx.Panel()) {
            if (activeTab == 0) RenderTabArquivos(ctx);
            else if (activeTab == 1) RenderTabMidia(ctx);
            else RenderTabConsole(ctx);
        }
        RenderFolderModal(ctx);
        if (state.needsStoragePermission) ctx.OpenPopup("modal_perm");
        RenderModals(ctx);
    }
};

} // namespace WorickBSuite
