#include "pipeline/Session.h"

#include "capture/DdaCapture.h"
#include "capture/DuplicateFilter.h"
#include "capture/FrameRing.h"
#include "capture/WgcCapture.h"
#include "common/CsvLog.h"
#include "common/Log.h"
#include "render/FrameDump.h"
#include "render/GpuDevice.h"
#include "render/GpuProfiler.h"
#include "render/Interpolator.h"
#include "render/OpticalFlow.h"
#include "render/Overlay.h"

#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>
#include <deque>
#include <format>
#include <memory>
#include <utility>

namespace {

// Если игра не присылает новых кадров (пауза, статичное меню), всё равно обновляем оверлей
// раз в столько мс — чтобы жила панель статистики и вовремя прятался оверлей
constexpr double kIdleRepeatMs = 100.0;

// x2 включается, только если между кадрами игры помещается промежуточный: интервал не короче
// kGenMinPeriods периодов монитора. Игра 50 FPS на 75 Гц дала бы 100 кадров/с — больше, чем монитор
// покажет. Дробная генерация (например, 3 кадра на 2 кадра игры) — на этапе 5.
constexpr double kGenMinPeriods = 1.8;
// …и не длиннее kGenMaxIntervalMs: дольше — это пауза, загрузка или подвисание игры,
// смешивать кадры с такой разницей бессмысленно
constexpr double kGenMaxIntervalMs = 100.0;
// Сглаживание интервала между кадрами игры (экспоненциальное среднее): DWM отдаёт кадры по vblank,
// и у игры 28 FPS на 75 Гц интервалы скачут 26.7 / 40 мс
constexpr double kIntervalSmoothing = 0.3;
// Запас вывода: сколько периодов монитора приходится на один выводимый кадр. Меньше этого (1.1, а не 1.25:
// при игре ровно 30 FPS x2 даёт 1.25 периода на кадр — запас есть, а граница резала кадры через раз) —
// вывод почти на каждом vblank, и лишний кадр в очереди сам уже не рассосётся (см. queueBusy).
constexpr double kMinSlackPeriods = 1.1;
// Пропускать кадр ради очереди — не чаще, чем раз в столько мс. Настоящий затор рассасывается одним
// пропуском; а если Windows просто постоянно показывает кадры на vblank позже (фоновая нагрузка),
// очередь выглядит занятой всегда, и без ограничения пропадало до 38 кадров в секунду.
constexpr double kMinSkipIntervalMs = 500.0;
// В обычной (не самопроверочной) сессии — строка со сводкой в лог раз в столько секунд
constexpr int kLogSummaryEverySec = 10;

enum class PresentKind { Real, Generated, Repeat };

const char* KindName(PresentKind k) {
    switch (k) {
        case PresentKind::Real: return "real";
        case PresentKind::Generated: return "gen";
        default: return "repeat";
    }
}

// Период обновления монитора в мс: точный из DWM, запасной — из настроек дисплея
double QueryRefreshPeriodMs(HMONITOR monitor) {
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof(ti);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) && ti.qpcRefreshPeriod > 0)
        return QpcToMs(int64_t(ti.qpcRefreshPeriod));

    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return 1000.0 / dm.dmDisplayFrequency;
    return 1000.0 / 60.0;
}

// Кадр игры, который рендер-поток держит у себя (слот кольца закреплён до Release)
struct HeldFrame {
    int slot = -1;
    FrameMeta meta;
};

// Один вызов Present, для которого ждём, когда он реально появится на экране
struct PendingPresent {
    UINT presentId = 0;      // номер Present (GetLastPresentCount)
    int64_t presentQpc = 0;  // когда вызвали Present
    PresentKind kind = PresentKind::Real;
    float t = 1.0f;          // для промежуточного кадра — положение между кадрами игры
    FrameMeta frame;         // новейший кадр игры, участвовавший в выводе
    bool newFrame = false;   // настоящий кадр игры показан впервые (по ним считаем задержку)
    int64_t displayQpc = 0;  // когда появился на экране (из статистики DXGI), 0 — пока неизвестно
    int64_t gpuDoneQpc = 0;  // когда видеокарта закончила нашу работу над кадром (только с --diag-gpu)
};

// Накопитель за одну секунду — из него раз в секунду получаются цифры для оверлея
struct StatsWindow {
    int64_t start = 0;
    uint64_t publishedAtStart = 0;
    uint64_t duplicatesAtStart = 0;
    int presents = 0;
    int generated = 0;   // промежуточных кадров
    int superseded = 0;  // настоящих кадров, которые не успели показать (следующий пришёл раньше)
    int skippedGen = 0;  // промежуточных, пропущенных, чтобы не копилась очередь вывода
    int dropped = 0;     // настоящих кадров, не выведенных по той же причине (режим 1:1, игра ≥ 60 FPS)
    double sumCapture = 0, sumWait = 0, sumDisplay = 0;
    int latSamples = 0;
    int measuredSamples = 0;
    double sumGpuFrame = 0, sumGpuUi = 0;  // GPU-таймстемпы: наша работа над кадром и панель статистики
    int gpuProfSamples = 0;
    double sumGpuGen = 0;  // то же только для промежуточных кадров (пирамида + поток + интерполяция)
    int gpuGenSamples = 0;
    // Диагностика: где рендер-поток теряет время
    int waitTimeouts = 0;
    double maxWaitMs = 0, maxPresentMs = 0;
    double sumGpu = 0;  // --diag-gpu: Present → видеокарта закончила нашу работу
    int gpuSamples = 0;
};

// Самопроверка: попал ли пурпурный маркер оверлея (угол 16x16) в захваченный кадр
int CheckMirror(GpuDevice& gpu, ID3D11Texture2D* frame) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = 1;
    d.Height = 1;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(gpu.device->CreateTexture2D(&d, nullptr, &staging))) return -1;

    const D3D11_BOX box{8, 8, 0, 9, 9, 1};
    gpu.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, frame, 0, &box);
    gpu.context->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return -1;
    const auto* bgra = static_cast<const uint8_t*>(mapped.pData);
    const bool magenta = bgra[0] > 200 && bgra[1] < 60 && bgra[2] > 200;
    gpu.context->Unmap(staging.Get(), 0);
    return magenta ? 1 : 0;
}

std::string TimestampForFile() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return std::format("{:04}{:02}{:02}_{:02}{:02}{:02}", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                       st.wSecond);
}

}  // namespace

bool Session::Start(const SessionConfig& cfg, std::string* error) {
    Stop();
    cfg_ = cfg;
    stop_ = false;
    visible_ = true;
    showStats_ = cfg.showStats;
    genMode_ = cfg.genMode;
    mirror_ = -1;

    std::promise<std::string> promise;
    std::future<std::string> result = promise.get_future();
    thread_ = std::thread(&Session::RenderThread, this, std::move(promise));

    const std::string err = result.get();  // ждём, пока рендер-поток всё создаст
    if (!err.empty()) {
        thread_.join();
        if (error) *error = err;
        return false;
    }
    return true;
}

void Session::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

StatsSnapshot Session::GetStats() const {
    std::lock_guard lock(statsMutex_);
    return stats_;
}

void Session::RenderThread(std::promise<std::string> initResult) {
    SetThreadDescription(GetCurrentThread(), L"ElmujaFGen: render");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // нужно для WinRT (WGC) и WIC

    const SessionConfig& cfg = cfg_;
    // Порядок объявления важен: уничтожаются в обратном порядке, захват — первым
    GpuDevice gpu;         // устройство рендера: только этот поток
    GpuDevice captureGpu;  // устройство захвата: только поток захвата (см. GpuDevice.h)
    FrameRing ring;
    DuplicateFilter dedup;  // на устройстве захвата
    Overlay overlay;
    StatsOverlay statsUi;
    Interpolator interp;
    OpticalFlow flow;
    bool flowOk = false;
    GpuProfiler profiler;
    CsvLog csv, gpuCsv;
    std::unique_ptr<ICapture> capture;

    // ---------------- Инициализация ----------------
    const std::string initError = [&]() -> std::string {
        if (!gpu.CreateForMonitor(cfg.target.monitor, false)) return "Failed to create the D3D11 device.";
        // WGC отдаёт кадры из пула потоков — устройству захвата нужна встроенная блокировка
        if (!captureGpu.CreateOnSameAdapter(gpu, true)) return "Failed to create the D3D11 capture device.";
        if (cfg.gpuPriority) RaiseProcessGpuPriority();  // см. GpuDevice.h
        const UINT w = UINT(cfg.target.Width()), h = UINT(cfg.target.Height());
        if (!ring.Init(gpu.device.Get(), captureGpu.device.Get(), w, h, DXGI_FORMAT_B8G8R8A8_UNORM))
            return "Failed to create frame textures.";
        if (!dedup.Init(captureGpu.device.Get(), captureGpu.context.Get(), w, h))
            return "Failed to create the duplicate-frame filter.";
        if (!interp.Init(gpu.device.Get())) return "Failed to create the frame generation shaders.";
        // Оптический поток не обязателен: если не создался — промежуточный кадр будет смешиванием
        flowOk = !cfg.useBlend && flow.Init(gpu.device.Get(), w, h);
        if (!cfg.useBlend && !flowOk) Log::Warn("Optical flow unavailable — falling back to blending");
        profiler.Init(gpu.device.Get(), gpu.context.Get());  // без профайлера тоже работаем

        OverlayOptions oo;
        oo.screenRect = cfg.target.captureRect;
        oo.clickThrough = cfg.clickThrough;
        oo.excludeFromCapture = cfg.capture == CaptureMethod::DDA && !cfg.diagNoExclude;  // WGC и так не видит оверлей
        if (!overlay.Create(gpu, oo)) return "Failed to create the overlay window.";

        if (!statsUi.Init(gpu.device.Get(), gpu.context.Get())) Log::Warn("On-screen stats are unavailable");

        if (cfg.capture == CaptureMethod::WGC)
            capture = std::make_unique<WgcCapture>();
        else
            capture = std::make_unique<DdaCapture>();
        if (!capture->Start(captureGpu, cfg.target, ring, dedup))
            return std::format("Failed to start {} capture.", capture->Name());

        if (cfg.csvLog) {
            const std::string stamp = TimestampForFile();
            const auto file = cfg.logDir / std::format("capture_{}.csv", stamp);
            if (csv.Open(file, "present_id,present_ms,kind,t,frame_id,new_frame,capture_ms,arrival_ms,display_ms,"
                               "added_latency_ms,gpu_done_ms"))
                Log::Info("CSV log: {}", ToUtf8(file.wstring()));
            else
                Log::Warn("Failed to open CSV log {}", ToUtf8(file.wstring()));
            // Бенчмарк: время GPU по стадиям для каждого выведенного кадра
            gpuCsv.Open(cfg.logDir / std::format("gpu_{}.csv", stamp), "present_id,kind,pyramid_ms,flow_ms,frame_ms,ui_ms,total_ms");
        }
        return {};
    }();

    if (!initError.empty()) {
        capture.reset();
        if (SUCCEEDED(coHr)) CoUninitialize();
        initResult.set_value(initError + " See logs/elmujafgen.log for details.");
        return;
    }

    const double periodMs = QueryRefreshPeriodMs(cfg.target.monitor);
    const int64_t periodQpc = MsToQpc(periodMs);
    const int64_t sessionStart = QpcNow();

    {
        std::lock_guard lock(statsMutex_);
        stats_ = {};
        stats_.target = ToUtf8(cfg.target.exeName);
        stats_.capture = capture->Name();
        stats_.width = overlay.Width();
        stats_.height = overlay.Height();
        stats_.refreshHz = 1000.0 / periodMs;
        stats_.clickThrough = overlay.ClickThroughActive();
        stats_.method = flowOk ? "optical flow" : "blend";
    }
    Log::Info("Session started: monitor {:.2f} Hz ({:.3f} ms), generation {}, generated frame: {}", 1000.0 / periodMs,
              periodMs, cfg.genMode >= 2 ? "x2" : "off", flowOk ? "optical flow" : "blend");
    running_ = true;
    initResult.set_value({});  // успех — главный поток может продолжать

    // ---------------- Цикл вывода ----------------
    HeldFrame prev, cur;     // два последних кадра игры: промежуточный кадр строится между ними
    bool curShown = false;   // cur уже показан как настоящий кадр
    int64_t realDueQpc = 0;  // когда показать cur после промежуточного кадра; 0 — не запланирован
    double intervalMs = 0;   // сглаженный интервал между кадрами игры (0 — неизвестен: пауза или начало)
    std::string genNote;     // почему генерация сейчас не работает (для панели)
    std::deque<PendingPresent> pending;
    StatsWindow win;
    win.start = sessionStart;
    bool shown = false;
    bool warnedTimestamps = false;
    bool warnedFrameStats = false;
    bool dumped = false;
    // Пирамиды яркости (их две у OpticalFlow): номер кадра игры в каждой; ~0 — пусто
    uint64_t pyrFrame[2] = {~0ull, ~0ull};
    UINT displayedCount = 0;    // номер последнего Present, который уже на экране (по статистике DXGI)
    bool displayedKnown = false;
    int64_t lastSkipQpc = 0;  // когда последний раз пропускали кадр ради очереди

    // Высокоточный таймер: показать настоящий кадр через половину интервала (обычный таймаут
    // ожидания в Windows шагает по 15.6 мс — слишком грубо)
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

    // Диагностика --diag-gpu: GPU-фенс после нашей работы над кадром показывает, когда видеокарта
    // её реально выполнила. Если долго — наша работа стоит в очереди GPU за кадром игры.
    ComPtr<ID3D11Fence> gpuFence;
    ComPtr<ID3D11DeviceContext4> ctx4;
    HANDLE gpuFenceEvent = nullptr;
    UINT64 gpuFenceValue = 0;
    if (cfg.diagGpu) {
        ComPtr<ID3D11Device5> dev5;
        if (SUCCEEDED(gpu.device.As(&dev5)) && SUCCEEDED(gpu.context.As(&ctx4)) &&
            SUCCEEDED(dev5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpuFence))))
            gpuFenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Log::Info("GPU diagnostics: {}", gpuFenceEvent ? "on" : "unavailable (no ID3D11Fence)");
    }

    // Завершить учёт одного Present: задержка в статистику и строка в CSV
    auto finishPresent = [&](const PendingPresent& pp) {
        const bool measured = pp.displayQpc != 0;
        // Если DXGI не сказал, когда кадр показан, считаем, что на следующем vblank
        const int64_t displayQpc = measured ? pp.displayQpc : pp.presentQpc + periodQpc;

        if (pp.gpuDoneQpc) {
            win.sumGpu += QpcToMs(pp.gpuDoneQpc - pp.presentQpc);
            ++win.gpuSamples;
        }
        // Задержку считаем по настоящим кадрам игры: на сколько позже, чем без ElmujaFGen,
        // кадр появился на экране. При x2 сюда входит и половина интервала, на которую мы
        // придерживаем кадр ради промежуточного.
        if (pp.newFrame && pp.frame.captureQpc > 0) {
            const double cap = QpcToMs(pp.frame.arrivalQpc - pp.frame.captureQpc);
            const double wait = QpcToMs(pp.presentQpc - pp.frame.arrivalQpc);
            const double disp = QpcToMs(displayQpc - pp.presentQpc);
            // У WGC метка может быть чуть в будущем (момент vblank, на котором DWM покажет кадр) —
            // это нормально; бессмысленными считаем только совсем дикие значения
            if (cap < -100.0 || cap > 1000.0) {
                if (!warnedTimestamps)
                    Log::Warn("Odd frame timestamp (capture → thread {:.1f} ms) — not counted in latency", cap);
                warnedTimestamps = true;
            } else {
                win.sumCapture += cap;
                win.sumWait += wait;
                win.sumDisplay += disp;
                ++win.latSamples;
                if (measured) ++win.measuredSamples;
            }
        }

        if (csv.IsOpen()) {
            auto rel = [&](int64_t qpc) { return QpcToMs(qpc - sessionStart); };
            csv.WriteLine(std::format(
                "{},{:.3f},{},{:.3f},{},{},{:.3f},{:.3f},{},{},{}", pp.presentId, rel(pp.presentQpc),
                KindName(pp.kind), pp.t, pp.frame.frameId, pp.newFrame ? 1 : 0,
                pp.frame.captureQpc ? rel(pp.frame.captureQpc) : 0.0,
                pp.frame.arrivalQpc ? rel(pp.frame.arrivalQpc) : 0.0,
                measured ? std::format("{:.3f}", rel(pp.displayQpc)) : std::string(),
                pp.newFrame && pp.frame.captureQpc ? std::format("{:.3f}", QpcToMs(displayQpc - pp.frame.captureQpc))
                                                   : std::string(),
                pp.gpuDoneQpc ? std::format("{:.3f}", rel(pp.gpuDoneQpc)) : std::string()));
        }
    };

    // Готовые GPU-таймстемпы (приходят на несколько кадров позже) — в CSV и в статистику
    auto pollProfiler = [&] {
        GpuProfiler::Result r;
        while (profiler.Poll(&r)) {
            const auto kind = PresentKind(r.tag & 3);
            const uint64_t presentId = r.tag >> 2;
            // Стадии: 0 — пирамида, 1 — поток, 2 — сам кадр (интерполяция, смешивание или копия), 3 — панель
            const float ours = r.ms[0] + r.ms[1] + r.ms[2];
            win.sumGpuFrame += ours;
            win.sumGpuUi += r.ms[3];
            ++win.gpuProfSamples;
            if (kind == PresentKind::Generated) {
                win.sumGpuGen += ours;
                ++win.gpuGenSamples;
            }
            if (gpuCsv.IsOpen())
                gpuCsv.WriteLine(std::format("{},{},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f}", presentId, KindName(kind),
                                             r.ms[0], r.ms[1], r.ms[2], r.ms[3], r.totalMs));
        }
    };

    // Счётчики с начала сессии (для сводки в логе)
    struct {
        int skippedGen = 0, dropped = 0;
    } totals;
    int publishCount = 0;

    // Раз в секунду: усреднить накопленное и обновить цифры на экране
    auto publishStatsIfDue = [&] {
        const int64_t now = QpcNow();
        const double elapsedMs = QpcToMs(now - win.start);
        if (elapsedMs < 1000.0) return;

        const uint64_t published = ring.PublishedCount();
        const uint64_t duplicates = dedup.Duplicates();
        StatsSnapshot s = GetStats();
        s.captureFps = double(published - win.publishedAtStart) * 1000.0 / elapsedMs;
        s.outputFps = win.presents * 1000.0 / elapsedMs;
        s.generatedFps = win.generated * 1000.0 / elapsedMs;
        s.duplicatesPerSec = double(duplicates - win.duplicatesAtStart) * 1000.0 / elapsedMs;
        s.dedupOn = dedup.Enabled();
        s.genMode = genMode_.load();
        s.genNote = genNote;
        s.latCaptureMs = s.latWaitMs = s.latDisplayMs = s.addedLatencyMs = 0;
        if (win.latSamples > 0) {
            s.latCaptureMs = win.sumCapture / win.latSamples;
            s.latWaitMs = win.sumWait / win.latSamples;
            s.latDisplayMs = win.sumDisplay / win.latSamples;
            s.addedLatencyMs = s.latCaptureMs + s.latWaitMs + s.latDisplayMs;
            s.displayMeasured = win.measuredSamples * 2 >= win.latSamples;
        }
        if (win.gpuProfSamples > 0) {
            s.gpuFrameMs = win.sumGpuFrame / win.gpuProfSamples;
            s.gpuUiMs = win.sumGpuUi / win.gpuProfSamples;
        }
        if (win.gpuGenSamples > 0) s.gpuGenMs = win.sumGpuGen / win.gpuGenSamples;
        if (flowOk) s.sceneCuts = flow.PollSceneCuts(gpu.context.Get());  // значение запаздывает на секунду
        s.skippedUpdates = capture->SkippedUpdates();
        {
            std::lock_guard lock(statsMutex_);
            stats_ = s;
        }
        if (cfg.selfTest)
            Log::Info("diag: game {:.1f} FPS, output {:.1f} FPS (generated {:.1f}, skipped {}, "
                      "real dropped {}, real superseded {}), duplicates dropped {:.1f}/s, max wait {:.1f} ms, "
                      "GPU per generated frame {:.3f} ms",
                      s.captureFps, s.outputFps, s.generatedFps, win.skippedGen, win.dropped, win.superseded,
                      s.duplicatesPerSec, win.maxWaitMs, s.gpuGenMs);
        // В обычной сессии — короткая сводка раз в kLogSummaryEverySec секунд: по логу видно,
        // как шла игра, без разбора CSV
        totals.skippedGen += win.skippedGen;
        totals.dropped += win.dropped;
        if (!cfg.selfTest && ++publishCount % kLogSummaryEverySec == 0)
            Log::Info("summary: game {:.1f} FPS, output {:.1f} FPS, generated {:.1f}/s, latency {:.1f} ms "
                      "(wait {:.1f} + to screen {:.1f}), GPU per generated frame {:.2f} ms, duplicates {:.1f}/s | since start: "
                      "generated skipped {}, real dropped {}, scene cuts {}{}",
                      s.captureFps, s.outputFps, s.generatedFps, s.addedLatencyMs, s.latWaitMs, s.latDisplayMs,
                      s.gpuGenMs, s.duplicatesPerSec, totals.skippedGen, totals.dropped, s.sceneCuts,
                      s.genNote.empty() ? "" : " | " + s.genNote);
        if (win.gpuSamples > 0)
            Log::Info("GPU diag: our work finished {:.1f} ms after Present (average), "
                      "to screen {:.1f} ms", win.sumGpu / win.gpuSamples, s.latDisplayMs);
        win = StatsWindow{};
        win.start = now;
        win.publishedAtStart = published;
        win.duplicatesAtStart = duplicates;
        overlay.KeepOnTop();
    };

    // Статистика DXGI говорит, на каком vblank показан последний показанный Present.
    // Present идут не на каждый vblank, а по приходу кадров игры, поэтому точное время
    // знаем только для того Present, о котором сообщил DXGI. Более ранние, которые не успели
    // поймать, закрываем с оценкой «показан через один период» (finishPresent).
    auto pollFrameStats = [&] {
        DXGI_FRAME_STATISTICS fs{};
        const HRESULT fsHr = overlay.SwapChain()->GetFrameStatistics(&fs);
        if (FAILED(fsHr)) {
            if (!warnedFrameStats)
                Log::Info("GetFrameStatistics unavailable ({}) — time to screen will be estimated", HrToString(fsHr));
            warnedFrameStats = true;
        } else if (fs.PresentCount > 0) {
            displayedCount = fs.PresentCount;
            displayedKnown = true;
            const int64_t shownQpc = fs.SyncQPCTime.QuadPart -
                                     (int64_t(fs.SyncRefreshCount) - int64_t(fs.PresentRefreshCount)) * periodQpc;
            for (PendingPresent& p : pending)
                if (p.presentId == fs.PresentCount && p.displayQpc == 0) p.displayQpc = shownQpc;
        }
        const UINT shownCount = SUCCEEDED(fsHr) ? fs.PresentCount : 0;
        while (!pending.empty() && (pending.front().displayQpc != 0 || pending.front().presentId < shownCount ||
                                    pending.size() > 16)) {
            finishPresent(pending.front());
            pending.pop_front();
        }
    };

    // Пирамида яркости для кадра f (если ещё не построена). Возвращает её номер или −1.
    // Пирамида строится один раз на кадр игры: для пары (prev, cur) новой нужна только пирамида cur.
    auto ensurePyramid = [&](const HeldFrame& f) -> int {
        if (f.slot < 0) return -1;
        for (int i = 0; i < 2; ++i)
            if (pyrFrame[i] == f.meta.frameId) return i;
        // Занимаем слот, где не лежит второй кадр пары
        const uint64_t keep = f.meta.frameId == cur.meta.frameId ? prev.meta.frameId : cur.meta.frameId;
        const int slot = pyrFrame[0] == keep ? 1 : 0;
        if (!ring.BeginRead(f.slot)) return -1;
        flow.BuildPyramid(gpu.context.Get(), ring.Srv(f.slot), slot);
        ring.EndRead(f.slot);
        pyrFrame[slot] = f.meta.frameId;
        return slot;
    };

    // Новый кадр игры в кольце? Тогда cur → prev, новый → cur
    auto takeNewFrame = [&]() -> bool {
        FrameMeta meta;
        const int slot = ring.AcquireLatest(&meta);
        if (slot < 0) return false;
        if (cur.slot >= 0 && meta.frameId == cur.meta.frameId) {
            ring.Release(slot);  // тот же кадр, что уже держим
            return false;
        }
        if (prev.slot >= 0) ring.Release(prev.slot);
        prev = cur;
        cur = {slot, meta};
        return true;
    };

    // Ждать новый кадр игры, но не дольше deadline (QPC)
    auto waitFrameUntil = [&](int64_t deadline) {
        const int64_t left = deadline - QpcNow();
        if (left <= 0) return;
        LARGE_INTEGER due;
        due.QuadPart = -std::max<int64_t>(1, int64_t(QpcToMs(left) * 10000.0));  // относительное время, 100 нс
        SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
        const HANDLE handles[2] = {ring.NewFrameEvent(), timer};
        WaitForMultipleObjects(2, handles, FALSE, DWORD(QpcToMs(left)) + 5);
    };

    while (!stop_) {
        overlay.PumpMessages();

        // Игра не в фокусе или свёрнута — прячем оверлей и ничего не выводим
        const bool wantVisible = visible_.load();
        if (wantVisible != shown) {
            overlay.SetVisible(wantVisible);
            shown = wantVisible;
        }
        if (!shown) {
            Sleep(16);
            continue;
        }

        const int mode = genMode_.load();
        // Фильтр повторов включён всегда: повторы вредят генерации (ложный интервал), WGC на
        // Windows 10 присылает их постоянно, а DDA — после каждого нашего же Present (без фильтра
        // в режиме 1:1 счётчик «Игра» показывал 63 FPS при сцене 37.5, и каждый повтор вызывал лишний Present).
        dedup.SetEnabled(true);

        // 1) Ждём одно из трёх: новый кадр игры; время показать отложенный настоящий кадр;
        //    долгую паузу без кадров (тогда повторяем последний — для панели статистики).
        //    Новый кадр выводим сразу, как только он пришёл (см. этап 1: ожидание vblank
        //    стоило целого периода задержки).
        const int64_t deadline = realDueQpc ? realDueQpc : QpcNow() + MsToQpc(kIdleRepeatMs);
        bool newArrived = false;
        while (!stop_) {
            if (takeNewFrame()) {
                newArrived = true;
                break;
            }
            if (QpcNow() >= deadline) break;
            waitFrameUntil(deadline);
        }
        if (stop_) break;

        PresentKind kind = PresentKind::Repeat;
        float t = 1.0f;
        if (newArrived) {
            if (realDueQpc) ++win.superseded;  // прошлый кадр так и не показали — пришёл следующий
            realDueQpc = 0;
            curShown = false;

            const double dt = prev.slot >= 0 ? QpcToMs(cur.meta.captureQpc - prev.meta.captureQpc) : 0.0;
            if (dt > 0.0 && dt <= kGenMaxIntervalMs)
                intervalMs = intervalMs > 0.0 ? intervalMs + (dt - intervalMs) * kIntervalSmoothing : dt;
            else
                intervalMs = 0.0;

            // x2: сейчас — промежуточный кадр (prev+cur)/2, а сам cur — через половину интервала.
            // Так каждый кадр игры задерживается на полинтервала — меньше для генерации «между
            // двумя кадрами» не бывает: второй кадр нужен до того, как показать промежуточный.
            const bool fits = intervalMs >= kGenMinPeriods * periodMs;
            if (mode < 2)
                genNote.clear();
            else if (intervalMs <= 0.0)
                genNote = "waiting for a steady stream of game frames";
            else if (!fits)
                genNote = std::format("paused: game {:.0f} FPS > {:.0f} (no room at {:.0f} Hz)", 1000.0 / intervalMs,
                                      1000.0 / (kGenMinPeriods * periodMs), 1000.0 / periodMs);
            else
                genNote.clear();
            // Очередь вывода. Если прошлый Present ещё не на экране, новый кадр встанет в очередь вторым.
            // Когда у вывода есть запас (игра 26 FPS при x2 → 52 кадра на 75 Гц), лишний кадр
            // рассосётся сам. Когда запаса нет (x2 при 37.5 FPS или 1:1 при 75 FPS — вывод на каждом
            // vblank), не рассосётся никогда: каждый кадр будет показываться на vblank позже
            // (замеры: 39.7 мс вместо 26.3 на самопроверке; 26 мс вместо 13 в меню Cyberpunk).
            // Тогда пропускаем один кадр — очередь освобождается, и дальше снова всё вовремя.
            // (Раньше пропускали при любой занятой очереди — в Cyberpunk, где Windows часто показывает
            // наши кадры на vblank позже, это съедало треть промежуточных кадров.)
            pollFrameStats();
            UINT lastCount = 0;
            overlay.SwapChain()->GetLastPresentCount(&lastCount);
            const bool queueBusy = displayedKnown && lastCount > displayedCount;
            const bool wantGen = mode >= 2 && fits && dt <= kGenMaxIntervalMs;
            const double perOutputMs = intervalMs > 0.0 ? intervalMs / (wantGen ? 2.0 : 1.0) : 1e9;
            const bool skipAllowed = QpcToMs(QpcNow() - lastSkipQpc) >= kMinSkipIntervalMs;
            const bool noSlack = perOutputMs < kMinSlackPeriods * periodMs && skipAllowed;
            if (queueBusy && noSlack) lastSkipQpc = QpcNow();
            if (wantGen && !(queueBusy && noSlack)) {
                kind = PresentKind::Generated;
                t = 0.5f;
            } else if (!wantGen && queueBusy && noSlack) {
                ++win.dropped;  // этот кадр не выводим: через период придёт следующий, а очередь освободится
                publishStatsIfDue();
                continue;
            } else {
                kind = PresentKind::Real;
                if (wantGen) ++win.skippedGen;
            }
        } else if (realDueQpc && QpcNow() >= realDueQpc) {
            kind = PresentKind::Real;
            realDueQpc = 0;
        }

        // 2) Ждём, когда swap chain готов принять кадр (обычно уже готов — в очереди 2 места).
        //    Ожидание отнимает «очко» у waitable-объекта, поэтому после него обязательно Present.
        const int64_t waitStart = QpcNow();
        const DWORD waitResult = WaitForSingleObjectEx(overlay.FrameLatencyWaitable(), 100, FALSE);
        win.maxWaitMs = std::max(win.maxWaitMs, QpcToMs(QpcNow() - waitStart));
        if (waitResult != WAIT_OBJECT_0) {
            ++win.waitTimeouts;
            if (kind != PresentKind::Repeat && !curShown) realDueQpc = QpcNow();  // покажем cur, как только сможем
            publishStatsIfDue();
            continue;
        }
        pollFrameStats();  // заодно забрать время показа прошлых Present

        // 3) Строим кадр в back buffer
        ID3D11DeviceContext* ctx = gpu.context.Get();
        UINT lastCount = 0;
        overlay.SwapChain()->GetLastPresentCount(&lastCount);
        bool rendered = false;
        profiler.Begin(uint64_t(lastCount + 1) << 2 | uint64_t(kind));  // метка: номер Present и тип кадра

        // 3а) Пирамида яркости нового кадра игры (при x2): нужна этой паре кадров и следующей,
        //     где этот кадр станет «предыдущим» — поэтому строим её даже без промежуточного кадра
        if (flowOk && mode >= 2 && newArrived) {
            ensurePyramid(cur);
            // Маска HUD: какие пиксели давно не меняются (обновляется на каждый новый кадр игры)
            if (prev.slot >= 0 && ring.BeginRead(prev.slot)) {
                if (ring.BeginRead(cur.slot)) {
                    flow.UpdateHudMask(ctx, ring.Srv(prev.slot), ring.Srv(cur.slot));
                    ring.EndRead(cur.slot);
                }
                ring.EndRead(prev.slot);
            }
        }
        profiler.Stamp(0);

        // 3б) Оптический поток в обе стороны: A→B и B→A (для выбора вектора в каждой точке)
        int pyrA = -1, pyrB = -1;
        if (flowOk && kind == PresentKind::Generated) {
            pyrA = ensurePyramid(prev);
            pyrB = ensurePyramid(cur);
            if (pyrA >= 0 && pyrB >= 0) {
                flow.Compute(ctx, pyrA, pyrB, 0);
                flow.Compute(ctx, pyrB, pyrA, 1);
                flow.DetectSceneCut(ctx);  // смена сцены — интерполяция повторит кадр A (решение на GPU)
            }
        }
        profiler.Stamp(1);

        // 3в) Сам кадр: промежуточный (по потоку, а без него — смешиванием) или копия настоящего
        if (kind == PresentKind::Generated) {
            if (ring.BeginRead(prev.slot)) {
                if (ring.BeginRead(cur.slot)) {
                    if (pyrA >= 0 && pyrB >= 0)
                        interp.Interpolate(ctx, ring.Srv(prev.slot), ring.Srv(cur.slot), flow.Flow(0), flow.Flow(1),
                                           flow.Luma(pyrA), flow.Luma(pyrB), flow.CutState(), flow.HudMask(),
                                           flow.GridWidth(), flow.GridHeight(), t, overlay.BackBufferRtv(),
                                           overlay.Width(), overlay.Height());
                    else
                        interp.Blend(ctx, ring.Srv(prev.slot), ring.Srv(cur.slot), t, overlay.BackBufferRtv(),
                                     overlay.Width(), overlay.Height());
                    ring.EndRead(cur.slot);
                    rendered = true;
                }
                ring.EndRead(prev.slot);
            }
            if (!rendered) kind = PresentKind::Real;  // не смогли прочитать кадры — покажем настоящий
        }
        if (!rendered) {
            if (cur.slot >= 0 && ring.BeginRead(cur.slot)) {
                ctx->CopySubresourceRegion(overlay.BackBuffer(), 0, 0, 0, 0, ring.Texture(cur.slot), 0, nullptr);
                ring.EndRead(cur.slot);
            } else {
                const float black[4] = {0, 0, 0, 1};
                ctx->ClearRenderTargetView(overlay.BackBufferRtv(), black);
            }
        }
        profiler.Stamp(2);

        // Диагностика --diag-dump: один промежуточный кадр и оба его соседа — в PNG
        if (cfg.diagDump && !dumped && kind == PresentKind::Generated && QpcToMs(QpcNow() - sessionStart) > 3000.0) {
            dumped = true;
            const std::string stamp = TimestampForFile();
            const bool ok = SaveTexturePng(gpu.device.Get(), ctx, overlay.BackBuffer(),
                                           cfg.logDir / std::format("dump_{}_2_gen.png", stamp));
            for (const auto& [frame, name] : {std::pair{prev, "1_prev"}, std::pair{cur, "3_next"}}) {
                if (!ring.BeginRead(frame.slot)) continue;
                SaveTexturePng(gpu.device.Get(), ctx, ring.Texture(frame.slot),
                               cfg.logDir / std::format("dump_{}_{}.png", stamp, name));
                ring.EndRead(frame.slot);
            }
            Log::Info("Diagnostics: frames saved to logs/dump_{}_*.png{}", stamp, ok ? "" : " (with errors)");
        }

        // 4) Статистика поверх картинки
        if (showStats_ || cfg.selfTest) {
            const StatsSnapshot s = GetStats();
            statsUi.Render(overlay.BackBufferRtv(), overlay.Width(), overlay.Height(), s, showStats_, cfg.selfTest);
        }
        profiler.Stamp(3);
        profiler.End();

        // 5) Present с VSync: кадр уйдёт в ближайшую композицию DWM (VRR — на этапе 5)
        if (gpuFenceEvent) ctx4->Signal(gpuFence.Get(), ++gpuFenceValue);  // метка «наша работа выполнена»
        const int64_t presentQpc = QpcNow();
        // Интервал 1, а не 0: с 0 на DDA при игре 75 FPS задержка росла до ~25 мс и терялись кадры
        const HRESULT hr = overlay.Present(1, 0);
        win.maxPresentMs = std::max(win.maxPresentMs, QpcToMs(QpcNow() - presentQpc));
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            Log::Error("Present: device lost: {} (reason: {})", HrToString(hr),
                       HrToString(gpu.device->GetDeviceRemovedReason()));
            break;
        }
        if (hr == DXGI_STATUS_OCCLUDED) {
            Sleep(10);
            continue;
        }
        if (FAILED(hr)) {
            Log::Error("Present: {}", HrToString(hr));
            break;
        }

        PendingPresent pp;
        overlay.SwapChain()->GetLastPresentCount(&pp.presentId);
        pp.presentQpc = presentQpc;
        pp.kind = kind;
        pp.t = t;
        pp.frame = cur.meta;
        pp.newFrame = kind == PresentKind::Real && cur.slot >= 0 && !curShown;
        if (gpuFenceEvent && SUCCEEDED(gpuFence->SetEventOnCompletion(gpuFenceValue, gpuFenceEvent)) &&
            WaitForSingleObject(gpuFenceEvent, 100) == WAIT_OBJECT_0)
            pp.gpuDoneQpc = QpcNow();
        pending.push_back(pp);
        ++win.presents;
        if (kind == PresentKind::Real) curShown = true;
        if (kind == PresentKind::Generated) {
            ++win.generated;
            realDueQpc = presentQpc + MsToQpc(intervalMs * 0.5);  // настоящий кадр — через полинтервала
        }

        // 6) Когда показаны прошлые Present, сколько заняла работа на GPU
        pollFrameStats();
        pollProfiler();

        // 7) Раз в секунду — обновить цифры на экране
        publishStatsIfDue();

        // Самопроверка: через 2.5 с смотрим, не видит ли захват наш собственный оверлей
        if (cfg.selfTest && mirror_ == -1 && cur.slot >= 0 && QpcToMs(QpcNow() - sessionStart) > 2500.0 &&
            ring.BeginRead(cur.slot)) {
            mirror_ = CheckMirror(gpu, ring.Texture(cur.slot));
            ring.EndRead(cur.slot);
        }
    }

    // ---------------- Завершение ----------------
    while (!pending.empty()) {
        finishPresent(pending.front());
        pending.pop_front();
    }
    if (prev.slot >= 0) ring.Release(prev.slot);
    if (cur.slot >= 0) ring.Release(cur.slot);
    if (gpuFenceEvent) CloseHandle(gpuFenceEvent);
    if (timer) CloseHandle(timer);
    capture->Stop();  // сначала захват: он пишет в кольцо через наш контекст
    capture.reset();
    csv.Close();
    gpuCsv.Close();
    running_ = false;
    Log::Info("Session stopped");
    if (SUCCEEDED(coHr)) CoUninitialize();
}
