// Настройки программы, хранятся в settings.json рядом с exe.
// На этапе 6 сюда добавятся профили игр и хоткеи.
#pragma once

#include <filesystem>

enum class CaptureMethod {
    DDA,  // DXGI Desktop Duplication: весь монитор, без жёлтой рамки (основной на Windows 10)
    WGC,  // Windows Graphics Capture: только окно игры (на Windows 10 с жёлтой рамкой)
};

const char* CaptureMethodName(CaptureMethod m);

// Режим вывода. «Генерация включена» — режим ≥ kGenX2.
enum GenModeValue : int {
    kGenOff = 1,   // вывод 1:1
    kGenX2 = 2,    // на каждый кадр игры — один промежуточный (T = 1/2)
    kGenX3 = 3,    // два промежуточных (T = 1/3, 2/3)
    kGenAuto = 4,  // кадр на каждое обновление монитора, положение между кадрами игры — дробное
};

const char* GenModeName(int mode);  // "off", "x2", "x3", "auto"
int ParseGenMode(const char* name);  // "x1"/"off" → kGenOff; неизвестное → 0

struct Settings {
    CaptureMethod capture = CaptureMethod::DDA;
    bool clickThrough = true;  // мышь проходит сквозь оверлей в игру
    bool showStats = true;     // статистика в углу экрана
    bool csvLog = true;        // писать CSV с временем каждого кадра
    bool generation = true;    // генерация кадров включена (Ctrl+Alt+G)
    int genMode = kGenX2;      // какой режим генерации включать: kGenX2 / kGenX3 / kGenAuto (Ctrl+Alt+M)
    bool vrr = false;          // VRR / G-Sync: выводить кадры в точное время, без ожидания vblank
    bool lowLatency = false;   // низкая задержка: кадр игры сразу, дальше экстраполяция (экспериментально)
    int gpuPriority = 2;       // наш приоритет на видеокарте: 0 normal, 1 high, 2 realtime (GpuDevice.h)

    // Режим для сессии с учётом выключателя: kGenOff, если генерация выключена
    int EffectiveMode() const { return generation ? genMode : kGenOff; }

    bool Load(const std::filesystem::path& file);
    bool Save(const std::filesystem::path& file) const;
};
