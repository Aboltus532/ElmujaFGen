#include "render/StatsOverlay.h"

#include "app/Settings.h"
#include "common/Common.h"
#include "common/Log.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <filesystem>

bool StatsOverlay::Init(ID3D11Device* device, ID3D11DeviceContext* context) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // не сохранять imgui.ini
    io.LogFilename = nullptr;

    // Моноширинный Consolas с кириллицей (цифры не «прыгают» при обновлении)
    wchar_t winDir[MAX_PATH] = {};
    GetWindowsDirectoryW(winDir, MAX_PATH);
    const std::filesystem::path font = std::filesystem::path(winDir) / L"Fonts" / L"consola.ttf";
    if (!std::filesystem::exists(font) || !io.Fonts->AddFontFromFileTTF(ToUtf8(font.wstring()).c_str(), 17.0f)) {
        Log::Warn("Consolas font not found — using the default ImGui font");
        io.Fonts->AddFontDefault();
    }

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.WindowBorderSize = 0.0f;

    if (!ImGui_ImplDX11_Init(device, context)) {
        Log::Error("ImGui_ImplDX11_Init failed");
        ImGui::DestroyContext();
        return false;
    }
    initialized_ = true;
    context_ = context;
    lastFrameQpc_ = QpcNow();
    return true;
}

void StatsOverlay::Shutdown() {
    if (!initialized_) return;
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    initialized_ = false;
}

void StatsOverlay::Render(ID3D11RenderTargetView* rtv, unsigned width, unsigned height, const StatsSnapshot& s,
                          bool showPanel, bool drawMirrorMarker) {
    if (!initialized_) return;

    const int64_t now = QpcNow();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(width), float(height));
    io.DeltaTime = float(std::max(QpcToMs(now - lastFrameQpc_) / 1000.0, 1e-4));
    lastFrameQpc_ = now;

    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();

    if (showPanel) {
        ImGui::SetNextWindowPos(ImVec2(24, 24));
        ImGui::SetNextWindowBgAlpha(0.6f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##stats", nullptr, flags)) {
            ImGui::TextColored(ImVec4(0.55f, 0.8f, 1.0f, 1.0f), "ElmujaFGen · stage 5 (%s)", s.method.c_str());
            ImGui::Text("%s  %ux%u  capture %s", s.target.c_str(), s.width, s.height, s.capture.c_str());
            ImGui::Separator();
            if (s.dedupOn)
                ImGui::Text("Game:   %5.1f FPS   (duplicates dropped %.0f/s)", s.captureFps, s.duplicatesPerSec);
            else
                ImGui::Text("Game:   %5.1f FPS", s.captureFps);
            ImGui::Text("Output: %5.1f FPS   (monitor %.0f Hz%s)", s.outputFps, s.refreshHz, s.vrrOn ? ", VRR" : "");
            char mode[32];
            snprintf(mode, sizeof(mode), "%s%s", s.genMode == kGenAuto ? "Auto" : GenModeName(s.genMode),
                     s.lowLatency ? " low latency" : "");
            if (s.genMode < kGenX2)
                ImGui::TextDisabled("Generation: off (Ctrl+Alt+G to enable)");
            else if (!s.genNote.empty())
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Generation %s: %s", mode, s.genNote.c_str());
            else
                ImGui::TextColored(ImVec4(0.5f, 1, 0.5f, 1), "Generation %s: +%.1f frames/s", mode, s.generatedFps);
            if (s.genMode == kGenAuto && s.autoDelayMs > 0)
                ImGui::TextDisabled("  shown %.1f ms behind the newest game frame, waited for the game %.0f/s%s",
                                    s.autoDelayMs, s.autoHoldsPerSec,
                                    s.autoDepth > 1 ? ", GPU busy: 1 frame queued" : "");
            if (s.genMode >= kGenX2 && s.method == "optical flow")
                ImGui::TextDisabled("  scene cuts: %llu (frame repeated instead of interpolated)", s.sceneCuts);
            if (s.pacingSamples > 0)
                ImGui::Text("Pacing: %.1f ms off the game's motion  (0 = perfectly even)", s.pacingErrMs);
            if (s.vrrRequested && !s.vrrOn)
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "VRR: the GPU driver does not allow tearing");
            else if (s.vrrOn && s.genMode == kGenAuto)
                ImGui::TextDisabled("VRR: not used in Auto (it shows a frame on every refresh)");
            else if (s.vrrOn && s.vrrState == 1)
                ImGui::TextColored(ImVec4(0.5f, 1, 0.5f, 1), "VRR: active (frames shown at exact times)");
            else if (s.vrrOn && s.vrrState == 0)
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "VRR: not active (the monitor runs at a fixed refresh)");
            else if (s.vrrOn)
                ImGui::TextDisabled("VRR: checking...");
            if (s.vrrRequested && s.vrrState != 1 && !s.vrrHint.empty())
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "  %s", s.vrrHint.c_str());
            // Не меньше нуля: у WGC метка кадра указывает в будущее, и сумма бывает чуть отрицательной
            ImGui::Text("Added latency: %s%.1f ms", s.displayMeasured ? "" : "~", std::max(0.0, s.addedLatencyMs));
            ImGui::TextDisabled("  capture %.1f + wait %.1f + to screen %s%.1f", s.latCaptureMs, s.latWaitMs,
                                s.displayMeasured ? "" : "~", s.latDisplayMs);
            ImGui::Text("GPU: %.2f ms per generated frame  (all frames %.2f, panel %.2f)", s.gpuGenMs, s.gpuFrameMs,
                        s.gpuUiMs);
            if (s.gpuTotalPct >= 0) {
                ImGui::Text("GPU load: %.0f%%  (game %.0f%%, ElmujaFGen %.0f%%, priority %s)", s.gpuTotalPct,
                            s.gpuGamePct, s.gpuOursPct, s.gpuPriority.c_str());
                // Видеокарта упёрлась: игра копит кадры в очереди — это и есть задержка, которую убирает Reflex
                if (s.gameOnOtherGpu)
                    ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1),
                                       "  The game renders on another GPU: set it to High performance\n"
                                       "  in Windows Settings > Display > Graphics");
                if (s.gpuTotalPct >= 95.0)
                    ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1),
                                       "  GPU maxed out: the game queues frames (+latency). Cap its FPS ~10%% lower\n"
                                       "  or enable Reflex / NVIDIA Low Latency Mode Ultra");
            }
            if (!s.clickThrough) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Overlay is not click-through");
            if (!s.warning.empty()) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", s.warning.c_str());
            ImGui::TextDisabled("Ctrl+Alt+G on/off · %s x2/x3/Auto · Ctrl+Alt+O hide · Ctrl+Alt+F stop",
                                s.modeHotkey.c_str());
        }
        ImGui::End();
    }

    if (drawMirrorMarker)
        ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(16, 16), IM_COL32(255, 0, 255, 255));

    ImGui::Render();
    // Render target ставим сами: бэкенд ImGui рисует в то, что сейчас привязано
    context_->OMSetRenderTargets(1, &rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}
