#include "app/App.h"

#include "common/Common.h"
#include "common/Log.h"
#include "render/GpuDevice.h"
#include "tools/FlowTest.h"

#include <algorithm>
#include <cwchar>
#include <format>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kMainClass[] = L"ElmujaFGenMain";
constexpr UINT kTrayMessage = WM_APP + 1;

// Идентификаторы хоткеев, таймеров и пунктов меню
enum : int { kHotkeyToggle = 1, kHotkeyStats = 2, kHotkeyGen = 3, kHotkeyMode = 4 };
enum : UINT_PTR { kTimerTrack = 1, kTimerSelfTestStart = 2, kTimerSelfTestEnd = 3 };
enum : UINT {
    kMenuStop = 100,
    kMenuDda,
    kMenuWgc,
    kMenuClickThrough,
    kMenuStats,
    kMenuCsv,
    kMenuGen,
    kMenuModeX2,
    kMenuModeX3,
    kMenuModeAuto,
    kMenuVrr,
    kMenuLowLatency,
    kMenuPrioRealtime,
    kMenuPrioHigh,
    kMenuPrioNormal,
    kMenuTestScene,
    kMenuOpenLogs,
    kMenuExit,
};

std::filesystem::path ExeDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    return std::filesystem::path(path).parent_path();
}

}  // namespace

// ---------------------------------------------------------------------------
// Командная строка
// ---------------------------------------------------------------------------
CommandLine CommandLine::Parse() {
    CommandLine cl;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return cl;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool hasValue = i + 1 < argc;
        if (a == L"--selftest" && hasValue)
            cl.selfTestSeconds = std::max(3, _wtoi(argv[++i]));
        else if (a == L"--capture" && hasValue)
            cl.capture = std::wstring(argv[++i]) == L"wgc" ? CaptureMethod::WGC : CaptureMethod::DDA;
        else if (a == L"--click-through" && hasValue)
            cl.clickThrough = std::wstring(argv[++i]) != L"off";
        else if (a == L"--diag-no-exclude")
            cl.diagNoExclude = true;
        else if (a == L"--test-scene")
            cl.testScene = true;
        else if (a == L"--test-fps" && hasValue)
            cl.testFps = std::max(5.0, _wtof(argv[++i]));
        else if (a == L"--mode" && hasValue) {
            const int m = ParseGenMode(ToUtf8(argv[++i]).c_str());
            if (m) cl.genMode = m;
        } else if (a == L"--auto-depth" && hasValue)
            cl.autoDepth = std::clamp(_wtoi(argv[++i]), 0, 2);
        else if (a == L"--low-latency" && hasValue)
            cl.lowLatency = std::wstring(argv[++i]) != L"off";
        else if (a == L"--vrr" && hasValue)
            cl.vrr = std::wstring(argv[++i]) != L"off";
        else if (a == L"--interp" && hasValue)
            cl.useBlend = std::wstring(argv[++i]) == L"blend";
        else if (a == L"--diag-dump")
            cl.diagDump = true;
        else if (a == L"--diag-gpu")
            cl.diagGpu = true;
        else if (a == L"--gpu-priority" && hasValue)
        {
            const std::wstring v = argv[++i];
            cl.gpuPriority = v == L"off" || v == L"normal" ? 0 : v == L"high" ? 1 : 2;
        }
        else if (a == L"--scene-only")
            cl.sceneOnly = true;
        else if (a == L"--flow-test") {
            cl.flowTest = true;
            int fw = 0, fh = 0;  // необязательный размер: --flow-test 2560x1440
            if (hasValue && swscanf_s(argv[i + 1], L"%dx%d", &fw, &fh) == 2 && fw >= 64 && fh >= 64) {
                cl.flowTestW = fw;
                cl.flowTestH = fh;
                ++i;
            }
        }
        else if (a == L"--test-gpu-load" && hasValue)
            cl.testGpuLoad = std::clamp(_wtoi(argv[++i]), 0, 2000);
    }
    LocalFree(argv);
    return cl;
}

int RunTestSceneProcess(const CommandLine& cmd) {
    const std::filesystem::path logDir = ExeDirectory() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    Log::Init(logDir / L"testscene.log");  // свой файл: elmujafgen.log занят основным процессом
    TestScene scene;
    int code = 2;
    if (scene.Start(cmd.testFps, 960, 540, cmd.testGpuLoad)) {
        while (scene.IsRunning()) Sleep(50);  // сцена живёт, пока её окно не закроют (WM_CLOSE)
        code = 0;
    }
    scene.Stop();
    Log::Shutdown();
    return code;
}

int RunFlowTestProcess(const CommandLine& cmd) {
    const std::filesystem::path logDir = ExeDirectory() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    std::filesystem::remove(logDir / L"flowtest.log", ec);  // каждый прогон стенда — с чистого лога
    Log::Init(logDir / L"flowtest.log");
    Log::Info("==== ElmujaFGen {} flow test ====", FG_VERSION);
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC — для PNG
    const int code = RunFlowTest(logDir, cmd.flowTestW, cmd.flowTestH);
    if (SUCCEEDED(coHr)) CoUninitialize();
    Log::Shutdown();
    return code;
}

// ---------------------------------------------------------------------------
// Запуск и цикл сообщений
// ---------------------------------------------------------------------------
int App::Run(const CommandLine& cmd) {
    cmd_ = cmd;
    selfTest_ = cmd.selfTestSeconds > 0;

    exeDir_ = ExeDirectory();
    logDir_ = exeDir_ / L"logs";
    settingsFile_ = exeDir_ / L"settings.json";
    std::error_code ec;
    std::filesystem::create_directories(logDir_, ec);
    Log::Init(logDir_ / L"elmujafgen.log");
    Log::Info("==== ElmujaFGen {} (stage 5) started ====", FG_VERSION);

    settings_.Load(settingsFile_);
    if (cmd.capture) settings_.capture = *cmd.capture;
    if (cmd.clickThrough) settings_.clickThrough = *cmd.clickThrough;
    if (cmd.genMode) {
        settings_.generation = *cmd.genMode != kGenOff;
        if (*cmd.genMode != kGenOff) settings_.genMode = *cmd.genMode;
    }
    if (cmd.vrr) settings_.vrr = *cmd.vrr;
    if (cmd.lowLatency) settings_.lowLatency = *cmd.lowLatency;
    if (cmd.gpuPriority) settings_.gpuPriority = *cmd.gpuPriority;
    if (!gpuLoad_.Init()) Log::Info("GPU load counters are unavailable — the panel won't show GPU load");

    // Невидимое главное окно: нужно для трея, хоткеев и таймеров
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &App::WndProcThunk;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, kMainClass, L"ElmujaFGen", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (!hwnd_) {
        Log::Error("Failed to create the main window: {}", GetLastError());
        return 1;
    }
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

    AddTrayIcon();

    const bool hkToggle = RegisterHotKey(hwnd_, kHotkeyToggle, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'F') != FALSE;
    const bool hkStats = RegisterHotKey(hwnd_, kHotkeyStats, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'O') != FALSE;
    const bool hkGen = RegisterHotKey(hwnd_, kHotkeyGen, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'G') != FALSE;
    // Хоткей режимов: Ctrl+Alt+M бывает занят другой программой — тогда запасные
    struct ModeKey {
        UINT mods, vk;
        const char* name;
    };
    const ModeKey modeKeys[] = {{MOD_CONTROL | MOD_ALT, 'M', "Ctrl+Alt+M"},
                                {MOD_CONTROL | MOD_ALT, 'N', "Ctrl+Alt+N"},
                                {MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'G', "Ctrl+Alt+Shift+G"}};
    bool hkMode = false;
    for (const ModeKey& k : modeKeys) {
        if (RegisterHotKey(hwnd_, kHotkeyMode, k.mods | MOD_NOREPEAT, k.vk)) {
            hkMode = true;
            modeHotkey_ = k.name;
            break;
        }
    }
    if (hkMode && modeHotkey_ != "Ctrl+Alt+M") Log::Info("Ctrl+Alt+M is taken by another program — modes: {}", modeHotkey_);
    if (!hkToggle || !hkStats || !hkGen || !hkMode) {
        Log::Warn("Hotkeys taken by another program: Ctrl+Alt+F {}, Ctrl+Alt+O {}, Ctrl+Alt+G {}, mode switch {}",
                  hkToggle ? "ok" : "taken", hkStats ? "ok" : "taken", hkGen ? "ok" : "taken",
                  hkMode ? "ok" : "taken");
        if (!selfTest_)
            Notify(L"ElmujaFGen", L"Could not register some hotkeys (already used by another program). "
                                  L"Use the tray menu instead.");
    }

    SetTimer(hwnd_, kTimerTrack, 250, nullptr);

    if (selfTest_) {
        BeginSelfTest();
    } else {
        if (cmd.testScene) testScene_.Start(cmd.testFps, 1280, 720, cmd.testGpuLoad);
        Notify(L"ElmujaFGen is running", L"Switch to the game window and press Ctrl+Alt+F. Right-click the tray icon for the menu.");
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopSession(nullptr);
    testScene_.Stop();
    StopSceneProcess();
    UnregisterHotKey(hwnd_, kHotkeyToggle);
    UnregisterHotKey(hwnd_, kHotkeyStats);
    UnregisterHotKey(hwnd_, kHotkeyGen);
    UnregisterHotKey(hwnd_, kHotkeyMode);
    RemoveTrayIcon();
    Log::Info("==== ElmujaFGen exited (code {}) ====", exitCode_);
    Log::Shutdown();
    return exitCode_;
}

LRESULT CALLBACK App::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app && app->hwnd_ == hwnd) return app->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_HOTKEY:
            if (wp == kHotkeyToggle) {
                ToggleOnForegroundWindow();
            } else if (wp == kHotkeyStats) {
                settings_.showStats = !settings_.showStats;
                SaveSettings();
                if (session_) session_->SetShowStats(settings_.showStats);
            } else if (wp == kHotkeyGen) {
                ToggleGeneration();
            } else if (wp == kHotkeyMode) {
                // x2 → x3 → Auto → x2
                SetGenerationMode(settings_.genMode == kGenX2 ? kGenX3 : settings_.genMode == kGenX3 ? kGenAuto : kGenX2);
            }
            return 0;

        case WM_TIMER:
            if (wp == kTimerTrack) {
                TrackTarget();
            } else if (wp == kTimerSelfTestStart) {
                KillTimer(hwnd_, kTimerSelfTestStart);
                if (!StartSession(sceneHwnd_)) {
                    exitCode_ = 2;
                    DestroyWindow(hwnd_);
                    return 0;
                }
                SetTimer(hwnd_, kTimerSelfTestEnd, UINT(cmd_.selfTestSeconds) * 1000, nullptr);
            } else if (wp == kTimerSelfTestEnd) {
                KillTimer(hwnd_, kTimerSelfTestEnd);
                FinishSelfTest();
            }
            return 0;

        case kTrayMessage:
            if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP) ShowTrayMenu();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_ != 0) {
        AddTrayIcon();  // проводник перезапустился — значок надо добавить заново
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Сессия захвата
// ---------------------------------------------------------------------------
void App::ToggleOnForegroundWindow() {
    if (session_) {
        StopSession(nullptr);
        return;
    }
    StartSession(GetForegroundWindow());
}

bool App::StartSession(HWND hwnd) {
    TargetInfo t;
    std::wstring whyNot;
    if (!QueryTarget(hwnd, t, &whyNot)) {
        Log::Warn("Window cannot be captured: {}", ToUtf8(whyNot));
        Notify(L"Can't capture this window", whyNot);
        return false;
    }

    SessionConfig cfg;
    cfg.target = t;
    cfg.capture = settings_.capture;
    cfg.clickThrough = settings_.clickThrough;
    cfg.showStats = settings_.showStats;
    cfg.csvLog = settings_.csvLog;
    cfg.logDir = logDir_;
    cfg.selfTest = selfTest_;
    cfg.diagNoExclude = cmd_.diagNoExclude;
    cfg.gpuPriority = settings_.gpuPriority;
    cfg.diagGpu = cmd_.diagGpu;
    cfg.genMode = settings_.EffectiveMode();
    cfg.vrr = settings_.vrr;
    cfg.lowLatency = settings_.lowLatency;
    cfg.autoDepth = cmd_.autoDepth;
    cfg.modeHotkey = modeHotkey_;
    cfg.diagDump = cmd_.diagDump;
    cfg.useBlend = cmd_.useBlend;

    Log::Info("Start: {} \"{}\", {}x{} at ({}, {}), capture {}", ToUtf8(t.exeName), ToUtf8(t.title), t.Width(),
              t.Height(), t.captureRect.left, t.captureRect.top, CaptureMethodName(cfg.capture));

    auto session = std::make_unique<Session>();
    std::string error;
    if (!session->Start(cfg, &error)) {
        Notify(L"ElmujaFGen: failed to start", FromUtf8(error));
        return false;
    }
    session_ = std::move(session);
    target_ = t;
    UpdateTrayTip();
    return true;
}

void App::StopSession(const wchar_t* reason) {
    if (!session_) return;
    session_.reset();  // деструктор останавливает и дожидается рендер-потока
    if (reason) {
        Log::Info("Session stopped: {}", ToUtf8(reason));
        Notify(L"ElmujaFGen stopped", reason);
    }
    UpdateTrayTip();
}

void App::RestartSession() {
    if (!session_) return;
    const HWND hwnd = target_.hwnd;
    StopSession(nullptr);
    StartSession(hwnd);
}

// Вызывается 4 раза в секунду: жива ли игра, не сменился ли размер, в фокусе ли она
void App::TrackTarget() {
    if (!session_) return;
    if (!session_->IsRunning()) {
        StopSession(L"The session stopped because of an error (see logs/elmujafgen.log).");
        return;
    }
    if (!IsWindow(target_.hwnd)) {
        StopSession(L"The game window was closed.");
        return;
    }

    const bool minimized = IsIconic(target_.hwnd) != FALSE;
    if (!minimized) {
        TargetInfo now;
        if (QueryTarget(target_.hwnd, now) && !now.SameGeometry(target_)) {
            Log::Info("Game window moved or resized — restarting capture");
            RestartSession();
            return;
        }
    }

    // Раз в секунду — загрузка видеокарты: всего, игрой и нами (по счётчикам Windows, без доступа к игре)
    if (++trackTicks_ % 4 == 0) {
        DWORD gamePid = 0;
        GetWindowThreadProcessId(target_.hwnd, &gamePid);
        GpuLoadMonitor::Sample load;
        if (gpuLoad_.Measure(gamePid, GetCurrentProcessId(), session_->AdapterLuid(), &load))
            session_->SetGpuLoad(load.total, load.game, load.ours, load.gameOnOtherGpu);
    }

    // Оверлей показываем, только когда игра на переднем плане (иначе он закрыл бы другие окна)
    const HWND fg = GetForegroundWindow();
    const bool focused = fg && GetAncestor(fg, GA_ROOTOWNER) == GetAncestor(target_.hwnd, GA_ROOTOWNER);
    session_->SetVisible(!minimized && (focused || selfTest_));
}

// ---------------------------------------------------------------------------
// Трей
// ---------------------------------------------------------------------------
void App::AddTrayIcon() {
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = kTrayMessage;
    nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid_.szTip, L"ElmujaFGen — press Ctrl+Alt+F in the game window");
    Shell_NotifyIconW(NIM_ADD, &nid_);
    UpdateTrayTip();
}

void App::RemoveTrayIcon() {
    Shell_NotifyIconW(NIM_DELETE, &nid_);
}

void App::UpdateTrayTip() {
    std::wstring tip = session_ ? L"ElmujaFGen: " + target_.exeName + L" (" + FromUtf8(CaptureMethodName(settings_.capture)) + L")"
                                : L"ElmujaFGen — press Ctrl+Alt+F in the game window";
    nid_.uFlags = NIF_TIP;
    wcsncpy_s(nid_.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void App::Notify(const std::wstring& title, const std::wstring& text) {
    if (selfTest_) return;  // в самопроверке всплывающие уведомления не нужны
    nid_.uFlags = NIF_INFO;
    wcsncpy_s(nid_.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid_.szInfo, text.c_str(), _TRUNCATE);
    nid_.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void App::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    auto check = [](bool on) { return UINT(on ? MF_CHECKED : MF_UNCHECKED); };

    const std::wstring status = session_ ? L"Running: " + target_.exeName : L"Inactive — press Ctrl+Alt+F in the game window";
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, status.c_str());
    if (session_) AppendMenuW(menu, MF_STRING, kMenuStop, L"Stop\tCtrl+Alt+F");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, kMenuDda, L"Capture: Desktop Duplication (no border)");
    AppendMenuW(menu, MF_STRING, kMenuWgc, L"Capture: Windows Graphics Capture");
    CheckMenuRadioItem(menu, kMenuDda, kMenuWgc, settings_.capture == CaptureMethod::DDA ? kMenuDda : kMenuWgc,
                       MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | check(settings_.clickThrough), kMenuClickThrough, L"Click-through overlay");
    AppendMenuW(menu, MF_STRING | check(settings_.showStats), kMenuStats, L"Show stats\tCtrl+Alt+O");
    AppendMenuW(menu, MF_STRING | check(settings_.csvLog), kMenuCsv, L"Write per-frame CSV log");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | check(settings_.generation), kMenuGen, L"Frame generation\tCtrl+Alt+G");
    const std::wstring nextMode = L"Generation mode (next: " + FromUtf8(modeHotkey_) + L")";
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, nextMode.c_str());
    AppendMenuW(menu, MF_STRING, kMenuModeX2, L"x2: one generated frame per game frame (lowest latency)");
    AppendMenuW(menu, MF_STRING, kMenuModeX3, L"x3: two generated frames per game frame");
    AppendMenuW(menu, MF_STRING, kMenuModeAuto, L"Auto: a frame on every monitor refresh (smoothest)");
    CheckMenuRadioItem(menu, kMenuModeX2, kMenuModeAuto,
                       settings_.genMode == kGenX3 ? kMenuModeX3 : settings_.genMode == kGenAuto ? kMenuModeAuto : kMenuModeX2,
                       MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING, kMenuPrioRealtime, L"GPU priority: Realtime (lowest latency of ElmujaFGen)");
    AppendMenuW(menu, MF_STRING, kMenuPrioHigh, L"GPU priority: High");
    AppendMenuW(menu, MF_STRING, kMenuPrioNormal, L"GPU priority: Normal (least impact on the game's FPS)");
    CheckMenuRadioItem(menu, kMenuPrioRealtime, kMenuPrioNormal,
                       settings_.gpuPriority == 0 ? kMenuPrioNormal : settings_.gpuPriority == 1 ? kMenuPrioHigh
                                                                                                : kMenuPrioRealtime,
                       MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING | check(settings_.lowLatency), kMenuLowLatency,
                L"Low latency: show the game frame at once, extrapolate the rest (experimental)");
    AppendMenuW(menu, MF_STRING | check(settings_.vrr), kMenuVrr,
                L"VRR / G-Sync / FreeSync: show x2/x3 frames at exact times");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, kMenuTestScene,
                testScene_.IsRunning() ? L"Close test scene" : L"Open test scene (37.5 FPS)");
    AppendMenuW(menu, MF_STRING, kMenuOpenLogs, L"Open logs folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);  // без этого меню не закрывается кликом мимо
    const UINT id = UINT(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_,
                                        nullptr));
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (id) HandleMenuCommand(id);
}

void App::HandleMenuCommand(UINT id) {
    switch (id) {
        case kMenuStop:
            StopSession(nullptr);
            break;
        case kMenuDda:
        case kMenuWgc:
            settings_.capture = id == kMenuWgc ? CaptureMethod::WGC : CaptureMethod::DDA;
            SaveSettings();
            RestartSession();
            break;
        case kMenuClickThrough:
            settings_.clickThrough = !settings_.clickThrough;
            SaveSettings();
            RestartSession();
            break;
        case kMenuStats:
            settings_.showStats = !settings_.showStats;
            SaveSettings();
            if (session_) session_->SetShowStats(settings_.showStats);
            break;
        case kMenuCsv:
            settings_.csvLog = !settings_.csvLog;
            SaveSettings();
            RestartSession();
            break;
        case kMenuGen:
            ToggleGeneration();
            break;
        case kMenuModeX2:
            SetGenerationMode(kGenX2);
            break;
        case kMenuModeX3:
            SetGenerationMode(kGenX3);
            break;
        case kMenuModeAuto:
            SetGenerationMode(kGenAuto);
            break;
        case kMenuPrioRealtime:
        case kMenuPrioHigh:
        case kMenuPrioNormal:
            settings_.gpuPriority = id == kMenuPrioNormal ? 0 : id == kMenuPrioHigh ? 1 : 2;
            SaveSettings();
            if (session_)
                session_->SetGpuPriority(settings_.gpuPriority);
            else
                Log::Info("GPU priority set to {} (applies when capture starts)", GpuPriorityName(settings_.gpuPriority));
            break;
        case kMenuLowLatency:
            settings_.lowLatency = !settings_.lowLatency;
            SaveSettings();
            if (session_) session_->SetLowLatency(settings_.lowLatency);
            Log::Info("Low latency (extrapolation): {}", settings_.lowLatency ? "on" : "off");
            break;
        case kMenuVrr:
            settings_.vrr = !settings_.vrr;
            SaveSettings();
            if (session_) session_->SetVrr(settings_.vrr);
            Log::Info("VRR: {}", settings_.vrr ? "on" : "off");
            break;
        case kMenuTestScene:
            if (testScene_.IsRunning())
                testScene_.Stop();
            else
                testScene_.Start(cmd_.testFps, 1280, 720, cmd_.testGpuLoad);
            break;
        case kMenuOpenLogs:
            ShellExecuteW(nullptr, L"open", logDir_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kMenuExit:
            DestroyWindow(hwnd_);
            break;
    }
}

// Генерация вкл/выкл и смена режима — на лету, без перезапуска сессии
void App::ToggleGeneration() {
    settings_.generation = !settings_.generation;
    ApplyGeneration();
}

void App::SetGenerationMode(int mode) {
    settings_.genMode = mode;
    settings_.generation = true;
    ApplyGeneration();
}

void App::ApplyGeneration() {
    SaveSettings();
    if (session_) session_->SetGenMode(settings_.EffectiveMode());
    Log::Info("Frame generation: {}", settings_.generation ? GenModeName(settings_.genMode) : "off (1:1)");
}

void App::SaveSettings() {
    if (selfTest_) return;  // самопроверка не трогает настройки пользователя
    if (!settings_.Save(settingsFile_)) Log::Warn("Failed to save settings.json");
}

// ---------------------------------------------------------------------------
// Самопроверка (--selftest N): тестовая сцена → захват → итог в лог
// ---------------------------------------------------------------------------
void App::BeginSelfTest() {
    Log::Info("Self-test: {} s, capture {}", cmd_.selfTestSeconds, CaptureMethodName(settings_.capture));
    // Захват работает, только когда экран включён: если монитор уснул, DWM ничего не рисует.
    // Просим систему включить экран и не гасить его, пока идёт проверка.
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    if (!StartSceneProcess()) {
        exitCode_ = 2;
        DestroyWindow(hwnd_);
        return;
    }
    // Сцена «поверх всех»: иначе клик в любое другое окно перекроет её, и захват (он видит экран,
    // а не окно) получит чужую картинку. Оверлей всё равно окажется выше — он тоже TOPMOST
    // и создаётся позже.
    SetWindowPos(sceneHwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetTimer(hwnd_, kTimerSelfTestStart, 2000, nullptr);  // даём экрану проснуться, а сцене — показать кадры
}

void App::FinishSelfTest() {
    const StatsSnapshot s = session_ ? session_->GetStats() : StatsSnapshot{};
    const int mirror = session_ ? session_->MirrorCheckResult() : -1;
    const double expectedFps = cmd_.testFps;

    Log::Info("SELF-TEST RESULT: capture {} | game {:.1f} FPS (scene {:.1f}) | output {:.1f} FPS (monitor {:.2f} Hz)",
              s.capture, s.captureFps, expectedFps, s.outputFps, s.refreshHz);
    Log::Info("SELF-TEST RESULT: added latency {:.1f} ms = capture {:.1f} + wait {:.1f} + to screen {:.1f} ({})",
              s.addedLatencyMs, s.latCaptureMs, s.latWaitMs, s.latDisplayMs,
              s.displayMeasured ? "measured via DXGI" : "estimated");
    Log::Info("SELF-TEST RESULT: click-through: {} | overlay in own capture (mirror): {} | empty updates: {}",
              s.clickThrough ? "yes" : "no", mirror == 1 ? "YES — ERROR" : mirror == 0 ? "no" : "not checked",
              s.skippedUpdates);
    const bool autoMode = s.genMode == kGenAuto;
    const std::string genName = (s.genMode < kGenX2 ? std::string("off")
                                 : autoMode         ? "auto (" + s.method + ")"
                                                    : std::format("x{} ({})", s.genFactor, s.method)) +
                                (s.genMode >= kGenX2 && s.lowLatency ? ", low latency" : "");
    Log::Info("SELF-TEST RESULT: generation {} | generated {:.1f}/s | duplicates dropped {:.1f}/s | "
              "GPU per generated frame {:.3f} ms, all frames {:.3f} ms, panel {:.3f} ms | scene cuts {}{}",
              genName, s.generatedFps, s.duplicatesPerSec, s.gpuGenMs, s.gpuFrameMs, s.gpuUiMs, s.sceneCuts,
              s.genNote.empty() ? "" : " | " + s.genNote);
    Log::Info("SELF-TEST RESULT: pacing {:.2f} ms off the game's motion ({} pairs of shown frames){}{}", s.pacingErrMs,
              s.pacingSamples,
              autoMode ? std::format(" | auto: shown {:.1f} ms behind the newest frame, waited for the game {:.1f}/s",
                                     s.autoDelayMs, s.autoHoldsPerSec)
                       : std::string(),
              !s.vrrRequested ? ""
              : !s.vrrOn      ? " | VRR: tearing not allowed by the driver"
              : autoMode      ? " | VRR: not used in Auto"
              : s.vrrState == 1 ? " | VRR: active"
              : s.vrrState == 0 ? " | VRR: not active (fixed refresh)"
                                : " | VRR: could not tell");

    if (s.gpuTotalPct >= 0)
        Log::Info("SELF-TEST RESULT: GPU load {:.0f}% (test scene {:.0f}%, ElmujaFGen {:.0f}%)", s.gpuTotalPct,
                  s.gpuGamePct, s.gpuOursPct);

    // Критерии: захват успевает за сценой; вывод — сколько ждём в этом режиме; добавленная задержка
    // не больше ожидаемой для режима + ~1 период монитора (меньше схема с захватом экрана не даёт;
    // 2 периода — признак того, что кадры снова простаивают до следующего vblank); нет «зеркала»
    const double periodMs = s.refreshHz > 0 ? 1000.0 / s.refreshHz : 16.7;
    // С нагрузкой на GPU сцена сама может не успевать за заданным FPS — тогда этот пункт не проверяем
    const bool captureOk = cmd_.testGpuLoad > 0 ? s.captureFps > 5.0 : s.captureFps > expectedFps * 0.8;
    const double intervalMs = s.captureFps > 0 ? 1000.0 / s.captureFps : 0.0;
    // x2/x3: сколько кадров на кадр игры помещается (как в Session: N − 0.2 периода, с запасом 5%)
    int factor = s.genMode == kGenX3 ? 3 : s.genMode == kGenX2 ? 2 : 1;
    while (factor >= 2 && intervalMs < (factor - 0.2) * periodMs * 1.05) --factor;
    bool outputOk = false;
    double latencyLimit = periodMs * 1.5;
    bool pacingOk = true;
    if (autoMode) {
        // Auto: кадр на каждое обновление монитора, задержка — около интервала игры, ход ровный
        outputOk = s.outputFps > s.refreshHz * 0.9 && s.generatedFps > s.captureFps * 0.5;
        // С кадром в очереди (видеокарта занята) — на период больше
        latencyLimit = periodMs * (s.autoDepth > 1 ? 3.5 : 2.5) + intervalMs * (s.lowLatency ? 0.5 : 1.0) + 3.0;
        pacingOk = s.pacingSamples < 20 || s.pacingErrMs < 2.0;
    } else if (factor >= 2) {
        // x2/x3: на каждый кадр игры — N − 1 промежуточных; кадр игры придержан на (N − 1)/N интервала
        outputOk = s.outputFps > s.captureFps * factor * 0.9 && s.generatedFps > s.captureFps * (factor - 1) * 0.8;
        // С низкой задержкой кадр игры не придерживается — как в режиме 1:1
        if (!s.lowLatency) latencyLimit += intervalMs * (factor - 1) / factor;
    } else {
        outputOk = s.outputFps > s.captureFps * 0.9;
    }
    const bool ok = captureOk && outputOk && pacingOk && s.addedLatencyMs < latencyLimit && mirror != 1;
    exitCode_ = ok ? 0 : 1;
    Log::Info("SELF-TEST RESULT: {}", ok ? "OK" : "PROBLEMS FOUND");

    StopSession(nullptr);
    StopSceneProcess();
    SetThreadExecutionState(ES_CONTINUOUS);  // экран снова может гаснуть по таймауту
    DestroyWindow(hwnd_);
}

// Запустить тестовую сцену отдельным процессом (тот же exe с --scene-only) и дождаться её окна
bool App::StartSceneProcess() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmdLine =
        std::format(L"\"{}\" --scene-only --test-fps {} --test-gpu-load {}", exe, cmd_.testFps, cmd_.testGpuLoad);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        Log::Error("Self-test: failed to start the test scene process: {}", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    sceneProcess_ = pi.hProcess;

    // Ищем окно сцены именно этого процесса (до 5 секунд)
    for (int i = 0; i < 100 && !sceneHwnd_; ++i) {
        for (HWND w = FindWindowW(kTestSceneClass, nullptr); w; w = FindWindowExW(nullptr, w, kTestSceneClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid == pi.dwProcessId) {
                sceneHwnd_ = w;
                break;
            }
        }
        if (!sceneHwnd_) Sleep(50);
    }
    if (!sceneHwnd_) {
        Log::Error("Self-test: the test scene window did not appear");
        StopSceneProcess();
        return false;
    }
    Log::Info("Self-test: test scene runs as a separate process (pid {}), {:.1f} FPS, GPU load {}",
              pi.dwProcessId, cmd_.testFps, cmd_.testGpuLoad);
    return true;
}

void App::StopSceneProcess() {
    if (!sceneProcess_) return;
    if (sceneHwnd_ && IsWindow(sceneHwnd_)) PostMessageW(sceneHwnd_, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(sceneProcess_, 3000) != WAIT_OBJECT_0) TerminateProcess(sceneProcess_, 1);
    CloseHandle(sceneProcess_);
    sceneProcess_ = nullptr;
    sceneHwnd_ = nullptr;
}
