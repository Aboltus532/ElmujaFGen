// Загрузка видеокарты по счётчикам производительности Windows (те же, что в Диспетчере задач).
//
// Счётчики «GPU Engine» Windows ведёт сама для всех процессов; мы их только читаем — к процессу игры
// не обращаемся (ни дескрипторов, ни чтения памяти). Номер процесса игры берётся из её окна.
//
// Зачем: если видеокарта загружена на ~100%, игра копит готовые кадры в очереди, и это добавляет
// задержку больше, чем вся генерация кадров. Именно её убирают NVIDIA Reflex и «Режим низкой задержки»,
// а без них — ограничение FPS игры чуть ниже предела. Панель подсказывает это, когда видит упор.
#pragma once

#include <windows.h>

#include <pdh.h>

class GpuLoadMonitor {
public:
    struct Sample {
        double total = 0;  // загрузка самого занятого движка видеокарты, % (как в Диспетчере задач)
        double game = 0;   // игра — на самом занятом её движке
        double ours = 0;   // мы — так же (игра и мы бываем на разных движках, сумма тут не имеет смысла)
        bool gameOnOtherGpu = false;  // игра заметно работает на другой видеокарте (не той, где монитор)
    };

    GpuLoadMonitor() = default;
    GpuLoadMonitor(const GpuLoadMonitor&) = delete;
    GpuLoadMonitor& operator=(const GpuLoadMonitor&) = delete;
    ~GpuLoadMonitor();

    bool Init();
    // Раз в секунду, по видеокарте adapter (та, к которой подключён монитор).
    // Первый замер после Init — без данных (счётчикам нужны два отсчёта).
    bool Measure(DWORD gamePid, DWORD ourPid, LUID adapter, Sample* out);

private:
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
};
