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
    int genMode = 1;              // 1 — вывод 1:1, 2 — x2
    std::string genNote;          // почему генерация сейчас не работает (пусто — работает)
    double gpuFrameMs = 0;        // GPU: наша работа над кадром, в среднем по всем выведенным
    double gpuGenMs = 0;          // GPU: на один промежуточный кадр (пирамида + поток + интерполяция)
    std::string method;           // чем строится промежуточный кадр: optical flow / blend
    unsigned long long sceneCuts = 0;  // смен сцены с начала сессии (вместо промежуточного — повтор кадра)
    double gpuUiMs = 0;           // GPU: панель статистики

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
