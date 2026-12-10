#include "render/StatsOverlay.h"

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
            ImGui::TextColored(ImVec4(0.55f, 0.8f, 1.0f, 1.0f), "ElmujaFGen · stage 4 (x2: %s)", s.method.c_str());
            ImGui::Text("%s  %ux%u  capture %s", s.target.c_str(), s.width, s.height, s.capture.c_str());
            ImGui::Separator();
            if (s.dedupOn)
                ImGui::Text("Game:   %5.1f FPS   (duplicates dropped %.0f/s)", s.captureFps, s.duplicatesPerSec);
            else
                ImGui::Text("Game:   %5.1f FPS", s.captureFps);
            ImGui::Text("Output: %5.1f FPS   (monitor %.0f Hz)", s.outputFps, s.refreshHz);
            if (s.genMode < 2)
                ImGui::TextDisabled("Generation: off (Ctrl+Alt+G to enable x2)");
            else if (!s.genNote.empty())
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Generation x2: %s", s.genNote.c_str());
            else
                ImGui::TextColored(ImVec4(0.5f, 1, 0.5f, 1), "Generation x2: +%.1f frames/s", s.generatedFps);
            if (s.genMode >= 2 && s.method == "optical flow")
                ImGui::TextDisabled("  scene cuts: %llu (frame repeated instead of interpolated)", s.sceneCuts);
            // Не меньше нуля: у WGC метка кадра указывает в будущее, и сумма бывает чуть отрицательной
            ImGui::Text("Added latency: %s%.1f ms", s.displayMeasured ? "" : "~", std::max(0.0, s.addedLatencyMs));
            ImGui::TextDisabled("  capture %.1f + wait %.1f + to screen %s%.1f", s.latCaptureMs, s.latWaitMs,
                                s.displayMeasured ? "" : "~", s.latDisplayMs);
            ImGui::Text("GPU: %.2f ms per generated frame  (all frames %.2f, panel %.2f)", s.gpuGenMs, s.gpuFrameMs,
                        s.gpuUiMs);
            if (!s.clickThrough) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "Overlay is not click-through");
            if (!s.warning.empty()) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", s.warning.c_str());
            ImGui::TextDisabled("Ctrl+Alt+G x2 · Ctrl+Alt+O hide · Ctrl+Alt+F stop");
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
