// Главный поток программы: значок в трее, глобальные хоткеи, слежение за окном игры.
//
// Хоткеи регистрируются через RegisterHotKey — это обычный системный механизм,
// без хуков клавиатуры и без вмешательства в процесс игры.
#pragma once

#include "app/GpuLoad.h"
#include "app/Settings.h"
#include "app/TargetWindow.h"
#include "pipeline/Session.h"
#include "tools/TestScene.h"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <memory>
#include <optional>

struct CommandLine {
    int selfTestSeconds = 0;               // --selftest N : тестовая сцена + захват на N секунд, итог в лог
    std::optional<CaptureMethod> capture;  // --capture dda|wgc
    std::optional<bool> clickThrough;      // --click-through on|off
    std::optional<int> genMode;            // --mode x1|x2|x3|auto
    std::optional<bool> vrr;               // --vrr on|off
    std::optional<bool> lowLatency;        // --low-latency on|off
    int autoDepth = 0;                     // --auto-depth 1|2 : диагностика — очередь кадров Auto задана явно
    bool diagDump = false;                 // --diag-dump : сохранить один промежуточный кадр и соседей в PNG
    bool useBlend = false;                 // --interp blend|flow : промежуточный кадр смешиванием (для сравнения)
    bool diagNoExclude = false;            // --diag-no-exclude : не скрывать оверлей от DDA (диагностика)
    bool diagGpu = false;                  // --diag-gpu : замер, когда GPU выполняет нашу работу
    std::optional<int> gpuPriority;        // --gpu-priority realtime|high|normal (off = normal)
    bool testScene = false;                // --test-scene : сразу открыть тестовую сцену
    double testFps = 37.5;                 // --test-fps 40
    int testGpuLoad = 0;                   // --test-gpu-load 100 (нагрузка на GPU в тестовой сцене)
    bool sceneOnly = false;                // --scene-only : служебный — только тестовая сцена (процесс «игры»)
    bool flowTest = false;                 // --flow-test [ШxВ] : стенд качества интерполяции (logs/flowtest.log)
    int flowTestW = 1920, flowTestH = 1080;

    static CommandLine Parse();
};

// Служебный режим --scene-only: тестовая сцена в отдельном процессе. Самопроверка запускает её так,
// чтобы «игра» была чужим процессом, как в жизни (важно для приоритетов на видеокарте).
int RunTestSceneProcess(const CommandLine& cmd);
// Стенд качества интерполяции (--flow-test): см. tools/FlowTest.h
int RunFlowTestProcess(const CommandLine& cmd);

class App {
public:
    int Run(const CommandLine& cmd);

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void ToggleOnForegroundWindow();
    bool StartSession(HWND target);
    void StopSession(const wchar_t* reason);
    void RestartSession();
    void TrackTarget();

    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTrayTip();
    void ShowTrayMenu();
    void HandleMenuCommand(UINT id);
    void Notify(const std::wstring& title, const std::wstring& text);
    void SaveSettings();
    void ToggleGeneration();
    void SetGenerationMode(int mode);  // x2 / x3 / Auto (и включить генерацию)
    void ApplyGeneration();            // передать режим в сессию, сохранить, записать в лог

    void BeginSelfTest();
    void FinishSelfTest();
    bool StartSceneProcess();
    void StopSceneProcess();

    HWND hwnd_ = nullptr;
    std::string modeHotkey_ = "Ctrl+Alt+M";  // какой хоткей режимов удалось занять
    GpuLoadMonitor gpuLoad_;                 // загрузка видеокарты по счётчикам Windows (для панели)
    int trackTicks_ = 0;
    Settings settings_;
    CommandLine cmd_;
    std::filesystem::path exeDir_, logDir_, settingsFile_;

    std::unique_ptr<Session> session_;
    TargetInfo target_;
    TestScene testScene_;           // сцена из меню трея (в нашем процессе)
    HANDLE sceneProcess_ = nullptr;  // сцена самопроверки (отдельный процесс)
    HWND sceneHwnd_ = nullptr;

    NOTIFYICONDATAW nid_{};
    UINT taskbarCreatedMsg_ = 0;
    bool selfTest_ = false;
    int exitCode_ = 0;
};
