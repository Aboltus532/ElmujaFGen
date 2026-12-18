// Панель статистики в углу оверлея (Dear ImGui).
// Окно оверлея не принимает ввод, поэтому ImGui здесь только рисует.
#pragma once

#include <d3d11.h>

#include <string>

// Цифры, которые показываем на экране. Обновляются раз в секунду.
struct StatsSnapshot {
    std::string target;   // имя exe игры
    std::string capture;  // DDA / WGC
    unsigned width = 0, height = 0;
    double refreshHz = 0;

    double captureFps = 0;  // сколько новых кадров игры получил захват
    double outputFps = 0;   // сколько кадров вывели мы
    double generatedFps = 0;      // из них промежуточных
    double duplicatesPerSec = 0;  // повторов кадра, отброшенных фильтром
    bool dedupOn = false;         // фильтр повторов включён
    int genMode = 1;              // kGenOff / kGenX2 / kGenX3 / kGenAuto (Settings.h)
    bool lowLatency = false;      // режим низкой задержки (экстраполяция)
    int genFactor = 1;            // x2/x3: сколько кадров выводим на кадр игры сейчас (x3 → x2, если не помещается)
    std::string genNote;          // почему генерация сейчас не работает (пусто — работает)
    double gpuFrameMs = 0;        // GPU: наша работа над кадром, в среднем по всем выведенным
    double gpuGenMs = 0;          // GPU: на один промежуточный кадр (пирамида + поток + интерполяция)
    std::string method;           // чем строится промежуточный кадр: optical flow / blend
    unsigned long long sceneCuts = 0;  // смен сцены с начала сессии (вместо промежуточного — повтор кадра)
    double gpuUiMs = 0;           // GPU: панель статистики

    // Плавность: среднее |Δ время показа − Δ время игры| между соседними показанными кадрами.
    // 0 — каждый кадр на экране ровно тогда, когда нужно по ходу игры; рывки 1-1-1-2 дают ~5 мс.
    double pacingErrMs = 0;
    int pacingSamples = 0;
    double autoDelayMs = 0;     // Auto: на сколько показ отстаёт от последнего кадра игры (интервал + запас)
    double autoHoldsPerSec = 0;  // Auto: обновлений экрана, когда следующий кадр игры ещё не пришёл
    int autoDepth = 1;           // Auto: 2 — один кадр в очереди (видеокарта занята игрой)
    std::string vrrHint;         // почему VRR не может работать (например, NVIDIA + HDMI)
    std::string modeHotkey = "Ctrl+Alt+M";
    double gpuTotalPct = -1, gpuGamePct = 0, gpuOursPct = 0;  // загрузка видеокарты (−1 — не измерена)
    bool gameOnOtherGpu = false;
    std::string gpuPriority = "realtime";  // наш приоритет на видеокарте  // игра рисует на другой видеокарте (например, встроенной)
    bool vrrOn = false;          // VRR запрошен и видеокарта разрешает tearing
    bool vrrRequested = false;
    int vrrState = -1;           // 1 — кадры показываются вне сетки обновлений (VRR работает), 0 — нет, −1 — неясно

    // Задержка, которую добавляет ElmujaFGen: когда кадр появился у нас на экране
    // минус когда он появился бы на экране без нас. Разложена на части:
    double latCaptureMs = 0;    // DWM → наш поток захвата
    double latWaitMs = 0;       // поток захвата → вызов Present (ожидание vblank + обработка)
    double latDisplayMs = 0;    // Present → экран
    double addedLatencyMs = 0;  // сумма
    bool displayMeasured = false;  // false — время «Present → экран» оценено, а не измерено

    unsigned long long skippedUpdates = 0;  // обновления рабочего стола без изменений в игре
    bool clickThrough = false;
    std::string warning;
};

class StatsOverlay {
public:
    StatsOverlay() = default;
    StatsOverlay(const StatsOverlay&) = delete;
    StatsOverlay& operator=(const StatsOverlay&) = delete;
    ~StatsOverlay() { Shutdown(); }

    bool Init(ID3D11Device* device, ID3D11DeviceContext* context);
    void Shutdown();

    // drawMirrorMarker — для самопроверки: пурпурный квадрат в углу,
    // по которому видно, попадает ли оверлей в собственный захват
    void Render(ID3D11RenderTargetView* rtv, unsigned width, unsigned height, const StatsSnapshot& s,
                bool showPanel, bool drawMirrorMarker);

private:
    bool initialized_ = false;
    ID3D11DeviceContext* context_ = nullptr;  // принадлежит GpuDevice, живёт дольше нас
    long long lastFrameQpc_ = 0;
};
