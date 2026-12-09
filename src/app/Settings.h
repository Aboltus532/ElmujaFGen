// Настройки программы, хранятся в settings.json рядом с exe.
// На этапе 6 сюда добавятся профили игр и хоткеи.
#pragma once

#include <filesystem>

enum class CaptureMethod {
    DDA,  // DXGI Desktop Duplication: весь монитор, без жёлтой рамки (основной на Windows 10)
    WGC,  // Windows Graphics Capture: только окно игры (на Windows 10 с жёлтой рамкой)
};

const char* CaptureMethodName(CaptureMethod m);

struct Settings {
    CaptureMethod capture = CaptureMethod::DDA;
    bool clickThrough = true;  // мышь проходит сквозь оверлей в игру
    bool showStats = true;     // статистика в углу экрана
    bool csvLog = true;        // писать CSV с временем каждого кадра
    int genMode = 2;           // 1 — вывод 1:1, 2 — x2 (промежуточный кадр между каждыми двумя кадрами игры)

    bool Load(const std::filesystem::path& file);
    bool Save(const std::filesystem::path& file) const;
};
